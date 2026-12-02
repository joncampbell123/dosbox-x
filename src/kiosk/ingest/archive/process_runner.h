#ifndef DOSBOX_KIOSK_INGEST_ARCHIVE_PROCESS_RUNNER_H
#define DOSBOX_KIOSK_INGEST_ARCHIVE_PROCESS_RUNNER_H

// Runs a subprocess without a shell and captures its combined output. Used by
// the archive import stages to drive innoextract. Internal to the import stages.
//
// The child gets stdout/stderr on one pipe and stdin from the null device. It
// inherits no other handle or descriptor of this process, with two limits: on
// Windows without PROC_THREAD_ATTRIBUTE_HANDLE_LIST (pre-Vista) it inherits every
// inheritable handle, and on POSIX descriptors at or above 65536 that are not
// close-on-exec are not closed. A timeout or a cancel kills it and anything it
// started (its job on Windows, its process group on POSIX); so does its normal
// exit for anything it left running. After a kill the call waits at most 5 s for
// the child (a task stuck in uninterruptible I/O cannot be killed sooner). On
// POSIX, if something else in the process reaps the child (SIGCHLD ignored, a
// waitpid(-1) elsewhere), its group is not signalled, because the id may have been
// reused; anything it started is then left running.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace kiosk_import {

enum class ProcessStatus {
    EXITED = 0,    // Ran and exited; exit_code holds its status
    START_FAILED,  // Never ran (missing program, exec failure, pipe/process creation failed),
                   // or waiting on it failed and it was killed; output says which
    TIMED_OUT,     // Killed after timeout_ms
    CANCELLED      // should_cancel returned true, before the start or while it ran
};

struct ProcessOptions {
    uint32_t timeout_ms = 0;                // 0 = no timeout
    std::function<bool()> should_cancel;    // Polled about every 50 ms on the calling thread; may be empty
    size_t max_output = 65536;              // Output past this is read and discarded
};

struct ProcessResult {
    ProcessStatus status = ProcessStatus::START_FAILED;
    int exit_code = -1;                     // Meaningful only for EXITED (-1 if killed by a signal)
    std::string output;                     // Combined stdout/stderr, or why the start failed
};

// exe_path is run as given (no PATH search). args do not include argv[0].
ProcessResult RunProcessCaptured(
    const std::string& exe_path,
    const std::vector<std::string>& args,
    const ProcessOptions& options = ProcessOptions()
);

} // namespace kiosk_import

#endif // DOSBOX_KIOSK_INGEST_ARCHIVE_PROCESS_RUNNER_H
