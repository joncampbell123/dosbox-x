#include "config.h"

#if defined(C_KIOSK)

#include "kiosk_host.h"
#include "logging.h"
#include "SDL.h"

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <algorithm>
#include <sstream>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <direct.h>
#include <cwchar>
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#endif

#if defined(HAVE_LIBSYSTEMD)
#include <systemd/sd-daemon.h>
#endif

namespace {

#if defined(_WIN32)
std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int needed = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) return L"";
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &out[0], needed);
    return out;
}

std::string WideToUtf8(const std::wstring& ws) {
    if (ws.empty()) return "";
    int needed = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return "";
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), static_cast<int>(ws.size()), &out[0], needed, nullptr, nullptr);
    return out;
}

bool EnsureDirRecursiveWide(const std::wstring& dir_path) {
    if (dir_path.empty()) return false;
    std::wstring cur;
    for (size_t i = 0; i < dir_path.size(); ++i) {
        wchar_t c = dir_path[i];
        cur.push_back(c);
        if ((c == L'\\' || c == L'/') && cur.size() > 1) {
            if (cur.size() == 3 && cur[1] == L':') continue;
            _wmkdir(cur.c_str());
        }
    }
    _wmkdir(dir_path.c_str());
    DWORD attrs = GetFileAttributesW(dir_path.c_str());
    return (attrs != INVALID_FILE_ATTRIBUTES) && ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0);
}
#else
bool EqualsIgnoreCaseAscii(const char* a, const char* b) {
    if (!a || !b) return false;
    while (*a && *b) {
        if (std::tolower(static_cast<unsigned char>(*a)) !=
            std::tolower(static_cast<unsigned char>(*b))) {
            return false;
        }
        ++a;
        ++b;
    }
    return (*a == '\0' && *b == '\0');
}
#endif

} // anonymous namespace

KioskHostProfile KioskHost::DetectHostProfile() {
#if defined(_WIN32)
    return KioskHostProfile::DESKTOP_BIG_PICTURE;
#else
    const char* force_appliance = std::getenv("DOSBOX_KIOSK_APPLIANCE");
    if (force_appliance && (std::strcmp(force_appliance, "1") == 0 ||
                            EqualsIgnoreCaseAscii(force_appliance, "true"))) {
        return KioskHostProfile::APPLIANCE_KMSDRM;
    }

    const char* video_drv = std::getenv("SDL_VIDEODRIVER");
    if (video_drv && EqualsIgnoreCaseAscii(video_drv, "kmsdrm")) {
        return KioskHostProfile::APPLIANCE_KMSDRM;
    }

    const char* display = std::getenv("DISPLAY");
    const char* wayland = std::getenv("WAYLAND_DISPLAY");
    const bool has_desktop_session =
        (display && display[0] != '\0') || (wayland && wayland[0] != '\0');
    if (!has_desktop_session && access("/var/lib/dosbox-kiosk", W_OK) == 0) {
        return KioskHostProfile::APPLIANCE_KMSDRM;
    }

    return KioskHostProfile::DESKTOP_BIG_PICTURE;
#endif
}

const char* KioskHost::GetHostProfileDisplayName(KioskHostProfile profile) {
    switch (profile) {
        case KioskHostProfile::APPLIANCE_KMSDRM:
            return "Buildroot KMSDRM Appliance";
        case KioskHostProfile::DESKTOP_BIG_PICTURE:
        default:
            return "Desktop Big-Picture";
    }
}

namespace {
std::string HostToLowerAscii(const std::string& s) {
    std::string out(s);
    for (size_t i = 0; i < out.size(); ++i) {
        if (out[i] >= 'A' && out[i] <= 'Z') out[i] = static_cast<char>(out[i] - 'A' + 'a');
    }
    return out;
}
} // anonymous namespace

std::string KioskHost::NormalizeDirPath(const std::string& path) {
    std::string out = path;
    while (out.size() > 1) {
        const char back = out[out.size() - 1];
#if defined(_WIN32)
        if (back != '/' && back != '\\') break;
        // Preserve Windows drive root trailing slash ("E:\")
        if (out.size() == 3 && out[1] == ':') break;
#else
        if (back != '/') break;
#endif
        out.pop_back();
    }
    return out;
}

bool KioskHost::PathIsWithin(const std::string& file_path, const std::string& mount_path) {
    const std::string norm_mount = NormalizeDirPath(mount_path);
    if (norm_mount.empty() || file_path.size() < norm_mount.size()) {
        return false;
    }

    std::string lhs = file_path;
    std::string rhs = norm_mount;
#if defined(_WIN32)
    for (size_t i = 0; i < lhs.size(); ++i) {
        if (lhs[i] == '\\') lhs[i] = '/';
    }
    for (size_t i = 0; i < rhs.size(); ++i) {
        if (rhs[i] == '\\') rhs[i] = '/';
    }
    lhs = HostToLowerAscii(lhs);
    rhs = HostToLowerAscii(rhs);
#endif
    if (lhs.compare(0, rhs.size(), rhs) != 0) {
        return false;
    }
    if (lhs.size() == rhs.size()) {
        return true;
    }
    if (!rhs.empty() && rhs[rhs.size() - 1] == '/') {
        return true;
    }
    return lhs[rhs.size()] == '/';
}

std::string KioskHost::JoinPath(const std::string& base, const std::string& child) {
    if (base.empty()) return child;
    if (child.empty()) return base;
#if defined(_WIN32)
    const char sep = '\\';
#else
    const char sep = '/';
#endif
    const char last = base[base.size() - 1];
    if (last == '/' || last == '\\') {
        return base + child;
    }
    return base + sep + child;
}

bool KioskHost::EnsureDirectoryRecursive(const std::string& dir_path) {
    if (dir_path.empty()) return false;
#if defined(_WIN32)
    return EnsureDirRecursiveWide(Utf8ToWide(dir_path));
#else
    std::string cur;
    for (size_t i = 0; i < dir_path.size(); ++i) {
        char c = dir_path[i];
        cur.push_back(c);
        if ((c == '/' || c == '\\') && cur.size() > 1) {
            mkdir(cur.c_str(), 0755);
        }
    }
    mkdir(dir_path.c_str(), 0755);
    struct stat st;
    return (stat(dir_path.c_str(), &st) == 0) && S_ISDIR(st.st_mode);
#endif
}

bool KioskHost::FileExists(const std::string& file_path) {
    if (file_path.empty()) return false;
#if defined(_WIN32)
    std::wstring wp = Utf8ToWide(file_path);
    if (wp.empty()) return false;
    DWORD attrs = GetFileAttributesW(wp.c_str());
    return (attrs != INVALID_FILE_ATTRIBUTES) && ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0);
#else
    struct stat st;
    return (stat(file_path.c_str(), &st) == 0) && S_ISREG(st.st_mode);
#endif
}

bool KioskHost::IsEmptyRegularFile(const std::string& file_path) {
    if (file_path.empty()) return false;
#if defined(_WIN32)
    const std::wstring wp = Utf8ToWide(file_path);
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (wp.empty() || !GetFileAttributesExW(wp.c_str(), GetFileExInfoStandard, &data)) return false;
    if (data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_DEVICE)) return false;
    return data.nFileSizeHigh == 0 && data.nFileSizeLow == 0;
#else
    struct stat st;
    return (stat(file_path.c_str(), &st) == 0) && S_ISREG(st.st_mode) && st.st_size == 0;
#endif
}

bool KioskHost::IsFileConfirmedMissing(const std::string& file_path) {
    if (file_path.empty()) return true;
#if defined(_WIN32)
    std::wstring wp = Utf8ToWide(file_path);
    if (wp.empty()) return false;
    DWORD attrs = GetFileAttributesW(wp.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES) {
        return false; // Path exists (file or directory)
    }
    const DWORD err = GetLastError();
    return (err == ERROR_FILE_NOT_FOUND ||
            err == ERROR_PATH_NOT_FOUND ||
            err == ERROR_NOT_READY ||
            err == ERROR_DEV_NOT_EXIST);
#else
    struct stat st;
    if (stat(file_path.c_str(), &st) == 0) {
        return false; // Path exists
    }
    return (errno == ENOENT || errno == ENOTDIR);
#endif
}

std::FILE* KioskHost::OpenFile(const std::string& path, const char* mode) {
    if (path.empty() || mode == nullptr) return nullptr;
#if defined(_WIN32)
    const std::wstring wpath = Utf8ToWide(path);
    if (wpath.empty()) return nullptr;
    const std::wstring wmode(mode, mode + std::strlen(mode));
    return _wfopen(wpath.c_str(), wmode.c_str());
#else
    return std::fopen(path.c_str(), mode);
#endif
}

bool KioskHost::RemoveFile(const std::string& path) {
    if (path.empty()) return false;
#if defined(_WIN32)
    const std::wstring wpath = Utf8ToWide(path);
    return !wpath.empty() && _wremove(wpath.c_str()) == 0;
#else
    return std::remove(path.c_str()) == 0;
#endif
}

bool KioskHost::RenameFile(const std::string& from, const std::string& to) {
    if (from.empty() || to.empty()) return false;
#if defined(_WIN32)
    const std::wstring wfrom = Utf8ToWide(from);
    const std::wstring wto = Utf8ToWide(to);
    return !wfrom.empty() && !wto.empty() && _wrename(wfrom.c_str(), wto.c_str()) == 0;
#else
    return std::rename(from.c_str(), to.c_str()) == 0;
#endif
}

bool KioskHost::MoveFileReplacing(const std::string& from, const std::string& to) {
    if (from.empty() || to.empty()) return false;
#if defined(_WIN32)
    const std::wstring wfrom = Utf8ToWide(from);
    const std::wstring wto = Utf8ToWide(to);
    return !wfrom.empty() && !wto.empty() &&
           MoveFileExW(wfrom.c_str(), wto.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
#else
    return std::rename(from.c_str(), to.c_str()) == 0; // POSIX rename replaces atomically
#endif
}

std::FILE* KioskHost::CreateNewFile(const std::string& path) {
    if (path.empty()) return nullptr;
#if defined(_WIN32)
    const std::wstring wpath = Utf8ToWide(path);
    if (wpath.empty()) return nullptr;
    const int fd = _wopen(wpath.c_str(), _O_CREAT | _O_EXCL | _O_WRONLY | _O_BINARY, _S_IREAD | _S_IWRITE);
    if (fd < 0) return nullptr;
    std::FILE* f = _fdopen(fd, "wb");
    if (f == nullptr) {
        _close(fd);
        _wremove(wpath.c_str());
    }
    return f;
#else
    const int fd = ::open(path.c_str(), O_CREAT | O_EXCL | O_WRONLY, 0644);
    if (fd < 0) return nullptr;
    std::FILE* f = ::fdopen(fd, "wb");
    if (f == nullptr) {
        ::close(fd);
        ::unlink(path.c_str());
    }
    return f;
#endif
}

#if defined(_WIN32)
std::wstring KioskHost::ToWide(const std::string& utf8_path) {
    return Utf8ToWide(utf8_path);
}
#endif

bool KioskHost::ReadFileToString(const std::string& path, std::string& out, size_t max_bytes) {
    out.clear();
    std::FILE* f = OpenFile(path, "rb");
    if (f == nullptr) return false;
    char buf[65536];
    bool ok = true;
    for (;;) {
        const size_t n = std::fread(buf, 1, sizeof(buf), f);
        if (n > 0) {
            if (out.size() + n > max_bytes) { ok = false; break; }
            out.append(buf, n);
        }
        if (n < sizeof(buf)) {
            ok = (std::ferror(f) == 0);
            break;
        }
    }
    std::fclose(f);
    if (!ok) out.clear();
    return ok;
}

bool KioskHost::WriteStringToFile(const std::string& path, const std::string& data) {
    std::FILE* f = OpenFile(path, "wb");
    if (f == nullptr) return false;
    const bool wrote = data.empty() || std::fwrite(data.data(), 1, data.size(), f) == data.size();
    const bool closed = (std::fclose(f) == 0);
    return wrote && closed;
}

std::string KioskHost::GetEmulatorPath(const std::string& path) {
#if defined(_WIN32)
    bool ascii = true;
    for (size_t i = 0; i < path.size(); ++i) {
        if (static_cast<unsigned char>(path[i]) >= 0x80) { ascii = false; break; }
    }
    if (ascii) return path; // The common case: no file system call
    const std::wstring wpath = Utf8ToWide(path);
    if (wpath.empty()) return path;
    const DWORD needed = GetShortPathNameW(wpath.c_str(), nullptr, 0);
    if (needed == 0) return path; // Missing path or no access
    std::wstring shortp(static_cast<size_t>(needed), L'\0');
    const DWORD len = GetShortPathNameW(wpath.c_str(), &shortp[0], needed);
    if (len == 0 || len >= needed) return path;
    shortp.resize(len);
    for (size_t i = 0; i < shortp.size(); ++i) {
        if (shortp[i] >= 0x80) {
            // A component has no ASCII short name (8.3 names disabled on the volume, or letters
            // outside the OEM code page): DOSBox-X will not be able to open this path
            static std::atomic<bool> warned(false);
            if (!warned.exchange(true)) {
                LOG_MSG("KIOSK: No ASCII short form for '%s'; DOSBox-X cannot open it (enable 8.3 names or use an ASCII folder)",
                        path.c_str());
            }
            return path;
        }
    }
    return WideToUtf8(shortp);
#else
    return path; // DOSBox-X opens POSIX paths as the bytes given (UTF-8)
#endif
}

std::string KioskHost::GetDataRootDir() {
#if defined(_WIN32)
    const wchar_t* local_app = _wgetenv(L"LOCALAPPDATA");
    if (local_app && local_app[0] != L'\0') {
        std::string utf8 = WideToUtf8(std::wstring(local_app) + L"\\DOSBox-Kiosk");
        if (!utf8.empty()) return utf8;
    }
    const wchar_t* app_data = _wgetenv(L"APPDATA");
    if (app_data && app_data[0] != L'\0') {
        std::string utf8 = WideToUtf8(std::wstring(app_data) + L"\\DOSBox-Kiosk");
        if (!utf8.empty()) return utf8;
    }
    return ".";
#else
    if (access("/var/lib/dosbox-kiosk", W_OK) == 0) {
        return "/var/lib/dosbox-kiosk";
    }
    const char* xdg_data = std::getenv("XDG_DATA_HOME");
    if (xdg_data && xdg_data[0] != '\0') {
        return JoinPath(xdg_data, "dosbox-kiosk");
    }
    const char* home = std::getenv("HOME");
    if (home && home[0] != '\0') {
        return JoinPath(JoinPath(JoinPath(home, ".local"), "share"), "dosbox-kiosk");
    }
    return ".";
#endif
}

std::string KioskHost::GetConfigDir(const std::string& root_override) {
    const std::string root = root_override.empty() ? GetDataRootDir() : root_override;
    return JoinPath(root, "config");
}

std::string KioskHost::GetMediaPoolDir(const std::string& root_override) {
    const std::string root = root_override.empty() ? GetDataRootDir() : root_override;
    return JoinPath(root, "media_pool");
}

std::string KioskHost::GetOSInstallersDir(const std::string& root_override) {
    const std::string root = root_override.empty() ? GetDataRootDir() : root_override;
    return JoinPath(root, "os_installers");
}

std::string KioskHost::GetIngestStagingDir(const std::string& root_override) {
    const std::string root = root_override.empty() ? GetDataRootDir() : root_override;
    return JoinPath(root, "ingest_staging");
}

std::string KioskHost::GetMachinesDir(const std::string& root_override) {
    const std::string root = root_override.empty() ? GetDataRootDir() : root_override;
    return JoinPath(root, "machines");
}

std::string KioskHost::GetIconCacheDir(const std::string& root_override) {
    const std::string root = root_override.empty() ? GetDataRootDir() : root_override;
    return JoinPath(JoinPath(root, "cache"), "icons");
}

std::string KioskHost::GetDefaultDatabasePath(const std::string& root_override) {
    const std::string root = root_override.empty() ? GetDataRootDir() : root_override;
    if (root_override.empty() && root == ".") {
        return JoinPath(".", "dosbox-kiosk-catalog.db");
    }
    return JoinPath(root, "catalog.db");
}

std::string KioskHost::GetDefaultBaseConfPath(const std::string& root_override) {
    return JoinPath(GetConfigDir(root_override), "kiosk_base.conf");
}

std::string KioskHost::GetDefaultMapperPath(const std::string& root_override) {
    return JoinPath(GetConfigDir(root_override), "kiosk_mapper.map");
}

std::string KioskHost::GetApplianceDataNotice() {
    const char* appliance = std::getenv("DOSBOX_KIOSK_APPLIANCE");
    if (!appliance || std::strcmp(appliance, "1") != 0) return "";
    const char* override_path = std::getenv("DOSBOX_KIOSK_DATA_STATUS");
    const std::string path = (override_path && *override_path) ? override_path : "/run/kiosk-data-unavailable";
    std::string reason;
    if (!ReadFileToString(path, reason, 4096)) return "";
    // One short line for a toast: the first line, without trailing whitespace or control bytes
    const size_t eol = reason.find_first_of("\r\n");
    if (eol != std::string::npos) reason.erase(eol);
    for (size_t i = 0; i < reason.size(); ++i) {
        if (static_cast<unsigned char>(reason[i]) < 0x20) reason[i] = ' ';
    }
    while (!reason.empty() && reason.back() == ' ') reason.pop_back();
    if (reason.size() > 24) reason.resize(24); // The toast must stay one line at 640 px
    return reason.empty() ? std::string("unknown reason") : reason;
}

// "Announced this boot": in the session runtime directory, which a reboot clears
std::string KioskHost::ApplianceDataRepairMarker() {
    const char* override_path = std::getenv("DOSBOX_KIOSK_DATA_REPAIR_MARKER"); // Tests
    if (override_path && *override_path) return override_path;
    const std::string dir = GetSessionRuntimeDir();
    return dir.empty() ? std::string() : JoinPath(dir, "kiosk-data-repair-announced");
}

bool KioskHost::IsApplianceDataRepairPending() {
    const char* appliance = std::getenv("DOSBOX_KIOSK_APPLIANCE");
    if (!appliance || std::strcmp(appliance, "1") != 0) return false;
    const char* override_path = std::getenv("DOSBOX_KIOSK_DATA_REPAIRED");
    const std::string path = (override_path && *override_path) ? override_path : "/run/kiosk-data-repaired";
    if (!FileExists(path)) return false;
    const std::string marker = ApplianceDataRepairMarker();
    return !marker.empty() && !FileExists(marker);
}

bool KioskHost::MarkApplianceDataRepairAnnounced() {
    const std::string marker = ApplianceDataRepairMarker();
    if (marker.empty()) return false;
    std::FILE* f = OpenFile(marker, "wx"); // Exclusive: only one session claims it
    if (!f) {
        if (!FileExists(marker)) LOG_MSG("KIOSK: Could not record that the data repair was announced (%s)", marker.c_str());
        return false;
    }
    return std::fclose(f) == 0;
}

void KioskHost::ForgetApplianceDataRepairAnnouncement() {
    const std::string marker = ApplianceDataRepairMarker();
    if (!marker.empty()) RemoveFile(marker);
}

bool KioskHost::EnsureDataDirectories(const std::string& root_override) {
    const std::string root = root_override.empty() ? GetDataRootDir() : root_override;
    bool ok = EnsureDirectoryRecursive(root);
    ok = EnsureDirectoryRecursive(GetConfigDir(root)) && ok;
    ok = EnsureDirectoryRecursive(GetMediaPoolDir(root)) && ok;
    ok = EnsureDirectoryRecursive(GetOSInstallersDir(root)) && ok;
    ok = EnsureDirectoryRecursive(GetIngestStagingDir(root)) && ok;
    ok = EnsureDirectoryRecursive(GetMachinesDir(root)) && ok;
    ok = EnsureDirectoryRecursive(GetIconCacheDir(root)) && ok;
    return ok;
}

namespace {

#if !defined(_WIN32)
std::string PrivateSessionDirPath() {
    std::ostringstream ss;
    ss << "/tmp/dosbox-kiosk-" << static_cast<unsigned long>(::geteuid())
       << "-" << static_cast<unsigned long>(::getpid());
    return ss.str();
}

bool UsesSharedXdgRuntimeDir() {
    const char* xdg_dir = std::getenv("XDG_RUNTIME_DIR");
    return xdg_dir && *xdg_dir;
}
#endif

// "<stem>.<ext>", or "<stem>_<pid>.<ext>" in a directory other processes share
std::string SessionFileName(const char* stem, const char* ext) {
    std::ostringstream ss;
    ss << stem;
#if !defined(_WIN32)
    if (UsesSharedXdgRuntimeDir()) {
        ss << "_" << static_cast<unsigned long>(::getpid());
    }
#endif
    ss << "." << ext;
    return ss.str();
}

} // namespace

std::string KioskHost::GetSessionRuntimeDir() {
#if defined(_WIN32)
    // Wide, as UTF-8: the narrow variable is in the ANSI code page (see GetDataRootDir)
    const wchar_t* temp_dir = _wgetenv(L"TEMP");
    if (!temp_dir || !*temp_dir) {
        temp_dir = _wgetenv(L"TMP");
    }
    if (temp_dir && *temp_dir) {
        const std::string utf8 = WideToUtf8(temp_dir);
        if (!utf8.empty()) return utf8;
    }
    return ".";
#else
    if (UsesSharedXdgRuntimeDir()) {
        return std::getenv("XDG_RUNTIME_DIR");
    }
    // /tmp is world-writable: only use a directory we created (or already own) with 0700
    const std::string dir = PrivateSessionDirPath();
    if (::mkdir(dir.c_str(), 0700) != 0 && errno != EEXIST) {
        LOG_MSG("KIOSK: Unable to create session directory '%s' (errno %d)", dir.c_str(), errno);
        return "";
    }
    struct stat st;
    if (::lstat(dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode) ||
        st.st_uid != ::geteuid() || (st.st_mode & 077) != 0) {
        LOG_MSG("KIOSK: Refusing untrusted session directory '%s' (must be a 0700 directory we own); kiosk launches are disabled", dir.c_str());
        return "";
    }
    return dir;
#endif
}

std::string KioskHost::GetSessionDispatchImagePath() {
    const std::string dir = GetSessionRuntimeDir();
    return dir.empty() ? std::string() : JoinPath(dir, SessionFileName("kiosk_dispatch", "img"));
}

std::string KioskHost::GetSessionConfPath() {
    const std::string dir = GetSessionRuntimeDir();
    return dir.empty() ? std::string() : JoinPath(dir, SessionFileName("kiosk_session", "conf"));
}

void KioskHost::RemoveSessionRuntimeDirIfEmpty() {
#if !defined(_WIN32)
    (void)::rmdir(PrivateSessionDirPath().c_str()); // Fails harmlessly while files remain
#endif
}

bool KioskHost::IsSystemdSupportCompiled() {
#if defined(HAVE_LIBSYSTEMD)
    return true;
#else
    return false;
#endif
}

void KioskHost::NotifySystemdReady() {
#if defined(HAVE_LIBSYSTEMD)
    sd_notify(0, "READY=1");
#endif
}

void KioskHost::NotifySystemdStopping() {
#if defined(HAVE_LIBSYSTEMD)
    sd_notify(0, "STOPPING=1");
#endif
}

void KioskHost::PingSystemdWatchdog(uint32_t min_interval_ms) {
#if defined(HAVE_LIBSYSTEMD)
    static std::atomic<uint32_t> last_ping_ms(0);
    const uint32_t now_ms = SDL_GetTicks();
    uint32_t prev_ms = last_ping_ms.load(std::memory_order_relaxed);
    if (prev_ms != 0 && static_cast<uint32_t>(now_ms - prev_ms) < min_interval_ms) {
        return;
    }
    if (last_ping_ms.compare_exchange_strong(prev_ms, now_ms, std::memory_order_relaxed)) {
        sd_notify(0, "WATCHDOG=1");
    }
#else
    (void)min_interval_ms;
#endif
}

#endif // defined(C_KIOSK)
