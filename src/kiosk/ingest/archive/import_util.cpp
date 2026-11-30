#include "config.h"

#if defined(C_KIOSK)

// String, path and file-system helpers shared by the archive import stages.

#include "import_util.h"
#include "../signature_matcher.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#include <direct.h>
#else
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace kiosk_import {

// ============================================================================
// String & Path Helpers (C++14, Win32 UTF-8 + POSIX)
// ============================================================================

std::string ToLowerAscii(const std::string& s) {
    std::string out = s;
    for (size_t i = 0; i < out.size(); ++i) {
        out[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(out[i])));
    }
    return out;
}

std::string ToUpperAscii(const std::string& s) {
    std::string out = s;
    for (size_t i = 0; i < out.size(); ++i) {
        out[i] = static_cast<char>(std::toupper(static_cast<unsigned char>(out[i])));
    }
    return out;
}

std::string Trim(const std::string& s) {
    size_t start = s.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) return "";
    size_t end = s.find_last_not_of(" \t\r\n");
    return s.substr(start, end - start + 1);
}

bool EndsWithLower(const std::string& s, const std::string& suffix) {
    if (s.size() < suffix.size()) return false;
    return ToLowerAscii(s.substr(s.size() - suffix.size())) == suffix;
}

bool StartsWithLower(const std::string& s, const std::string& prefix) {
    if (s.size() < prefix.size()) return false;
    return ToLowerAscii(s.substr(0, prefix.size())) == prefix;
}

std::string NormalizeSlashes(const std::string& p) {
    std::string out = p;
    for (size_t i = 0; i < out.size(); ++i) {
        if (out[i] == '\\') out[i] = '/';
    }
    while (out.size() > 1 && out.back() == '/') {
        if (out.size() == 3 && out[1] == ':') break; // keep "C:/"
        out.pop_back();
    }
    return out;
}

std::string JoinPath(const std::string& a, const std::string& b) {
    if (a.empty()) return NormalizeSlashes(b);
    if (b.empty()) return NormalizeSlashes(a);
    std::string na = NormalizeSlashes(a);
    std::string nb = NormalizeSlashes(b);
    while (!nb.empty() && nb.front() == '/') nb.erase(nb.begin());
    if (na.back() == '/') return na + nb;
    return na + "/" + nb;
}

// Preserves native POSIX entry names (including literal backslashes) during filesystem traversal
std::string JoinNativePath(const std::string& dir, const std::string& entry_name) {
#if defined(_WIN32)
    return JoinPath(dir, entry_name);
#else
    if (dir.empty()) return entry_name;
    if (dir.back() == '/') return dir + entry_name;
    return dir + "/" + entry_name;
#endif
}

std::string BasenameOf(const std::string& p) {
    std::string np = NormalizeSlashes(p);
    size_t pos = np.find_last_of('/');
    return (pos == std::string::npos) ? np : np.substr(pos + 1);
}

std::string DirnameOf(const std::string& p) {
    std::string np = NormalizeSlashes(p);
    size_t pos = np.find_last_of('/');
    if (pos == std::string::npos) return ".";
    if (pos == 0) return "/";
    return np.substr(0, pos);
}

std::string StemOf(const std::string& filename) {
    std::string base = BasenameOf(filename);
    size_t dot = base.find_last_of('.');
    return (dot == std::string::npos) ? base : base.substr(0, dot);
}

uint16_t ReadLe16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t ReadLe32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

std::string GenerateUniqueId(const std::string& prefix, const std::string& seed) {
    static uint32_t s_counter = 0;
    ++s_counter;
    std::ostringstream ss;
    ss << seed << "|" << static_cast<unsigned long long>(std::time(nullptr)) << "|" << s_counter;
    std::string combined = ss.str();
    uint32_t h1 = SignatureMatcher::ComputeCrc32(combined.data(), combined.size());
    std::string rev(combined.rbegin(), combined.rend());
    uint32_t h2 = SignatureMatcher::ComputeCrc32(rev.data(), rev.size());
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%s-%08x-%04x", prefix.c_str(), h1, h2 & 0xFFFFU);
    return std::string(buf);
}

#if defined(_WIN32)
std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return std::wstring();
    int needed = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) {
        needed = MultiByteToWideChar(CP_ACP, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
        if (needed <= 0) return std::wstring();
        std::wstring w(static_cast<size_t>(needed), L'\0');
        MultiByteToWideChar(CP_ACP, 0, s.c_str(), static_cast<int>(s.size()), &w[0], needed);
        return w;
    }
    std::wstring w(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &w[0], needed);
    return w;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return std::string();
    int needed = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return std::string();
    std::string s(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), &s[0], needed, nullptr, nullptr);
    return s;
}
#endif

bool PathExists(const std::string& path) {
#if defined(_WIN32)
    DWORD attr = GetFileAttributesW(Utf8ToWide(path).c_str());
    return (attr != INVALID_FILE_ATTRIBUTES);
#else
    struct stat st;
    return (stat(path.c_str(), &st) == 0);
#endif
}

bool IsDirectory(const std::string& path) {
#if defined(_WIN32)
    DWORD attr = GetFileAttributesW(Utf8ToWide(path).c_str());
    return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) != 0);
#else
    struct stat st;
    return (stat(path.c_str(), &st) == 0) && S_ISDIR(st.st_mode);
#endif
}

uint64_t GetFileSizeBytes(const std::string& path) {
#if defined(_WIN32)
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (!GetFileAttributesExW(Utf8ToWide(path).c_str(), GetFileExInfoStandard, &fad)) return 0;
    ULARGE_INTEGER sz;
    sz.LowPart = fad.nFileSizeLow;
    sz.HighPart = fad.nFileSizeHigh;
    return sz.QuadPart;
#else
    struct stat st;
    if (stat(path.c_str(), &st) != 0) return 0;
    return static_cast<uint64_t>(st.st_size);
#endif
}

bool MakeDirSingle(const std::string& dir) {
    if (dir.empty() || IsDirectory(dir)) return true;
#if defined(_WIN32)
    if (CreateDirectoryW(Utf8ToWide(dir).c_str(), nullptr)) return true;
    return (GetLastError() == ERROR_ALREADY_EXISTS) && IsDirectory(dir);
#else
    if (mkdir(dir.c_str(), 0755) == 0) return true;
    return (errno == EEXIST) && IsDirectory(dir);
#endif
}

bool MakeDirRecursive(const std::string& path) {
    std::string np = NormalizeSlashes(path);
    if (np.empty() || IsDirectory(np)) return true;

    std::string cur;
    size_t pos = 0;
    if (np.size() >= 2 && std::isalpha(static_cast<unsigned char>(np[0])) && np[1] == ':') {
        cur = np.substr(0, 2);
        pos = 2;
        if (pos < np.size() && np[pos] == '/') {
            cur.push_back('/');
            ++pos;
        }
    } else if (!np.empty() && np[0] == '/') {
        cur = "/";
        pos = 1;
    }

    while (pos < np.size()) {
        size_t next = np.find('/', pos);
        std::string seg = (next == std::string::npos) ? np.substr(pos) : np.substr(pos, next - pos);
        if (!seg.empty()) {
            if (!cur.empty() && cur.back() != '/') cur.push_back('/');
            cur += seg;
            if (!MakeDirSingle(cur)) return false;
        }
        if (next == std::string::npos) break;
        pos = next + 1;
    }
    return IsDirectory(np);
}

bool ListDirEntries(const std::string& dir, std::vector<FsDirEntry>& out_entries) {
    out_entries.clear();
#if defined(_WIN32)
    std::wstring pattern = Utf8ToWide(JoinPath(dir, "*"));
    WIN32_FIND_DATAW ffd;
    HANDLE h = FindFirstFileW(pattern.c_str(), &ffd);
    if (h == INVALID_HANDLE_VALUE) return false;
    do {
        std::string name = WideToUtf8(ffd.cFileName);
        if (name == "." || name == "..") continue;
        // Skip symlinks / junctions / reparse points to keep folder staging strictly in-tree
        if ((ffd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) continue;
        FsDirEntry e;
        e.name = name;
        e.is_dir = ((ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0);
        out_entries.push_back(e);
    } while (FindNextFileW(h, &ffd));
    FindClose(h);
    return true;
#else
    DIR* d = opendir(dir.c_str());
    if (!d) return false;
    struct dirent* ent = nullptr;
    while ((ent = readdir(d)) != nullptr) {
        std::string name(ent->d_name);
        if (name == "." || name == "..") continue;
        std::string full = JoinNativePath(dir, name);
        struct stat lst;
        if (lstat(full.c_str(), &lst) != 0) continue;
        if (S_ISLNK(lst.st_mode)) continue; // Skip symlinks
        if (!S_ISDIR(lst.st_mode) && !S_ISREG(lst.st_mode)) continue; // Regular files & dirs only
        FsDirEntry e;
        e.name = name;
        e.is_dir = S_ISDIR(lst.st_mode);
        out_entries.push_back(e);
    }
    closedir(d);
    return true;
#endif
}

void WalkFilesRecursive(const std::string& root, std::vector<std::string>& out_files, int depth) {
    if (depth > 32) return;
    std::vector<FsDirEntry> entries;
    if (!ListDirEntries(root, entries)) return;
    for (size_t i = 0; i < entries.size(); ++i) {
        std::string full = JoinNativePath(root, entries[i].name);
        if (entries[i].is_dir) {
            WalkFilesRecursive(full, out_files, depth + 1);
        } else {
            out_files.push_back(full);
        }
    }
}

bool RemoveFileQuiet(const std::string& path) {
#if defined(_WIN32)
    std::wstring w = Utf8ToWide(path);
    SetFileAttributesW(w.c_str(), FILE_ATTRIBUTE_NORMAL);
    return DeleteFileW(w.c_str()) != 0;
#else
    return unlink(path.c_str()) == 0;
#endif
}

bool RemoveTreeRecursive(const std::string& path, int depth) {
    if (depth > 48 || !PathExists(path)) return true;
    if (!IsDirectory(path)) {
        return RemoveFileQuiet(path);
    }
    std::vector<FsDirEntry> entries;
    ListDirEntries(path, entries);
    for (size_t i = 0; i < entries.size(); ++i) {
        RemoveTreeRecursive(JoinNativePath(path, entries[i].name), depth + 1);
    }
#if defined(_WIN32)
    return RemoveDirectoryW(Utf8ToWide(path).c_str()) != 0;
#else
    return rmdir(path.c_str()) == 0;
#endif
}

bool ReadFileToBytes(const std::string& path, std::vector<uint8_t>& out_data, size_t max_bytes) {
    out_data.clear();
#if defined(_WIN32)
    FILE* f = _wfopen(Utf8ToWide(path).c_str(), L"rb");
#else
    FILE* f = std::fopen(path.c_str(), "rb");
#endif
    if (!f) return false;
    if (std::fseek(f, 0, SEEK_END) != 0) {
        std::fclose(f);
        return false;
    }
    long sz = std::ftell(f);
    if (sz < 0 || static_cast<size_t>(sz) > max_bytes) {
        std::fclose(f);
        return false;
    }
    std::fseek(f, 0, SEEK_SET);
    out_data.resize(static_cast<size_t>(sz));
    if (sz > 0 && std::fread(out_data.data(), 1, static_cast<size_t>(sz), f) != static_cast<size_t>(sz)) {
        std::fclose(f);
        out_data.clear();
        return false;
    }
    std::fclose(f);
    return true;
}

bool ReadFilePrefixToBytes(const std::string& path, std::vector<uint8_t>& out_data, size_t max_bytes) {
    out_data.clear();
#if defined(_WIN32)
    FILE* f = _wfopen(Utf8ToWide(path).c_str(), L"rb");
#else
    FILE* f = std::fopen(path.c_str(), "rb");
#endif
    if (!f) return false;
    out_data.resize(max_bytes);
    size_t got = std::fread(out_data.data(), 1, max_bytes, f);
    bool err = (std::ferror(f) != 0);
    std::fclose(f);
    if (err) {
        out_data.clear();
        return false;
    }
    out_data.resize(got);
    return true;
}

bool WriteBytesToFile(const std::string& path, const uint8_t* data, size_t size) {
    MakeDirRecursive(DirnameOf(path));
#if defined(_WIN32)
    FILE* f = _wfopen(Utf8ToWide(path).c_str(), L"wb");
#else
    FILE* f = std::fopen(path.c_str(), "wb");
#endif
    if (!f) return false;
    bool ok = true;
    if (size > 0) {
        ok = (std::fwrite(data, 1, size, f) == size);
    }
    if (std::fclose(f) != 0) ok = false;
    return ok;
}

bool CopyFileStream(const std::string& src, const std::string& dst) {
    MakeDirRecursive(DirnameOf(dst));
#if defined(_WIN32)
    FILE* in = _wfopen(Utf8ToWide(src).c_str(), L"rb");
    if (!in) return false;
    FILE* out = _wfopen(Utf8ToWide(dst).c_str(), L"wb");
#else
    FILE* in = std::fopen(src.c_str(), "rb");
    if (!in) return false;
    FILE* out = std::fopen(dst.c_str(), "wb");
#endif
    if (!out) {
        std::fclose(in);
        return false;
    }
    uint8_t buf[65536];
    bool ok = true;
    for (;;) {
        size_t n = std::fread(buf, 1, sizeof(buf), in);
        if (n > 0) {
            if (std::fwrite(buf, 1, n, out) != n) {
                ok = false;
                break;
            }
        }
        if (n < sizeof(buf)) {
            if (std::ferror(in)) ok = false;
            break;
        }
    }
    std::fclose(in);
    if (std::fclose(out) != 0) ok = false;
    return ok;
}

bool CopyDirRecursive(const std::string& src_dir, const std::string& dst_dir, bool overwrite, int depth) {
    if (depth > 32) return false;
    if (!MakeDirRecursive(dst_dir)) return false;
    std::vector<FsDirEntry> entries;
    if (!ListDirEntries(src_dir, entries)) return false;
    for (size_t i = 0; i < entries.size(); ++i) {
        std::string s = JoinNativePath(src_dir, entries[i].name);
        std::string d = JoinNativePath(dst_dir, entries[i].name);
        if (entries[i].is_dir) {
            if (!CopyDirRecursive(s, d, overwrite, depth + 1)) return false;
        } else {
            if (!overwrite && PathExists(d)) continue;
            if (!CopyFileStream(s, d)) return false;
        }
    }
    return true;
}

// Checks whether candidate path stays strictly inside root_dir (exact match or root_dir + "/" prefix).
bool IsPathInsideDir(const std::string& candidate, const std::string& root_dir) {
    if (candidate.empty() || root_dir.empty()) return false;
    std::string nc = NormalizeSlashes(candidate);
    std::string nr = NormalizeSlashes(root_dir);
#if defined(_WIN32)
    nc = ToLowerAscii(nc);
    nr = ToLowerAscii(nr);
#endif
    if (nc == nr) return true;
    if (nc.size() > nr.size() && nc.compare(0, nr.size(), nr) == 0) {
        if (nr.back() == '/' || nc[nr.size()] == '/') return true;
    }
    return false;
}

// Case-insensitive relative file resolution under base_dir, bounded inside optional sandbox_root.
std::string FindFileCaseInsensitive(
    const std::string& base_dir,
    const std::string& rel_path,
    const std::string& sandbox_root
) {
    // Reject absolute paths in rel_path when sandbox_root is enforced
    std::string norm_rel = NormalizeSlashes(rel_path);
    if (!sandbox_root.empty()) {
        if (norm_rel.empty() || norm_rel[0] == '/' ||
            (norm_rel.size() >= 2 && std::isalpha(static_cast<unsigned char>(norm_rel[0])) && norm_rel[1] == ':')) {
            return "";
        }
    }

    std::vector<std::string> parts;
    std::stringstream ss(norm_rel);
    std::string seg;
    while (std::getline(ss, seg, '/')) {
        if (seg.empty() || seg == ".") continue;
        parts.push_back(seg);
    }

    std::string cur = NormalizeSlashes(base_dir);
    for (size_t i = 0; i < parts.size(); ++i) {
        if (parts[i] == "..") {
            std::string parent = DirnameOf(cur);
            if (!sandbox_root.empty() && !IsPathInsideDir(parent, sandbox_root)) {
                return "";
            }
            cur = parent;
            continue;
        }
        std::vector<FsDirEntry> entries;
        if (!ListDirEntries(cur, entries)) return "";
        std::string want = ToLowerAscii(parts[i]);
        bool found = false;
        for (size_t j = 0; j < entries.size(); ++j) {
            if (ToLowerAscii(entries[j].name) == want) {
                cur = JoinPath(cur, entries[j].name);
                found = true;
                break;
            }
        }
        if (!found) return "";
    }
    if (!sandbox_root.empty() && !IsPathInsideDir(cur, sandbox_root)) {
        return "";
    }
    return (PathExists(cur) && !IsDirectory(cur)) ? cur : "";
}

} // namespace kiosk_import

#endif // defined(C_KIOSK)
