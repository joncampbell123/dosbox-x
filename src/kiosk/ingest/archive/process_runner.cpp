#include "config.h"

#if defined(C_KIOSK)

// Subprocess runner used to drive innoextract (no shell interpolation).

#include "process_runner.h"
#include "import_util.h"

#include <algorithm>
#include <chrono>
#include <cstring>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

using namespace kiosk_import;

namespace {

const int kPollSliceMs = 50;        // How often the cancel token and the deadline are checked
const int kMaxDrainReads = 256;     // Reads taken after the child exits (a grandchild may keep writing)

enum class StopReason { NONE, TIMEOUT, CANCEL };

typedef std::chrono::steady_clock RunClock;

StopReason CheckStop(const ProcessOptions& options, RunClock::time_point start) {
    if (options.should_cancel) {
        try {
            if (options.should_cancel()) return StopReason::CANCEL;
        } catch (...) {
            return StopReason::CANCEL; // A throwing token must not leave the child running
        }
    }
    if (options.timeout_ms > 0) {
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(RunClock::now() - start);
        if (elapsed.count() >= static_cast<long long>(options.timeout_ms)) return StopReason::TIMEOUT;
    }
    return StopReason::NONE;
}

ProcessStatus StatusFor(StopReason reason) {
    return reason == StopReason::TIMEOUT ? ProcessStatus::TIMED_OUT : ProcessStatus::CANCELLED;
}

void AppendCapped(std::string& out, const char* data, size_t n, size_t cap) {
    if (out.size() >= cap) return;
    out.append(data, std::min(n, cap - out.size()));
}

#if defined(_WIN32)
std::wstring QuoteWin32Arg(const std::wstring& arg) {
    if (arg.empty()) return L"\"\"";
    if (arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) return arg;
    std::wstring out = L"\"";
    size_t backslashes = 0;
    for (size_t i = 0; i < arg.size(); ++i) {
        if (arg[i] == L'\\') {
            ++backslashes;
        } else if (arg[i] == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
            backslashes = 0;
        } else {
            out.append(backslashes, L'\\');
            out.push_back(arg[i]);
            backslashes = 0;
        }
    }
    out.append(backslashes * 2, L'\\');
    out.push_back(L'"');
    return out;
}

// The Vista+ names below are spelled out and the functions looked up at run time: the build
// targets an older _WIN32_WINNT whose headers do not declare them
#ifndef EXTENDED_STARTUPINFO_PRESENT
#define EXTENDED_STARTUPINFO_PRESENT 0x00080000
#endif
const DWORD_PTR kProcThreadAttributeHandleList = 0x00020002; // PROC_THREAD_ATTRIBUTE_HANDLE_LIST

struct KioskStartupInfoExW {                                 // STARTUPINFOEXW
    STARTUPINFOW StartupInfo;
    void* lpAttributeList;
};

typedef BOOL (WINAPI *InitializeProcThreadAttributeListFn)(void*, DWORD, DWORD, SIZE_T*);
typedef BOOL (WINAPI *UpdateProcThreadAttributeFn)(void*, DWORD, DWORD_PTR, void*, SIZE_T, void*, SIZE_T*);
typedef void (WINAPI *DeleteProcThreadAttributeListFn)(void*);

// A PROC_THREAD_ATTRIBUTE_HANDLE_LIST naming the only handles the child may inherit. Without
// it, bInheritHandles=TRUE hands the child every inheritable handle in this process.
class InheritList {
public:
    InheritList() : m_delete(nullptr) {}
    ~InheritList() {
        if (m_delete && !m_storage.empty()) m_delete(m_storage.data());
    }

    // handles must stay valid (and unmoved) until CreateProcessW returns
    bool Build(HANDLE* handles, size_t count) {
        HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
        if (!kernel) return false;
        InitializeProcThreadAttributeListFn init = reinterpret_cast<InitializeProcThreadAttributeListFn>(
            GetProcAddress(kernel, "InitializeProcThreadAttributeList"));
        UpdateProcThreadAttributeFn update = reinterpret_cast<UpdateProcThreadAttributeFn>(
            GetProcAddress(kernel, "UpdateProcThreadAttribute"));
        DeleteProcThreadAttributeListFn del = reinterpret_cast<DeleteProcThreadAttributeListFn>(
            GetProcAddress(kernel, "DeleteProcThreadAttributeList"));
        if (!init || !update || !del) return false;

        SIZE_T size = 0;
        init(nullptr, 1, 0, &size);
        if (size == 0) return false;
        m_storage.assign(size, 0);
        if (!init(m_storage.data(), 1, 0, &size)) {
            m_storage.clear();
            return false;
        }
        m_delete = del;
        if (!update(m_storage.data(), 0, kProcThreadAttributeHandleList, handles,
                    count * sizeof(HANDLE), nullptr, nullptr)) {
            return false;
        }
        m_built = true;
        return true;
    }

    void* Get() const { return m_built ? const_cast<unsigned char*>(m_storage.data()) : nullptr; }

private:
    std::vector<unsigned char> m_storage;
    DeleteProcThreadAttributeListFn m_delete;
    bool m_built = false;
};

// A job that kills everything in it when its last handle closes, so a child innoextract starts
// (and the child itself, if this process dies) cannot outlive the run
HANDLE CreateKillOnCloseJob() {
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (!job) return nullptr;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info;
    ZeroMemory(&info, sizeof(info));
    info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof(info))) {
        CloseHandle(job);
        return nullptr;
    }
    return job;
}

// Reads what the pipe holds without blocking. Returns false once the pipe is closed or broken.
bool ReadAvailable(HANDLE pipe, std::string& out, size_t cap, bool& got_data) {
    char buf[4096];
    DWORD avail = 0;
    if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &avail, nullptr)) return false;
    if (avail == 0) return true;
    DWORD n = 0;
    if (!ReadFile(pipe, buf, std::min<DWORD>(avail, sizeof(buf)), &n, nullptr) || n == 0) return false;
    AppendCapped(out, buf, n, cap);
    got_data = true;
    return true;
}
#else
// Makes a pipe whose ends close on exec, so no other child this process starts inherits them
bool MakeCloexecPipe(int fds[2]) {
#if defined(__linux__)
    if (pipe2(fds, O_CLOEXEC) == 0) return true;
    if (errno != ENOSYS) return false;
#endif
    if (pipe(fds) != 0) return false;
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);
    return true;
}

// Moves fd above the standard descriptors (keeping close-on-exec), so the child's dup2 onto
// 0-2 can never overwrite a descriptor it has yet to copy
bool LiftAboveStdio(int& fd) {
    if (fd > STDERR_FILENO) return true;
    const int lifted = fcntl(fd, F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
    if (lifted < 0) return false;
    close(fd);
    fd = lifted;
    return true;
}

// Child side, between fork and exec: only async-signal-safe calls
void ChildFail(int status_fd) {
    const int err = errno;
    ssize_t ignored = write(status_fd, &err, sizeof(err));
    (void)ignored;
    _exit(127);
}

// Reads what the non-blocking pipe holds. Returns false at end of file or on an error.
bool ReadAvailable(int fd, std::string& out, size_t cap) {
    char buf[4096];
    for (int i = 0; i < kMaxDrainReads; ++i) {
        const ssize_t n = read(fd, buf, sizeof(buf));
        if (n > 0) {
            AppendCapped(out, buf, static_cast<size_t>(n), cap);
        } else if (n == 0) {
            return false;
        } else if (errno == EINTR) {
            continue;
        } else {
            return errno == EAGAIN || errno == EWOULDBLOCK;
        }
    }
    return true;
}

int WaitChild(pid_t pid) {
    int status = 0;
    pid_t wr = -1;
    do {
        wr = waitpid(pid, &status, 0);
    } while (wr < 0 && errno == EINTR);
    return (wr == pid && WIFEXITED(status)) ? WEXITSTATUS(status) : -1;
}

// Whether the child has exited, without reaping it. Until it is reaped the child (running or a
// zombie) holds its pid, and so its process-group id: nothing else can be given either, so
// kill(pid) and kill(-pid) reach only the child and what it started. Once it is reaped and its
// group is empty, both ids can be reused. Returns 1 exited, 0 running, -1 no such child (reaped
// by something else, e.g. SIGCHLD ignored or a waitpid(-1) elsewhere).
const int kChildExited = 1;
const int kChildGone = -1;
int PeekChildExit(pid_t pid) {
    for (;;) {
        siginfo_t info;
        std::memset(&info, 0, sizeof(info));
        if (waitid(P_PID, static_cast<id_t>(pid), &info, WEXITED | WNOHANG | WNOWAIT) == 0) {
            return info.si_pid == pid ? kChildExited : 0;
        }
        if (errno == ECHILD) return kChildGone;
        if (errno != EINTR) return 0; // Unexpected: treat as running, the deadline still applies
    }
}

// Kills the child's process group and reaps the child, waiting at most kKillWaitMs: SIGKILL
// does not act on a task in uninterruptible sleep (a stalled USB stick), and a blocking
// waitpid would bring back the shutdown hang this runner exists to prevent. A child that has
// not died by then is left as a zombie. A child already reaped by something else is not
// signalled at all: its ids may belong to another process by now.
const int kKillWaitMs = 5000;
void KillAndReap(pid_t pid) {
    if (PeekChildExit(pid) == kChildGone) return;
    kill(-pid, SIGKILL);
    kill(pid, SIGKILL);
    for (int waited = 0; waited < kKillWaitMs; waited += kPollSliceMs) {
        int status = 0;
        const pid_t wr = waitpid(pid, &status, WNOHANG);
        if (wr == pid || (wr < 0 && errno != EINTR)) return;
        poll(nullptr, 0, kPollSliceMs);
    }
}
#endif

} // anonymous namespace

namespace kiosk_import {

ProcessResult RunProcessCaptured(
    const std::string& exe_path,
    const std::vector<std::string>& args,
    const ProcessOptions& options
) {
    ProcessResult result;
    const RunClock::time_point start = RunClock::now();
    if (CheckStop(options, start) == StopReason::CANCEL) {
        result.status = ProcessStatus::CANCELLED;
        result.output = "Cancelled before start: " + exe_path;
        return result;
    }

#if defined(_WIN32)
    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    sa.lpSecurityDescriptor = nullptr;

    HANDLE read_pipe = nullptr;
    HANDLE write_pipe = nullptr;
    if (!CreatePipe(&read_pipe, &write_pipe, &sa, 65536)) {
        result.output = "Failed to create process output pipe";
        return result;
    }
    SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);
    HANDLE null_in = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                                 OPEN_EXISTING, 0, nullptr);
    if (null_in == INVALID_HANDLE_VALUE) {
        CloseHandle(read_pipe);
        CloseHandle(write_pipe);
        result.output = "Failed to open the null device for the child's input";
        return result;
    }

    const std::wstring wexe = Utf8ToWide(exe_path);
    std::wstring cmdline = QuoteWin32Arg(wexe);
    for (size_t i = 0; i < args.size(); ++i) {
        cmdline.push_back(L' ');
        cmdline += QuoteWin32Arg(Utf8ToWide(args[i]));
    }
    std::vector<wchar_t> cmd_buf(cmdline.begin(), cmdline.end());
    cmd_buf.push_back(L'\0');

    KioskStartupInfoExW si;
    ZeroMemory(&si, sizeof(si));
    si.StartupInfo.cb = sizeof(si.StartupInfo);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.StartupInfo.wShowWindow = SW_HIDE;
    si.StartupInfo.hStdInput = null_in;
    si.StartupInfo.hStdOutput = write_pipe;
    si.StartupInfo.hStdError = write_pipe;

    // Only the pipe's write end and the null input are inherited. Where the attribute is not
    // available the child inherits every inheritable handle, as before; the read loop below does
    // not rely on the pipe closing, so another holder of the write end cannot stall it.
    HANDLE inherit[2] = { write_pipe, null_in };
    InheritList inherit_list;
    DWORD flags = CREATE_NO_WINDOW | CREATE_SUSPENDED;
    if (inherit_list.Build(inherit, 2)) {
        si.StartupInfo.cb = sizeof(si);
        si.lpAttributeList = inherit_list.Get();
        flags |= EXTENDED_STARTUPINFO_PRESENT;
    }

    PROCESS_INFORMATION pi;
    ZeroMemory(&pi, sizeof(pi));
    const BOOL ok = CreateProcessW(wexe.c_str(), cmd_buf.data(), nullptr, nullptr, TRUE, flags,
                                   nullptr, nullptr, &si.StartupInfo, &pi);
    const DWORD create_error = ok ? 0 : GetLastError();
    CloseHandle(write_pipe);
    CloseHandle(null_in);
    if (!ok) {
        CloseHandle(read_pipe);
        result.output = "CreateProcessW failed (error " + std::to_string(create_error) + ") for: " + exe_path;
        return result;
    }

    // Started suspended so it is in the job before it can start anything of its own. If this
    // process is in a job that refuses nesting, it runs without one and only it is killed.
    HANDLE job = CreateKillOnCloseJob();
    if (job && !AssignProcessToJobObject(job, pi.hProcess)) {
        CloseHandle(job);
        job = nullptr;
    }
    if (ResumeThread(pi.hThread) == static_cast<DWORD>(-1)) {
        const DWORD resume_error = GetLastError();
        if (!job || !TerminateJobObject(job, 1)) TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 5000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        CloseHandle(read_pipe);
        if (job) CloseHandle(job);
        result.output = "ResumeThread failed (error " + std::to_string(resume_error) + ") for: " + exe_path;
        return result;
    }
    CloseHandle(pi.hThread);

    bool pipe_open = true;
    bool wait_failed = false;
    DWORD wait_error = 0;
    StopReason stop = StopReason::NONE;
    RunClock::time_point next_check = RunClock::now();
    for (;;) {
        bool got_data = false;
        if (pipe_open) pipe_open = ReadAvailable(read_pipe, result.output, options.max_output, got_data);
        const DWORD wait = WaitForSingleObject(pi.hProcess, got_data ? 0 : kPollSliceMs);
        if (wait == WAIT_OBJECT_0) {
            for (int i = 0; pipe_open && i < kMaxDrainReads; ++i) {
                bool more = false;
                pipe_open = ReadAvailable(read_pipe, result.output, options.max_output, more);
                if (!more) break;
            }
            break;
        }
        if (wait == WAIT_FAILED) {
            wait_error = GetLastError(); // Before the calls below overwrite it
            wait_failed = true;
            stop = StopReason::CANCEL;   // Only to stop the child; reported as a failure below
        } else if (RunClock::now() >= next_check) { // While output streams, check once per slice
            stop = CheckStop(options, start);
            next_check = RunClock::now() + std::chrono::milliseconds(kPollSliceMs);
        }
        if (stop != StopReason::NONE) {
            if (!job || !TerminateJobObject(job, 1)) TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 5000);
            break;
        }
    }
    CloseHandle(read_pipe);

    if (wait_failed) {
        // A failure, not a cancel: the caller reports START_FAILED with this text
        result.status = ProcessStatus::START_FAILED;
        result.output = "Stopped " + exe_path + ": waiting on the process failed (error " +
                        std::to_string(wait_error) + ")";
    } else if (stop != StopReason::NONE) {
        result.status = StatusFor(stop);
    } else {
        DWORD exit_code = 1;
        GetExitCodeProcess(pi.hProcess, &exit_code);
        result.status = ProcessStatus::EXITED;
        result.exit_code = static_cast<int>(exit_code);
    }
    CloseHandle(pi.hProcess);
    if (job) CloseHandle(job); // Kills anything the child left running
    return result;
#else
    // Everything the child needs is built before fork: allocating after it can deadlock on a lock
    // another thread held at the fork
    std::vector<char*> argv;
    argv.reserve(args.size() + 2);
    argv.push_back(const_cast<char*>(exe_path.c_str()));
    for (size_t i = 0; i < args.size(); ++i) {
        argv.push_back(const_cast<char*>(args[i].c_str()));
    }
    argv.push_back(nullptr);

    long open_max = sysconf(_SC_OPEN_MAX);
    if (open_max < 0 || open_max > 65536) open_max = 65536;
    const int max_fd = static_cast<int>(open_max);
    sigset_t empty_mask;
    sigemptyset(&empty_mask);
    struct sigaction default_action;
    std::memset(&default_action, 0, sizeof(default_action));
    default_action.sa_handler = SIG_DFL;
    sigemptyset(&default_action.sa_mask);

    int out_pipe[2] = { -1, -1 };
    int status_pipe[2] = { -1, -1 }; // Carries errno from a failed exec; closes on a good one
    int null_in = -1;
    if (!MakeCloexecPipe(out_pipe)) {
        result.output = "pipe() failed";
        return result;
    }
    if (!MakeCloexecPipe(status_pipe)) {
        close(out_pipe[0]);
        close(out_pipe[1]);
        result.output = "pipe() failed";
        return result;
    }
#if defined(O_CLOEXEC)
    null_in = open("/dev/null", O_RDONLY | O_CLOEXEC);
#else
    null_in = open("/dev/null", O_RDONLY);
    if (null_in >= 0) fcntl(null_in, F_SETFD, FD_CLOEXEC);
#endif
    if (null_in < 0 || !LiftAboveStdio(null_in) || !LiftAboveStdio(out_pipe[1]) ||
        !LiftAboveStdio(status_pipe[1])) {
        if (null_in >= 0) close(null_in);
        close(out_pipe[0]);
        close(out_pipe[1]);
        close(status_pipe[0]);
        close(status_pipe[1]);
        result.output = "Failed to prepare the child's standard descriptors";
        return result;
    }

    const pid_t pid = fork();
    if (pid == 0) {
        // Own process group, so a kill reaches anything it starts
        setpgid(0, 0);
        sigprocmask(SIG_SETMASK, &empty_mask, nullptr);
        // Ignored signals stay ignored across exec; give the child the defaults
        sigaction(SIGPIPE, &default_action, nullptr);
        sigaction(SIGINT, &default_action, nullptr);
        sigaction(SIGQUIT, &default_action, nullptr);
        // dup2 clears close-on-exec on the copies
        if (dup2(null_in, STDIN_FILENO) < 0 || dup2(out_pipe[1], STDOUT_FILENO) < 0 ||
            dup2(out_pipe[1], STDERR_FILENO) < 0) {
            ChildFail(status_pipe[1]);
        }
        for (int fd = STDERR_FILENO + 1; fd < max_fd; ++fd) {
            if (fd != status_pipe[1]) close(fd);
        }
        execv(exe_path.c_str(), argv.data());
        ChildFail(status_pipe[1]);
    }

    close(null_in);
    close(out_pipe[1]);
    close(status_pipe[1]);
    if (pid < 0) {
        close(out_pipe[0]);
        close(status_pipe[0]);
        result.output = "fork() failed";
        return result;
    }
    setpgid(pid, pid); // Also from this side, so the group exists before any kill below

    // The status pipe closes when exec succeeds or carries errno when it fails. Wait for it in
    // slices, checking the deadline and the token: loading the program can itself stall
    int child_errno = 0;
    ssize_t status_n = -1;
    for (;;) {
        struct pollfd spfd;
        spfd.fd = status_pipe[0];
        spfd.events = POLLIN;
        spfd.revents = 0;
        const int pr = poll(&spfd, 1, kPollSliceMs);
        if (pr > 0 || (pr < 0 && errno != EINTR)) {
            do {
                status_n = read(status_pipe[0], &child_errno, sizeof(child_errno));
            } while (status_n < 0 && errno == EINTR);
            break;
        }
        const StopReason early_stop = CheckStop(options, start);
        if (early_stop != StopReason::NONE) {
            close(status_pipe[0]);
            close(out_pipe[0]);
            KillAndReap(pid);
            result.status = StatusFor(early_stop);
            return result;
        }
    }
    close(status_pipe[0]);
    if (status_n == static_cast<ssize_t>(sizeof(child_errno))) {
        close(out_pipe[0]);
        WaitChild(pid);
        result.output = std::string("Failed to start ") + exe_path + ": " + std::strerror(child_errno);
        return result;
    }

    const int read_fd = out_pipe[0];
    fcntl(read_fd, F_SETFL, fcntl(read_fd, F_GETFL) | O_NONBLOCK);
    bool pipe_open = true;
    StopReason stop = StopReason::NONE;
    for (;;) {
        if (pipe_open) {
            struct pollfd pfd;
            pfd.fd = read_fd;
            pfd.events = POLLIN;
            pfd.revents = 0;
            if (poll(&pfd, 1, kPollSliceMs) > 0) {
                pipe_open = ReadAvailable(read_fd, result.output, options.max_output);
            }
        } else {
            poll(nullptr, 0, kPollSliceMs);
        }

        const int exited = PeekChildExit(pid);
        if (exited == kChildExited) {
            if (pipe_open) ReadAvailable(read_fd, result.output, options.max_output);
            // Anything it started and left running goes too, as the job does on Windows. The
            // group is signalled before the reap: the unreaped zombie keeps its id reserved
            // (ESRCH when the group is empty). The reap then returns at once.
            kill(-pid, SIGKILL);
            result.status = ProcessStatus::EXITED;
            result.exit_code = WaitChild(pid);
            break;
        }
        if (exited == kChildGone) {
            // Reaped by something else: it has exited, status unknown. Its group is not
            // signalled, since the id may already be reused; anything it started is left running.
            if (pipe_open) ReadAvailable(read_fd, result.output, options.max_output);
            result.status = ProcessStatus::EXITED;
            break;
        }
        stop = CheckStop(options, start);
        if (stop != StopReason::NONE) {
            KillAndReap(pid);
            result.status = StatusFor(stop);
            break;
        }
    }
    close(read_fd);
    return result;
#endif
}

} // namespace kiosk_import

#endif // defined(C_KIOSK)
