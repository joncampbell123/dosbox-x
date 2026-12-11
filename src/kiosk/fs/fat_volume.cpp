#include "config.h"

#if defined(C_KIOSK)

#include "fat_volume.h"
#include "../kiosk_host.h"
#include "bios_disk.h"
#include "logging.h"

#include <algorithm>
#include <cstdlib>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cstring>
#include <mutex>
#include <shared_mutex>
#include <sstream>
#include <thread>
#include <unordered_set>

#if defined(_WIN32)
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#include <cwchar>
#include <cwctype>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace {

const uint32_t kSector = 512U;
const size_t kMaxFatCacheSectors = 16384U; // 8 MB of clean FAT sectors
const uint32_t kMaxChainClusters = 1U << 22;
const char kJournalMagic[8] = {'K', 'S', 'K', 'J', 'R', 'N', 'L', '5'};
const char kJournalMagicV4[8] = {'K', 'S', 'K', 'J', 'R', 'N', 'L', '4'}; // Untagged; still recovered
const char kJournalMagicPrefix[7] = {'K', 'S', 'K', 'J', 'R', 'N', 'L'}; // Any version
const char kJournalEndMagic[8] = {'K', 'S', 'K', 'J', 'E', 'N', 'D', '5'};
const char kJournalEndMagicV4[8] = {'K', 'S', 'K', 'J', 'E', 'N', 'D', '4'};
const size_t kJournalHeaderSize = 8U + 8U + 8U + 4U + 4U; // v4; v5 adds u16 tag_len + tag
const size_t kMaxJournalTagBytes = 256U;
const size_t kJournalEntrySize = 8U + 2U * kSector; // lba | original | new
const size_t kJournalTrailerSize = 4U + 8U;
const uint64_t kMaxJournalBytes = 1ULL << 30;

std::atomic<int> g_commit_fault_after(-1);
std::atomic<bool> g_commit_fault_power_cut(true);
std::atomic<bool> g_commit_fault_invalidate(false);
std::atomic<int> g_rollback_fault_after(-1);
std::atomic<int> g_dir_sync_fault(-1); // Test hook: syncs to let through before one fails; -1 off

std::mutex g_owner_resolver_mutex;
std::function<KioskJournalOwnerState(const std::string&)> g_owner_resolver;

KioskJournalOwnerState ResolveJournalOwner(const std::string& tag) {
    std::function<KioskJournalOwnerState(const std::string&)> resolver;
    {
        std::lock_guard<std::mutex> guard(g_owner_resolver_mutex);
        resolver = g_owner_resolver;
    }
    return resolver ? resolver(tag) : KioskJournalOwnerState::UNKNOWN;
}

uint16_t ReadLe16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}

uint32_t ReadLe32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

uint64_t ReadLe64(const uint8_t* p) {
    return static_cast<uint64_t>(ReadLe32(p)) | (static_cast<uint64_t>(ReadLe32(p + 4)) << 32);
}

void WriteLe16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFU);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFU);
}

void WriteLe32(uint8_t* p, uint32_t v) {
    for (int i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>((v >> (8 * i)) & 0xFFU);
}

void AppendLe32(std::vector<uint8_t>& out, uint32_t v) {
    uint8_t b[4];
    WriteLe32(b, v);
    out.insert(out.end(), b, b + 4);
}

void AppendLe64(std::vector<uint8_t>& out, uint64_t v) {
    AppendLe32(out, static_cast<uint32_t>(v & 0xFFFFFFFFULL));
    AppendLe32(out, static_cast<uint32_t>(v >> 32));
}

uint32_t Crc32(const uint8_t* data, size_t len) {
    uint32_t crc = 0xFFFFFFFFU;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int k = 0; k < 8; ++k) {
            crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
        }
    }
    return ~crc;
}

std::string ToUpperAscii(const std::string& s) {
    std::string out(s);
    for (size_t i = 0; i < out.size(); ++i) {
        out[i] = static_cast<char>(std::toupper(static_cast<unsigned char>(out[i])));
    }
    return out;
}

std::string TrimAscii(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return std::string();
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

void AppendUtf8(std::string& out, uint32_t cp) {
    if (cp < 0x80U) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800U) {
        out.push_back(static_cast<char>(0xC0U | (cp >> 6)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else if (cp < 0x10000U) {
        out.push_back(static_cast<char>(0xE0U | (cp >> 12)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else {
        out.push_back(static_cast<char>(0xF0U | (cp >> 18)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 12) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    }
}

std::string Utf16ToUtf8(const std::vector<uint16_t>& in) {
    std::string out;
    for (size_t i = 0; i < in.size(); ++i) {
        uint32_t u = in[i];
        if (u == 0x0000U) break;
        if (u == 0xFFFFU) continue;
        if (u >= 0xD800U && u <= 0xDBFFU && i + 1 < in.size() && in[i + 1] >= 0xDC00U && in[i + 1] <= 0xDFFFU) {
            u = 0x10000U + ((u - 0xD800U) << 10) + (static_cast<uint32_t>(in[i + 1]) - 0xDC00U);
            ++i;
        } else if (u >= 0xD800U && u <= 0xDFFFU) {
            u = 0xFFFDU;
        }
        AppendUtf8(out, u);
    }
    return out;
}

std::vector<uint16_t> Utf8ToUtf16(const std::string& s) {
    std::vector<uint16_t> out;
    size_t i = 0;
    while (i < s.size()) {
        const uint8_t c = static_cast<uint8_t>(s[i]);
        uint32_t cp = 0xFFFDU;
        size_t len = 1;
        if (c < 0x80U) {
            cp = c;
        } else if ((c & 0xE0U) == 0xC0U && i + 1 < s.size()) {
            cp = ((c & 0x1FU) << 6) | (static_cast<uint8_t>(s[i + 1]) & 0x3FU);
            len = 2;
        } else if ((c & 0xF0U) == 0xE0U && i + 2 < s.size()) {
            cp = ((c & 0x0FU) << 12) | ((static_cast<uint8_t>(s[i + 1]) & 0x3FU) << 6) |
                 (static_cast<uint8_t>(s[i + 2]) & 0x3FU);
            len = 3;
        } else if ((c & 0xF8U) == 0xF0U && i + 3 < s.size()) {
            cp = ((c & 0x07U) << 18) | ((static_cast<uint8_t>(s[i + 1]) & 0x3FU) << 12) |
                 ((static_cast<uint8_t>(s[i + 2]) & 0x3FU) << 6) | (static_cast<uint8_t>(s[i + 3]) & 0x3FU);
            len = 4;
        }
        if (cp >= 0x10000U) {
            cp -= 0x10000U;
            out.push_back(static_cast<uint16_t>(0xD800U + (cp >> 10)));
            out.push_back(static_cast<uint16_t>(0xDC00U + (cp & 0x3FFU)));
        } else {
            out.push_back(static_cast<uint16_t>(cp));
        }
        i += len;
    }
    return out;
}

// "NAME    EXT" -> "NAME.EXT"
std::string ShortNameToDisplay(const uint8_t* e) {
    std::string base(reinterpret_cast<const char*>(e), 8);
    std::string ext(reinterpret_cast<const char*>(e + 8), 3);
    while (!base.empty() && base[base.size() - 1] == ' ') base.erase(base.size() - 1);
    while (!ext.empty() && ext[ext.size() - 1] == ' ') ext.erase(ext.size() - 1);
    if (!base.empty() && static_cast<uint8_t>(base[0]) == 0x05U) base[0] = static_cast<char>(0xE5);
    return ext.empty() ? base : (base + "." + ext);
}

uint8_t ShortNameChecksum(const uint8_t sfn[11]) {
    uint8_t sum = 0;
    for (int i = 0; i < 11; ++i) {
        sum = static_cast<uint8_t>(((sum & 1U) ? 0x80U : 0U) + (sum >> 1) + sfn[i]);
    }
    return sum;
}

bool IsValid83Char(char c) {
    const unsigned char uc = static_cast<unsigned char>(c);
    if (std::isalnum(uc)) return true;
    return std::strchr("$%'-_@~`!(){}^#&", c) != nullptr && c != '\0';
}

// Builds an 8.3 short name; out_lossy reports whether the long name cannot round-trip.
void Format83Name(const std::string& name, uint8_t out_sfn[11], bool& out_lossy) {
    std::memset(out_sfn, ' ', 11);
    out_lossy = false;

    std::string clean = name;
    while (!clean.empty() && clean[0] == '.') {
        clean.erase(clean.begin());
        out_lossy = true;
    }
    const size_t dot = clean.find_last_of('.');
    const std::string base = (dot == std::string::npos) ? clean : clean.substr(0, dot);
    const std::string ext = (dot == std::string::npos) ? std::string() : clean.substr(dot + 1);

    std::string fbase;
    for (size_t i = 0; i < base.size(); ++i) {
        const char c = static_cast<char>(std::toupper(static_cast<unsigned char>(base[i])));
        if (c == ' ' || c == '.') { out_lossy = true; continue; }
        if (IsValid83Char(c)) fbase.push_back(c);
        else { fbase.push_back('_'); out_lossy = true; }
    }
    std::string fext;
    for (size_t i = 0; i < ext.size(); ++i) {
        const char c = static_cast<char>(std::toupper(static_cast<unsigned char>(ext[i])));
        if (c == ' ' || c == '.') { out_lossy = true; continue; }
        if (IsValid83Char(c)) fext.push_back(c);
        else { fext.push_back('_'); out_lossy = true; }
    }
    if (fbase.size() > 8) { fbase = fbase.substr(0, 8); out_lossy = true; }
    if (fext.size() > 3) { fext = fext.substr(0, 3); out_lossy = true; }
    if (fbase.empty()) { fbase = "FILE"; out_lossy = true; }

    std::memcpy(out_sfn, fbase.data(), fbase.size());
    std::memcpy(out_sfn + 8, fext.data(), fext.size());

    const std::string reconstructed = fbase + (fext.empty() ? std::string() : ("." + fext));
    if (ToUpperAscii(name) != reconstructed) out_lossy = true;
}

std::vector<std::string> SplitGuestPath(const std::string& p) {
    std::string s = TrimAscii(p);
    if (s.size() >= 2 && std::isalpha(static_cast<unsigned char>(s[0])) && s[1] == ':') {
        s = s.substr(2);
    }
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '/') s[i] = '\\';
    }
    std::vector<std::string> out;
    std::stringstream ss(s);
    std::string seg;
    while (std::getline(ss, seg, '\\')) {
        if (!seg.empty() && seg != ".") out.push_back(seg);
    }
    return out;
}

void StampDosDateTime(uint8_t* ent) {
    // Fixed valid DOS timestamp (2026-01-01 12:00:00) keeps writes deterministic
    WriteLe16(ent + 14, 0x6000);
    WriteLe16(ent + 16, 0x5C21);
    WriteLe16(ent + 18, 0x5C21);
    WriteLe16(ent + 22, 0x6000);
    WriteLe16(ent + 24, 0x5C21);
}

// ---- Host file helpers (UTF-8 paths on Windows) ----
#if defined(_WIN32)
std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return std::wstring();
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (n <= 0) return std::wstring(s.begin(), s.end());
    std::wstring w(static_cast<size_t>(n - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
    return w;
}
#endif

std::FILE* OpenHostFile(const std::string& path, const char* mode) {
#if defined(_WIN32)
    const std::wstring wmode(mode, mode + std::strlen(mode));
    return _wfopen(Utf8ToWide(path).c_str(), wmode.c_str());
#else
    return std::fopen(path.c_str(), mode);
#endif
}

bool RemoveHostFile(const std::string& path) {
#if defined(_WIN32)
    return _wremove(Utf8ToWide(path).c_str()) == 0;
#else
    return std::remove(path.c_str()) == 0;
#endif
}

bool SeekHostFile(std::FILE* f, uint64_t offset) {
#if defined(_WIN32)
    return _fseeki64(f, static_cast<__int64>(offset), SEEK_SET) == 0;
#else
    return fseeko(f, static_cast<off_t>(offset), SEEK_SET) == 0;
#endif
}

int64_t HostFileSize(std::FILE* f) {
#if defined(_WIN32)
    if (_fseeki64(f, 0, SEEK_END) != 0) return -1;
    return static_cast<int64_t>(_ftelli64(f));
#else
    if (fseeko(f, 0, SEEK_END) != 0) return -1;
    return static_cast<int64_t>(ftello(f));
#endif
}

bool SyncHostFile(std::FILE* f) {
    if (std::fflush(f) != 0) return false;
#if defined(_WIN32)
    return _commit(_fileno(f)) == 0;
#elif defined(__APPLE__)
    // fsync on macOS can leave the data in the drive's volatile cache; F_FULLFSYNC asks for
    // permanent storage. Only a filesystem that does not support it (some network and FUSE
    // filesystems) falls back to fsync; any other failure (an I/O error) is a failure.
    if (fcntl(fileno(f), F_FULLFSYNC) == 0) return true;
    if (errno != ENOTSUP && errno != EINVAL && errno != ENOTTY) return false;
    return fsync(fileno(f)) == 0;
#else
    return fsync(fileno(f)) == 0;
#endif
}

// Makes a journal create/delete durable (POSIX directory entry). Returns false if the
// directory could not be synced. Windows has no directory fsync; NTFS journals the entry.
bool SyncParentDirectory(const std::string& path) {
    int pending = g_dir_sync_fault.load(); // Test hook (fires once)
    while (pending >= 0 && !g_dir_sync_fault.compare_exchange_weak(pending, pending - 1)) {
    }
    if (pending == 0) return false;
#if !defined(_WIN32)
    const size_t slash = path.find_last_of('/');
    const std::string dir = (slash == std::string::npos) ? std::string(".") : path.substr(0, slash == 0 ? 1 : slash);
    const int fd = ::open(dir.c_str(), O_RDONLY);
    if (fd < 0) return false;
    const bool ok = fsync(fd) == 0;
    ::close(fd);
    return ok;
#else
    (void)path;
    return true;
#endif
}

// ---- Boot sector geometry ----
struct FatGeometry {
    FilesystemType type = FilesystemType::FAT16;
    uint32_t sectors_per_cluster = 0;
    uint32_t reserved = 0;
    uint32_t num_fats = 0;
    uint32_t total_sectors = 0;
    uint32_t fat_size = 0;
    uint32_t root_dir_sectors = 0;
    uint32_t first_data = 0;
    uint32_t clusters = 0;
    uint32_t root_cluster = 0;
    uint32_t active_fat = 0;
    bool mirroring = true;
    uint32_t fsinfo_sector = 0;
};

bool LooksLikeFatBootSector(const uint8_t* v) {
    return v[510] == 0x55 && v[511] == 0xAA && ((v[0] == 0xEB && v[2] == 0x90) || v[0] == 0xE9);
}

bool IsFatPartitionType(uint8_t t) {
    switch (t) {
        case 0x01: case 0x04: case 0x06: case 0x0B: case 0x0C: case 0x0E:  // FAT12/16/32 (CHS/LBA)
        case 0x11: case 0x14: case 0x16: case 0x1B: case 0x1C: case 0x1E:  // Hidden variants
            return true;
        default:
            return false;
    }
}

bool ParseFatGeometry(const uint8_t* vbr, uint32_t part_lba, uint32_t max_part_sectors,
                      uint64_t device_sectors, bool require_within_device, FatGeometry& g) {
    if (!LooksLikeFatBootSector(vbr)) return false;
    const uint16_t bps = ReadLe16(vbr + 11);
    const uint8_t spc = vbr[13];
    const uint16_t rsvd = ReadLe16(vbr + 14);
    const uint8_t nfats = vbr[16];
    const uint16_t root_ent = ReadLe16(vbr + 17);
    uint32_t tot = ReadLe16(vbr + 19);
    if (tot == 0) tot = ReadLe32(vbr + 32);
    const uint16_t fat16_size = ReadLe16(vbr + 22);
    const uint32_t fat_size = (fat16_size != 0) ? fat16_size : ReadLe32(vbr + 36);

    if (bps != kSector) return false;
    if (spc == 0 || (spc & (spc - 1)) != 0) return false;
    if (rsvd == 0 || nfats == 0 || nfats > 4) return false;
    if (tot == 0 || fat_size == 0) return false;
    if (max_part_sectors > 0 && tot > max_part_sectors) return false;
    if (static_cast<uint64_t>(part_lba) + tot > 0xFFFFFFFFULL) return false;
    if (require_within_device && static_cast<uint64_t>(part_lba) + tot > device_sectors) return false;

    const uint32_t root_dir_secs = (static_cast<uint32_t>(root_ent) * 32U + (kSector - 1U)) / kSector;
    const uint64_t first_data = static_cast<uint64_t>(rsvd) + static_cast<uint64_t>(nfats) * fat_size + root_dir_secs;
    if (first_data >= tot) return false;
    const uint32_t clusters = (tot - static_cast<uint32_t>(first_data)) / spc;
    if (clusters == 0) return false;

    g = FatGeometry();
    g.sectors_per_cluster = spc;
    g.reserved = rsvd;
    g.num_fats = nfats;
    g.total_sectors = tot;
    g.fat_size = fat_size;
    g.root_dir_sectors = root_dir_secs;
    g.first_data = static_cast<uint32_t>(first_data);
    g.clusters = clusters;

    // FATSz16 == 0 is the unambiguous FAT32 BPB marker; otherwise classify by cluster count.
    if (fat16_size == 0 || clusters >= 65525U) {
        g.type = FilesystemType::FAT32;
        const uint16_t ext_flags = ReadLe16(vbr + 40);
        if (ext_flags & 0x0080U) {
            g.mirroring = false;
            g.active_fat = ext_flags & 0x000FU;
            if (g.active_fat >= nfats) return false;
        }
        g.root_cluster = ReadLe32(vbr + 44) & 0x0FFFFFFFU;
        if (g.root_cluster < 2 || (g.root_cluster - 2U) >= clusters) return false;
        const uint16_t fsi = ReadLe16(vbr + 48);
        if (fsi > 0 && fsi < rsvd) g.fsinfo_sector = fsi;
    } else if (clusters < 4085U) {
        g.type = FilesystemType::FAT12;
    } else {
        g.type = FilesystemType::FAT16;
    }

    // Never address clusters beyond what one FAT copy can describe
    const uint32_t bits = (g.type == FilesystemType::FAT12) ? 12U : (g.type == FilesystemType::FAT16 ? 16U : 32U);
    const uint64_t capacity = (static_cast<uint64_t>(fat_size) * kSector * 8U) / bits;
    if (capacity < 3U) return false;
    if (static_cast<uint64_t>(g.clusters) + 2U > capacity) {
        g.clusters = static_cast<uint32_t>(capacity - 2U);
    }
    return true;
}

// ---- Per-image lock registry ----
// Serialises every open, commit and recovery of one image across threads (import worker,
// launch path, crawler): readers share, writers and recovery are exclusive.
// One identity per image for both its lock and its journal: the absolute path with
// symlinks resolved (POSIX realpath) or the full path (Windows GetFullPathNameW).
std::string CanonicalImagePath(const std::string& path) {
#if defined(_WIN32)
    std::wstring wide = Utf8ToWide(path);
    wchar_t full[4096];
    const DWORD n = GetFullPathNameW(wide.c_str(), 4096, full, nullptr);
    if (n > 0 && n < 4096) wide.assign(full, n);
    for (size_t i = 0; i < wide.size(); ++i) {
        if (wide[i] == L'/') wide[i] = L'\\';
    }
    if (wide.empty()) return std::string();
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()),
                                          nullptr, 0, nullptr, nullptr);
    if (bytes <= 0) return path;
    std::string out(static_cast<size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()), &out[0], bytes, nullptr, nullptr);
    return out;
#else
    char* resolved = realpath(path.c_str(), nullptr);
    if (!resolved) return path; // Not created yet: the raw spelling is all there is
    std::string out(resolved);
    std::free(resolved);
    return out;
#endif
}

// Lock key: the canonical path, case-folded on Windows (case-insensitive filesystem)
std::string NormalizeLockKey(const std::string& path) {
    std::string key = CanonicalImagePath(path);
#if defined(_WIN32)
    for (size_t i = 0; i < key.size(); ++i) {
        if (key[i] >= 'A' && key[i] <= 'Z') key[i] = static_cast<char>(key[i] - 'A' + 'a');
    }
#endif
    return key;
}

std::shared_ptr<std::shared_timed_mutex> AcquireImageMutex(const std::string& path) {
    static std::mutex registry_mutex;
    static std::map<std::string, std::weak_ptr<std::shared_timed_mutex>> registry;
    std::lock_guard<std::mutex> guard(registry_mutex);
    if (registry.size() > 64) {
        for (std::map<std::string, std::weak_ptr<std::shared_timed_mutex>>::iterator it = registry.begin();
             it != registry.end();) {
            if (it->second.expired()) it = registry.erase(it);
            else ++it;
        }
    }
    std::weak_ptr<std::shared_timed_mutex>& slot = registry[NormalizeLockKey(path)];
    std::shared_ptr<std::shared_timed_mutex> mtx = slot.lock();
    if (!mtx) {
        mtx = std::make_shared<std::shared_timed_mutex>();
        slot = mtx;
    }
    return mtx;
}

const std::chrono::seconds kImageLockTimeout(30);

bool HostFileExists(const std::string& path); // Below

// Cross-process half of the per-image lock. The registry above only serialises threads of
// this process; another kiosk process (a second instance, a session hand-off) must not write,
// recover or boot an image this one is writing either. Taken after the in-process lock:
// shared for readers and the guest pin, exclusive for writers and recovery.
// It locks a sidecar file, "<image>.kiosk-lock", never the image itself: DOSBox-X mounts a
// writable image through fopen_lock (lockmount), which on Windows opens it with no sharing
// and locks every byte, and on POSIX takes flock(LOCK_EX). Any kiosk handle or lock on the
// image during a guest session would make that mount fall back to read-only or fail. The
// sidecar is never deleted (deleting it would race other lockers). Not inherited by child
// processes. If the sidecar cannot be created (a read-only folder, where nothing can be
// written or journaled anyway) the lock is skipped.
class ImageOsLock {
public:
    ImageOsLock() = default;
    ~ImageOsLock() { Release(); }
    ImageOsLock(const ImageOsLock&) = delete;
    ImageOsLock& operator=(const ImageOsLock&) = delete;

    // Non-blocking unless `wait`, which retries until kImageLockTimeout
    bool Acquire(const std::string& image_path, bool exclusive, bool wait) {
        Release();
        const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now() + kImageLockTimeout;
        for (;;) {
            const int r = TryOnce(image_path, exclusive);
            if (r != 0) return r > 0;
            if (!wait || std::chrono::steady_clock::now() >= deadline) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }

    void Release() {
#if defined(_WIN32)
        if (m_h != INVALID_HANDLE_VALUE) {
            OVERLAPPED ov;
            std::memset(&ov, 0, sizeof(ov));
            UnlockFileEx(m_h, 0, 1, 0, &ov);
            CloseHandle(m_h);
            m_h = INVALID_HANDLE_VALUE;
        }
#else
        if (m_fd >= 0) {
            flock(m_fd, LOCK_UN);
            close(m_fd);
            m_fd = -1;
        }
#endif
    }

private:
    // 1 = held (or nothing to lock), 0 = another holder has it
    int TryOnce(const std::string& image_path, bool exclusive) {
        const std::string canonical = CanonicalImagePath(image_path);
        if (!HostFileExists(canonical)) return 1; // No image: nothing to protect, leave no sidecar
        const std::string lock_path = canonical + ".kiosk-lock";
#if defined(_WIN32)
        // No FILE_SHARE_DELETE: a held sidecar cannot be deleted and recreated under its holder.
        // Not following a reparse point: a planted link cannot redirect the create.
        const std::wstring wide = Utf8ToWide(lock_path);
        HANDLE h = CreateFileW(wide.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            const DWORD create_err = GetLastError();
            // An existing sidecar we may only read still locks (LockFileEx needs read access)
            h = CreateFileW(wide.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (h == INVALID_HANDLE_VALUE) {
                // Skipped only where nothing can be created (a read-only folder or medium, where
                // no journal or write can happen either); any other failure (a sharing violation,
                // a sidecar being deleted) counts as busy rather than unlocked
                const bool unwritable_folder = (create_err == ERROR_ACCESS_DENIED || create_err == ERROR_WRITE_PROTECT) &&
                                               !HostFileExists(lock_path);
                if (unwritable_folder) return 1;
                LOG_MSG("KIOSK: Cannot open image lock %s (error %lu); treating the image as busy", lock_path.c_str(),
                        static_cast<unsigned long>(create_err));
                return 0;
            }
        }
        OVERLAPPED ov;
        std::memset(&ov, 0, sizeof(ov));
        const DWORD flags = LOCKFILE_FAIL_IMMEDIATELY | (exclusive ? LOCKFILE_EXCLUSIVE_LOCK : 0);
        if (!LockFileEx(h, flags, 0, 1, 0, &ov)) {
            CloseHandle(h);
            return 0;
        }
        m_h = h;
        return 1;
#else
        // O_NOFOLLOW: a planted symlink cannot redirect the create
        int fd = open(lock_path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0644);
        if (fd < 0) {
            const int create_err = errno;
            // An existing sidecar we may only read still locks (flock works on read-only fds)
            fd = open(lock_path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
            if (fd < 0) {
                // Skipped only where nothing can be created (a read-only folder or medium, where
                // no journal or write can happen either); anything else counts as busy
                const bool unwritable_folder = create_err == EROFS ||
                                               (create_err == EACCES && !HostFileExists(lock_path));
                if (unwritable_folder) return 1;
                LOG_MSG("KIOSK: Cannot open image lock %s (errno %d); treating the image as busy", lock_path.c_str(),
                        create_err);
                return 0;
            }
        }
        if (flock(fd, (exclusive ? LOCK_EX : LOCK_SH) | LOCK_NB) != 0) {
            close(fd);
            return 0;
        }
        m_fd = fd;
        return 1;
#endif
    }

#if defined(_WIN32)
    HANDLE m_h = INVALID_HANDLE_VALUE;
#else
    int m_fd = -1;
#endif
};

// Creates a brand-new file, refusing to follow a planted symlink or reuse an existing inode.
std::FILE* CreateHostFileExclusive(const std::string& path, int posix_mode) {
    RemoveHostFile(path);
#if defined(_WIN32)
    (void)posix_mode;
    // CREATE_NEW via Win32 (works on every CRT, unlike the C11 "x" fopen mode)
    HANDLE h = CreateFileW(Utf8ToWide(path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return nullptr;
    const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(h), _O_WRONLY | _O_BINARY);
    if (fd < 0) {
        CloseHandle(h);
        return nullptr;
    }
    std::FILE* f = _fdopen(fd, "wb");
    if (!f) _close(fd);
    return f;
#else
    int flags = O_WRONLY | O_CREAT | O_EXCL;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
#ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#endif
    const int fd = ::open(path.c_str(), flags, posix_mode);
    if (fd < 0) return nullptr;
    std::FILE* f = fdopen(fd, "wb");
    if (!f) ::close(fd);
    return f;
#endif
}

// MISSING only when the OS positively reports absence; permission or I/O errors are UNKNOWN
// and must never be mistaken for "no journal" / "image deleted".
enum class HostPathState { MISSING, PRESENT, UNKNOWN };

HostPathState GetHostPathState(const std::string& path) {
#if defined(_WIN32)
    if (GetFileAttributesW(Utf8ToWide(path).c_str()) != INVALID_FILE_ATTRIBUTES) return HostPathState::PRESENT;
    const DWORD err = GetLastError();
    return (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) ? HostPathState::MISSING
                                                                       : HostPathState::UNKNOWN;
#else
    struct stat st;
    if (::stat(path.c_str(), &st) == 0) return HostPathState::PRESENT;
    return (errno == ENOENT || errno == ENOTDIR) ? HostPathState::MISSING : HostPathState::UNKNOWN;
#endif
}

// Conservative: anything not confirmed missing counts as present
bool HostFileExists(const std::string& path) {
    return GetHostPathState(path) != HostPathState::MISSING;
}

// Moves an unusable journal aside so it is never applied and never blocks the image again.
void QuarantineJournalFile(const std::string& jpath, const char* reason) {
    const std::string bad = jpath + ".bad";
    RemoveHostFile(bad);
#if defined(_WIN32)
    const bool moved = MoveFileExW(Utf8ToWide(jpath).c_str(), Utf8ToWide(bad).c_str(),
                                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    const bool moved = std::rename(jpath.c_str(), bad.c_str()) == 0;
#endif
    if (!moved) RemoveHostFile(jpath);
    // A failed sync is tolerated here (unlike RetireJournalFile): a quarantined journal that
    // came back after a power cut would be found not to match again and set aside again
    SyncParentDirectory(jpath);
    LOG_MSG("KIOSK: FAT journal %s not applied (%s); moved to .bad", jpath.c_str(), reason);
}

// Journals removed while their folder's sync failed: the removal may not survive a power loss.
// Recovery retries the sync before it treats such a missing journal as settled.
std::mutex g_unsynced_retire_mutex;
std::set<std::string> g_unsynced_retires;

bool SyncRetiredJournalDirectory(const std::string& jpath) {
    if (!SyncParentDirectory(jpath)) {
        std::lock_guard<std::mutex> guard(g_unsynced_retire_mutex);
        g_unsynced_retires.insert(jpath);
        LOG_MSG("KIOSK: Removal of FAT journal %s is not durable yet (folder sync failed); retried at the next open",
                jpath.c_str());
        return false;
    }
    std::lock_guard<std::mutex> guard(g_unsynced_retire_mutex);
    g_unsynced_retires.erase(jpath);
    return true;
}

// Removes a journal whose outcome is settled. True only once it is gone and its removal is
// durable: a journal that stays (or comes back after a power loss) makes every later commit
// refuse to start (it never overwrites one).
bool RetireJournalFile(const std::string& jpath) {
    if (!RemoveHostFile(jpath) && HostFileExists(jpath)) {
        QuarantineJournalFile(jpath, "settled, but could not be removed");
    }
    if (HostFileExists(jpath)) {
        SyncParentDirectory(jpath);
        LOG_MSG("KIOSK: FAT journal %s is settled but could not be removed; retried at the next open", jpath.c_str());
        return false;
    }
    return SyncRetiredJournalDirectory(jpath);
}

// Journal v5 layout:
//   "KSKJRNL5" | u64 image_bytes | u64 anchor_lba | u32 crc32(anchor sector) | u32 count
//   | u16 tag_len | tag (UTF-8 owner tag, may be empty)
//   | count x { u64 lba | 512 original | 512 new } | u32 crc32(everything before) | "KSKJEND5"
// v4 ("KSKJRNL4" ... "KSKJEND4") is the same without tag_len/tag and is still recovered.
// Identity: exact image size + CRC of an anchor sector the commit never writes (normally the
// MBR/boot sector at LBA 0). Per sector, recovery requires every byte to equal either the
// original or the new byte at that position: true for untouched, fully written and torn
// sectors alike, but not for a replacement image that happens to share size and anchor.
// Caller holds the image's exclusive lock.
enum class JournalReadStatus { MISSING, IO_ERROR, TOO_LARGE, LOADED };

JournalReadStatus ReadJournalFile(const std::string& jpath, std::vector<uint8_t>& out) {
    out.clear();
    std::FILE* jf = OpenHostFile(jpath, "rb");
    if (!jf) {
        return GetHostPathState(jpath) == HostPathState::MISSING ? JournalReadStatus::MISSING
                                                                 : JournalReadStatus::IO_ERROR;
    }
    const int64_t jsize = HostFileSize(jf);
    bool ok = jsize >= 0 && SeekHostFile(jf, 0);
    if (ok && static_cast<uint64_t>(jsize) > kMaxJournalBytes) {
        std::fclose(jf);
        return JournalReadStatus::TOO_LARGE; // Commits never write journals this large
    }
    if (ok) {
        out.resize(static_cast<size_t>(jsize));
        ok = out.empty() || std::fread(out.data(), 1, out.size(), jf) == out.size();
    }
    std::fclose(jf);
    return ok ? JournalReadStatus::LOADED : JournalReadStatus::IO_ERROR;
}

bool RecoverOneJournal(const std::string& image_path, const std::string& jpath, bool* out_rolled_back) {
    std::vector<uint8_t> journal;
    const JournalReadStatus rs = ReadJournalFile(jpath, journal);
    if (rs == JournalReadStatus::MISSING) {
        bool unsynced = false;
        {
            std::lock_guard<std::mutex> guard(g_unsynced_retire_mutex);
            unsynced = g_unsynced_retires.count(jpath) != 0;
        }
        // A removal this process saw fail to sync is settled only once the folder syncs. Any
        // other missing journal gets a best-effort sync too, so a removal whose sync failed in
        // an earlier run is made durable before the image is used; its failure is not fatal
        // there (folders on read-only media may refuse a directory fsync).
        if (unsynced) return SyncRetiredJournalDirectory(jpath);
        SyncParentDirectory(jpath);
        return true;
    }
    if (rs == JournalReadStatus::TOO_LARGE) {
        QuarantineJournalFile(jpath, "larger than any journal a commit writes");
        return true;
    }
    if (rs == JournalReadStatus::IO_ERROR) {
        LOG_MSG("KIOSK: Cannot read FAT journal %s; keeping it for the next attempt", jpath.c_str());
        return false;
    }

    const bool is_v5 = journal.size() >= 8 && std::memcmp(journal.data(), kJournalMagic, 8) == 0;
    const bool is_v4 = journal.size() >= 8 && std::memcmp(journal.data(), kJournalMagicV4, 8) == 0;
    if (journal.size() >= 8 && std::memcmp(journal.data(), kJournalMagicPrefix, 7) == 0 && !is_v5 && !is_v4) {
        QuarantineJournalFile(jpath, "journal format from an older kiosk build");
        return true;
    }
    size_t header_size = kJournalHeaderSize;
    std::string owner_tag;
    bool valid = (is_v5 || is_v4) && journal.size() >= kJournalHeaderSize + kJournalTrailerSize;
    if (valid && is_v5) {
        valid = journal.size() >= kJournalHeaderSize + 2U + kJournalTrailerSize;
        if (valid) {
            const size_t tag_len = ReadLe16(journal.data() + kJournalHeaderSize);
            header_size = kJournalHeaderSize + 2U + tag_len;
            valid = tag_len <= kMaxJournalTagBytes && journal.size() >= header_size + kJournalTrailerSize;
            if (valid) owner_tag.assign(reinterpret_cast<const char*>(journal.data() + kJournalHeaderSize + 2U), tag_len);
        }
    }
    uint32_t count = 0;
    if (valid) {
        count = ReadLe32(journal.data() + 28);
        const size_t body_bytes = journal.size() - header_size - kJournalTrailerSize;
        // Overflow-safe: compare count against what the file can actually hold
        valid = body_bytes % kJournalEntrySize == 0 && count == body_bytes / kJournalEntrySize;
    }
    if (valid) {
        const size_t body = journal.size() - kJournalTrailerSize;
        valid = Crc32(journal.data(), body) == ReadLe32(journal.data() + body) &&
                std::memcmp(journal.data() + body + 4, is_v5 ? kJournalEndMagic : kJournalEndMagicV4, 8) == 0;
    }
    if (!valid) {
        // Positively identified as incomplete (crash while writing it) or invalidated at the
        // commit point: in both cases the image needs no rollback.
        LOG_MSG("KIOSK: Discarding incomplete or committed FAT journal %s", jpath.c_str());
        if (!RemoveHostFile(jpath)) QuarantineJournalFile(jpath, "incomplete and not removable");
        SyncParentDirectory(jpath);
        return true;
    }

    std::FILE* img = OpenHostFile(image_path, "rb+");
    if (!img) {
        if (GetHostPathState(image_path) == HostPathState::MISSING) {
            QuarantineJournalFile(jpath, "image no longer exists");
            return true;
        }
        LOG_MSG("KIOSK: Cannot open %s to roll back interrupted FAT write", image_path.c_str());
        return false;
    }
    const int64_t img_size = HostFileSize(img);
    if (img_size < 0) {
        std::fclose(img);
        return false; // I/O error: keep the journal
    }
    if (static_cast<uint64_t>(img_size) != ReadLe64(journal.data() + 8)) {
        std::fclose(img);
        QuarantineJournalFile(jpath, "image size changed since the journal was written");
        return true;
    }
    const uint64_t img_sectors = static_cast<uint64_t>(img_size) / kSector;
    const uint64_t anchor_lba = ReadLe64(journal.data() + 16);
    uint8_t current[kSector];
    if (anchor_lba >= img_sectors) {
        std::fclose(img);
        QuarantineJournalFile(jpath, "journal does not match this image");
        return true;
    }
    if (!SeekHostFile(img, anchor_lba * kSector) || std::fread(current, 1, kSector, img) != kSector) {
        std::fclose(img);
        return false; // I/O error: keep the journal
    }
    if (Crc32(current, kSector) != ReadLe32(journal.data() + 24)) {
        std::fclose(img);
        QuarantineJournalFile(jpath, "journal belongs to a different image");
        return true;
    }
    // Same image. Check every journaled sector before deciding: each must be a byte-wise mix of
    // the journaled original and new contents (true for untouched, fully written and torn
    // sectors alike); anything else means the image changed outside the kiosk.
    std::vector<uint32_t> to_restore;
    bool all_new = true;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t* ent = journal.data() + header_size + static_cast<size_t>(i) * kJournalEntrySize;
        const uint64_t lba = ReadLe64(ent);
        if (lba >= img_sectors) {
            std::fclose(img);
            QuarantineJournalFile(jpath, "journal does not match this image");
            return true;
        }
        if (!SeekHostFile(img, lba * kSector) || std::fread(current, 1, kSector, img) != kSector) {
            std::fclose(img);
            return false; // I/O error: keep the journal
        }
        const uint8_t* orig = ent + 8;
        const uint8_t* fresh = ent + 8 + kSector;
        if (std::memcmp(current, fresh, kSector) != 0) all_new = false;
        if (std::memcmp(current, orig, kSector) == 0) continue;
        for (uint32_t b = 0; b < kSector; ++b) {
            if (current[b] != orig[b] && current[b] != fresh[b]) {
                std::fclose(img);
                QuarantineJournalFile(jpath, "image contents differ from what this journal wrote");
                return true;
            }
        }
        to_restore.push_back(i);
    }

    if (!owner_tag.empty()) {
        // A two-phase commit whose owner (e.g. a catalog row) decides its fate
        const KioskJournalOwnerState owner = ResolveJournalOwner(owner_tag);
        if (owner == KioskJournalOwnerState::UNKNOWN) {
            std::fclose(img);
            LOG_MSG("KIOSK: FAT journal %s (%s) kept: cannot tell yet whether its owner committed",
                    jpath.c_str(), owner_tag.c_str());
            return false;
        }
        if (owner == KioskJournalOwnerState::COMMITTED) {
            std::fclose(img);
            // The prepare fsync'd every new sector before the owner committed, so the image must
            // hold exactly the journaled new contents
            if (!all_new) {
                // Changed outside the kiosk since: set the journal aside for inspection, as for a
                // rollback whose sectors do not match (the image is then used as it is)
                QuarantineJournalFile(jpath, "owner committed, but the image does not hold the committed contents");
                return true;
            }
            // Roll forward: only the journal goes
            if (!RetireJournalFile(jpath)) return false; // Retried at the next open
            LOG_MSG("KIOSK: Completed interrupted FAT commit on %s (%s committed)", image_path.c_str(),
                    owner_tag.c_str());
            return true;
        }
    }

    bool ok = true;
    for (size_t k = 0; k < to_restore.size() && ok; ++k) {
        const uint8_t* ent = journal.data() + header_size + static_cast<size_t>(to_restore[k]) * kJournalEntrySize;
        ok = SeekHostFile(img, ReadLe64(ent) * kSector) && std::fwrite(ent + 8, 1, kSector, img) == kSector;
    }
    ok = ok && SyncHostFile(img);
    std::fclose(img);
    if (!ok) {
        LOG_MSG("KIOSK: Rolling back interrupted FAT write on %s failed", image_path.c_str());
        return false; // Journal kept: the next attempt resumes safely
    }
    // A journal that stays would block every later commit: not done until it is gone (a retry
    // finds the originals in place and only retires it)
    if (!RetireJournalFile(jpath)) return false;
    LOG_MSG("KIOSK: Rolled back interrupted FAT write on %s (%u of %u sectors)", image_path.c_str(),
            static_cast<unsigned>(to_restore.size()), count);
    if (out_rolled_back) *out_rolled_back = true;
    return true;
}

// Journals live next to the canonical image path; a journal left next to another spelling
// of the same image by an earlier build is recovered too.
std::vector<std::string> CandidateJournalPaths(const std::string& image_path) {
    std::vector<std::string> paths;
    paths.push_back(CanonicalImagePath(image_path) + ".kiosk-journal");
    const std::string raw = image_path + ".kiosk-journal";
    if (raw != paths[0]) paths.push_back(raw);
    return paths;
}

bool RecoverJournalLocked(const std::string& image_path, bool* out_rolled_back) {
    if (out_rolled_back) *out_rolled_back = false;
    const std::string canonical = CanonicalImagePath(image_path);
    const std::vector<std::string> journals = CandidateJournalPaths(image_path);
    bool ok = true;
    for (size_t i = 0; i < journals.size(); ++i) {
        bool rolled = false;
        if (!RecoverOneJournal(canonical, journals[i], &rolled)) ok = false;
        if (rolled && out_rolled_back) *out_rolled_back = true;
    }
    return ok;
}

} // anonymous namespace

bool KioskSyncHostDirectoryOf(const std::string& path) {
    return SyncParentDirectory(path);
}

void KioskSetDirectorySyncFaultInjection(bool fail_next_sync, int syncs_to_let_through) {
    g_dir_sync_fault.store(fail_next_sync ? (syncs_to_let_through > 0 ? syncs_to_let_through : 0) : -1);
}

bool KioskWriteHostFileAtomically(const std::string& path, const std::string& contents) {
    const std::string tmp = path + ".kiosk-tmp";
    std::FILE* f = CreateHostFileExclusive(tmp, 0644);
    if (!f) return false;
    const bool written = (contents.empty() || std::fwrite(contents.data(), 1, contents.size(), f) == contents.size()) &&
                         SyncHostFile(f);
    std::fclose(f);
    if (!written) {
        RemoveHostFile(tmp);
        return false;
    }
#if defined(_WIN32)
    const bool renamed = MoveFileExW(Utf8ToWide(tmp).c_str(), Utf8ToWide(path).c_str(),
                                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    const bool renamed = std::rename(tmp.c_str(), path.c_str()) == 0;
#endif
    if (!renamed) {
        RemoveHostFile(tmp);
        return false;
    }
    // The new contents are in place, but a power cut could still bring the old entry back:
    // report failure so the caller retries (the retry finds the hook and succeeds).
    return SyncParentDirectory(path);
}

bool KioskReplaceHostFileDurably(const std::string& from, const std::string& to) {
    std::FILE* f = OpenHostFile(from, "rb+");
    if (!f) return false;
    const bool synced = SyncHostFile(f);
    const bool closed = (std::fclose(f) == 0);
    if (!synced || !closed) return false;
#if defined(_WIN32)
    const bool renamed = MoveFileExW(Utf8ToWide(from).c_str(), Utf8ToWide(to).c_str(),
                                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    const bool renamed = std::rename(from.c_str(), to.c_str()) == 0;
#endif
    return renamed && SyncParentDirectory(to);
}

// ============================================================================
// KioskFileSectorDevice
// ============================================================================

KioskFileSectorDevice::~KioskFileSectorDevice() {
    Close();
}

std::string KioskFileSectorDevice::JournalPathFor(const std::string& image_path) {
    return CanonicalImagePath(image_path) + ".kiosk-journal";
}

bool KioskFileSectorDevice::HasPendingJournal(const std::string& image_path) {
    const std::vector<std::string> journals = CandidateJournalPaths(image_path);
    for (size_t i = 0; i < journals.size(); ++i) {
        if (HostFileExists(journals[i])) return true;
    }
    return false;
}

void KioskFileSectorDevice::SetCommitInvalidateFault(bool fail_next_invalidation) {
    g_commit_fault_invalidate.store(fail_next_invalidation);
}

void KioskFileSectorDevice::SetRollbackFaultInjection(int writes_before_power_cut) {
    g_rollback_fault_after.store(writes_before_power_cut);
}

void KioskFileSectorDevice::SetCommitFaultInjection(int sectors_applied_before_abort, bool simulate_power_cut) {
    g_commit_fault_power_cut.store(simulate_power_cut);
    g_commit_fault_after.store(sectors_applied_before_abort);
}

bool KioskFileSectorDevice::RecoverPendingJournal(const std::string& image_path, bool* out_rolled_back,
                                                  bool wait_for_lock) {
    if (out_rolled_back) *out_rolled_back = false;
    std::shared_ptr<std::shared_timed_mutex> mtx = AcquireImageMutex(image_path);
    const bool locked = wait_for_lock ? mtx->try_lock_for(kImageLockTimeout) : mtx->try_lock();
    if (!locked) {
        LOG_MSG("KIOSK: Disk image %s is busy (another kiosk operation holds it)", image_path.c_str());
        return false;
    }
    ImageOsLock os_lock;
    if (!os_lock.Acquire(image_path, /*exclusive=*/true, wait_for_lock)) {
        mtx->unlock();
        LOG_MSG("KIOSK: Disk image %s is busy (another kiosk process holds it)", image_path.c_str());
        return false;
    }
    const bool ok = RecoverJournalLocked(image_path, out_rolled_back);
    os_lock.Release();
    mtx->unlock();
    return ok;
}

void KioskFileSectorDevice::QuarantinePendingJournal(const std::string& image_path) {
    std::shared_ptr<std::shared_timed_mutex> mtx = AcquireImageMutex(image_path);
    if (!mtx->try_lock_for(kImageLockTimeout)) {
        LOG_MSG("KIOSK: Could not lock %s to quarantine a stale FAT journal (busy)", image_path.c_str());
        return;
    }
    ImageOsLock os_lock;
    if (!os_lock.Acquire(image_path, /*exclusive=*/true, /*wait=*/true)) {
        mtx->unlock();
        LOG_MSG("KIOSK: Could not lock %s to quarantine a stale FAT journal (another kiosk process holds it)",
                image_path.c_str());
        return;
    }
    const std::vector<std::string> journals = CandidateJournalPaths(image_path);
    for (size_t i = 0; i < journals.size(); ++i) {
        if (HostFileExists(journals[i])) QuarantineJournalFile(journals[i], "image was recreated");
    }
    os_lock.Release();
    mtx->unlock();
}

namespace {
std::mutex g_guest_pin_mutex;
std::shared_ptr<std::shared_timed_mutex> g_guest_pin;
std::unique_ptr<ImageOsLock> g_guest_pin_os; // Its cross-process half
} // anonymous namespace

bool KioskFileSectorDevice::PinForGuestSession(const std::string& image_path) {
    ReleaseGuestSessionPin();
    std::shared_ptr<std::shared_timed_mutex> mtx = AcquireImageMutex(image_path);
    if (!mtx->try_lock_shared()) return false;
    std::unique_ptr<ImageOsLock> os_lock(new ImageOsLock());
    if (!os_lock->Acquire(image_path, /*exclusive=*/false, /*wait=*/false)) {
        mtx->unlock_shared();
        LOG_MSG("KIOSK: Refusing guest session on %s: another kiosk process is writing it", image_path.c_str());
        return false;
    }
    // Checked under the shared lock: no writer can create a journal while we hold it, so a
    // guest never mounts an image that still has an interrupted write pending.
    if (HasPendingJournal(image_path)) {
        os_lock.reset();
        mtx->unlock_shared();
        LOG_MSG("KIOSK: Refusing guest session on %s: interrupted write pending rollback", image_path.c_str());
        return false;
    }
    std::lock_guard<std::mutex> guard(g_guest_pin_mutex);
    g_guest_pin = mtx;
    g_guest_pin_os = std::move(os_lock);
    return true;
}

bool KioskFileSectorDevice::IsSameImage(const std::string& a, const std::string& b) {
    if (a.empty() || b.empty()) return false;
    return NormalizeLockKey(a) == NormalizeLockKey(b);
}

bool KioskFileSectorDevice::IsPinnedForGuestSession(const std::string& image_path) {
    std::shared_ptr<std::shared_timed_mutex> mtx = AcquireImageMutex(image_path); // Canonical per image
    std::lock_guard<std::mutex> guard(g_guest_pin_mutex);
    return g_guest_pin && g_guest_pin == mtx;
}

void KioskFileSectorDevice::ReleaseGuestSessionPin() {
    std::lock_guard<std::mutex> guard(g_guest_pin_mutex);
    g_guest_pin_os.reset(); // Cross-process half first: taken last, released first
    if (g_guest_pin) {
        g_guest_pin->unlock_shared();
        g_guest_pin.reset();
    }
}

bool KioskFileSectorDevice::Open(const std::string& path, bool writable, std::string* out_error) {
    Close();
    if (path.empty()) {
        if (out_error) *out_error = "Empty disk image path";
        return false;
    }
    m_image_mutex = AcquireImageMutex(path);
    const bool locked = writable ? m_image_mutex->try_lock_for(kImageLockTimeout)
                                 : m_image_mutex->try_lock_shared(); // Readers (often the UI thread) never wait
    if (!locked) {
        m_image_mutex.reset();
        if (out_error) *out_error = "Disk image is busy (another kiosk operation holds it): " + path;
        return false;
    }
    m_lock_exclusive = writable;
    {
        // Cross-process half, held until Close(): writers wait like the in-process lock does
        std::shared_ptr<ImageOsLock> os_lock = std::make_shared<ImageOsLock>();
        if (!os_lock->Acquire(path, writable, /*wait=*/writable)) {
            if (out_error) *out_error = "Disk image is busy (another kiosk process holds it): " + path;
            Close();
            return false;
        }
        m_os_lock = os_lock;
    }
    const std::string canonical = CanonicalImagePath(path);

    if (writable) {
        if (!RecoverJournalLocked(path, nullptr)) {
            if (out_error) *out_error = "Disk image has an interrupted write that could not be rolled back: " + path;
            Close();
            return false;
        }
    } else if (HasPendingJournal(path)) {
        // Read-only opens never write; the launch path or a writable open rolls back first.
        if (out_error) *out_error = "Disk image has an interrupted write pending rollback: " + path;
        Close();
        return false;
    }

    m_file = OpenHostFile(canonical, writable ? "rb+" : "rb");
    if (!m_file) {
        if (out_error) *out_error = std::string("Failed to open disk image ") + (writable ? "for writing: " : ": ") + path;
        Close();
        return false;
    }
    const int64_t size = HostFileSize(m_file);
    if (size < static_cast<int64_t>(kSector)) {
        if (out_error) *out_error = "Disk image is too small: " + path;
        Close();
        return false;
    }
    m_path = canonical;
    m_file_bytes = static_cast<uint64_t>(size);
    m_sector_count = static_cast<uint64_t>(size) / kSector;
    m_writable = writable;
    m_failed = false;
    return true;
}

void KioskFileSectorDevice::Close() {
    if (m_file) {
        std::fclose(m_file);
        m_file = nullptr;
    }
    m_os_lock.reset(); // Cross-process half first: taken last, released first
    if (m_image_mutex) {
        if (m_lock_exclusive) m_image_mutex->unlock();
        else m_image_mutex->unlock_shared();
        m_image_mutex.reset();
    }
    m_sector_count = 0;
    m_writable = false;
    // A prepared commit not finalized or aborted keeps its valid journal: the next open
    // resolves it (rolls back, or forward when its owner committed)
    m_prepared = false;
    m_prepared_tag.clear();
    m_prepared_journal.clear();
}

void KioskFileSectorDevice::AbandonAfterFailedCommit() {
    Close();
}

bool KioskFileSectorDevice::ReadSectors(uint64_t lba, uint32_t count, uint8_t* out) {
    if (!m_file || count == 0 || lba + count > m_sector_count) return false;
    if (!SeekHostFile(m_file, lba * kSector)) return false;
    const size_t bytes = static_cast<size_t>(count) * kSector;
    return std::fread(out, 1, bytes, m_file) == bytes;
}

bool KioskFileSectorDevice::WriteSectorsDirect(uint64_t lba, uint32_t count, const uint8_t* in) {
    if (!m_file || !m_writable || m_failed || count == 0 || lba + count > m_sector_count) return false;
    if (!SeekHostFile(m_file, lba * kSector)) return false;
    const size_t bytes = static_cast<size_t>(count) * kSector;
    return std::fwrite(in, 1, bytes, m_file) == bytes;
}

bool KioskFileSectorDevice::CommitSectorsAtomically(const SectorMap& sectors) {
    return PrepareSectorsAtomically(sectors, std::string()) && FinalizePrepared();
}

bool KioskFileSectorDevice::PrepareSectorsAtomically(const SectorMap& sectors, const std::string& owner_tag) {
    if (!m_file || !m_writable || m_failed || m_prepared) return false;
    if (owner_tag.size() > kMaxJournalTagBytes) return false;
    const std::string jpath = JournalPathFor(m_path);
    if (HostFileExists(jpath)) return false; // Never overwrite an undo log that may still be needed
    // Directly written (previously free) clusters must be durable before metadata points at them
    if (!SyncHostFile(m_file)) return false;
    if (sectors.empty()) {
        m_prepared = true;
        m_prepared_tag = owner_tag;
        m_prepared_journal.clear();
        return true;
    }

    // Cap first, by entry count, so an oversized transaction never reads, allocates or overflows.
    const size_t header_size = kJournalHeaderSize + 2U + owner_tag.size();
    const size_t max_entries = static_cast<size_t>(
        (kMaxJournalBytes - header_size - kJournalTrailerSize) / kJournalEntrySize);
    if (sectors.size() > max_entries) {
        LOG_MSG("KIOSK: FAT transaction too large to journal (%u sectors)", static_cast<unsigned>(sectors.size()));
        return false;
    }

    // Anchor: the lowest sector this commit does not rewrite (binds the journal to the image)
    uint64_t anchor_lba = 0;
    while (sectors.count(anchor_lba) != 0) ++anchor_lba;
    uint8_t anchor[kSector];
    if (anchor_lba >= m_sector_count || !ReadSectors(anchor_lba, 1, anchor)) return false;

    // 1. Undo journal: original and new contents of every sector about to change.
    std::vector<uint8_t> journal;
    journal.reserve(header_size + sectors.size() * kJournalEntrySize + kJournalTrailerSize);
    journal.insert(journal.end(), kJournalMagic, kJournalMagic + 8);
    AppendLe64(journal, m_file_bytes); // Exact size, so odd-tail images still recover
    AppendLe64(journal, anchor_lba);
    AppendLe32(journal, Crc32(anchor, kSector));
    AppendLe32(journal, static_cast<uint32_t>(sectors.size()));
    journal.push_back(static_cast<uint8_t>(owner_tag.size() & 0xFFU));
    journal.push_back(static_cast<uint8_t>((owner_tag.size() >> 8) & 0xFFU));
    journal.insert(journal.end(), owner_tag.begin(), owner_tag.end());
    uint8_t original[kSector];
    for (SectorMap::const_iterator it = sectors.begin(); it != sectors.end(); ++it) {
        if (it->second.size() != kSector || !ReadSectors(it->first, 1, original)) return false;
        AppendLe64(journal, it->first);
        journal.insert(journal.end(), original, original + kSector);
        journal.insert(journal.end(), it->second.begin(), it->second.end());
    }
    AppendLe32(journal, Crc32(journal.data(), journal.size()));
    journal.insert(journal.end(), kJournalEndMagic, kJournalEndMagic + 8);
    if (journal.size() > kMaxJournalBytes) return false; // Recovery would quarantine it

    std::FILE* jf = CreateHostFileExclusive(jpath, 0600);
    if (!jf) return false;
    const bool journal_ok = std::fwrite(journal.data(), 1, journal.size(), jf) == journal.size() && SyncHostFile(jf);
    std::fclose(jf);
    // The journal's directory entry must be durable too, or a power cut could lose the only
    // way back. Nothing live has been written yet, so failing here is always safe.
    if (!journal_ok || !SyncParentDirectory(jpath)) {
        LOG_MSG("KIOSK: FAT journal %s could not be made durable; commit aborted before any write", jpath.c_str());
        RemoveHostFile(jpath);
        return false;
    }

    // 2. Apply. A crash from here on leaves a complete journal that rolls the image back
    // (or, for a tagged commit whose owner committed, is discarded by recovery).
    int applied = 0;
    bool ok = true;
    for (SectorMap::const_iterator it = sectors.begin(); it != sectors.end() && ok; ++it) {
        const int fault_after = g_commit_fault_after.load();
        if (fault_after >= 0 && applied >= fault_after) {
            g_commit_fault_after.store(-1);
            if (g_commit_fault_power_cut.load()) {
                std::fflush(m_file);
                m_failed = true;
                return false; // Simulated power cut: the process "dies" with the journal in place
            }
            ok = false; // Simulated I/O error: handled like a real one below
            break;
        }
        ok = WriteSectorsDirect(it->first, 1, it->second.data());
        ++applied;
    }
    ok = ok && SyncHostFile(m_file);
    if (!ok) {
        std::fflush(m_file);
        m_failed = true;
        RestoreJournalAndRollBack(journal);
        return false;
    }
    m_prepared = true;
    m_prepared_tag = owner_tag;
    m_prepared_journal.swap(journal);
    return true;
}

bool KioskFileSectorDevice::FinalizePrepared() {
    if (!m_prepared) return false;
    m_prepared = false;
    std::vector<uint8_t> journal;
    journal.swap(m_prepared_journal);
    const std::string tag = m_prepared_tag;
    m_prepared_tag.clear();
    if (journal.empty()) return true; // Nothing was journaled or applied
    const std::string jpath = JournalPathFor(m_path);

    // 3. Commit point: durably invalidate the journal header. Only then is the write
    // acknowledged; removing the (now inert) file afterwards is mere cleanup.
    bool committed = false;
    if (std::FILE* inval = OpenHostFile(jpath, "rb+")) {
        const uint8_t zeros[8] = {0, 0, 0, 0, 0, 0, 0, 0};
        const bool header_written = SeekHostFile(inval, 0) &&
                                    std::fwrite(zeros, 1, sizeof(zeros), inval) == sizeof(zeros);
        // Test hook: the zeroed header reached the file but its fsync "failed"
        const bool synced = header_written && !g_commit_fault_invalidate.exchange(false) && SyncHostFile(inval);
        std::fclose(inval);
        committed = header_written && synced;
    }
    if (!committed) {
        std::fflush(m_file);
        m_failed = true;
        if (!tag.empty()) {
            // The owner may already have committed, so never roll back here: make the journal a
            // valid record again and let recovery ask the resolver. If even that fails, the
            // zeroed header (if it landed) reads as committed, which the owner wanted.
            if (std::FILE* jf2 = OpenHostFile(jpath, "rb+")) {
                const bool restored = SeekHostFile(jf2, 0) &&
                                      std::fwrite(journal.data(), 1, journal.size(), jf2) == journal.size() &&
                                      SyncHostFile(jf2);
                std::fclose(jf2);
                if (!restored) LOG_MSG("KIOSK: FAT journal %s could not be restored after a failed commit point", jpath.c_str());
            }
            LOG_MSG("KIOSK: FAT commit point on %s failed; %s will be resolved at the next open",
                    m_path.c_str(), tag.c_str());
            return false;
        }
        // Not acknowledged: undo it now (or at the next open)
        RestoreJournalAndRollBack(journal);
        return false;
    }
    if (!RemoveHostFile(jpath)) {
        LOG_MSG("KIOSK: Committed, but could not remove invalidated FAT journal %s (harmless)", jpath.c_str());
    }
    SyncParentDirectory(jpath);
    return true;
}

bool KioskFileSectorDevice::AbortPrepared() {
    if (!m_prepared) return true;
    m_prepared = false;
    m_prepared_tag.clear();
    std::vector<uint8_t> journal;
    journal.swap(m_prepared_journal);
    m_failed = true; // The volume's view no longer matches the image either way
    if (journal.empty()) return true;
    return RestoreJournalAndRollBack(journal);
}

bool KioskFileSectorDevice::RestoreJournalAndRollBack(const std::vector<uint8_t>& journal) {
    // First make the on-disk journal a valid undo record again (the zeroed header may or may
    // not have reached the disk): rewrite it whole + fsync. Only then undo the applied
    // sectors. A power cut at any point is then still recoverable.
    const std::string jpath = JournalPathFor(m_path);
    bool journal_restored = false;
    if (std::FILE* jf2 = OpenHostFile(jpath, "rb+")) {
        journal_restored = SeekHostFile(jf2, 0) &&
                           std::fwrite(journal.data(), 1, journal.size(), jf2) == journal.size() &&
                           SyncHostFile(jf2);
        std::fclose(jf2);
    }
    if (!journal_restored) {
        // Do not touch the image without a trustworthy undo record; leave it for recovery.
        LOG_MSG("KIOSK: FAT commit on %s failed and its journal could not be restored; image left for recovery",
                m_path.c_str());
        return false;
    }
    const size_t tag_len = ReadLe16(journal.data() + kJournalHeaderSize);
    const size_t header_size = kJournalHeaderSize + 2U + tag_len;
    const uint32_t count = ReadLe32(journal.data() + 28);
    bool rolled_back = true;
    int rollback_writes = 0;
    for (size_t i = 0; i < count && rolled_back; ++i) {
        const int cut = g_rollback_fault_after.load();
        if (cut >= 0 && rollback_writes >= cut) {
            g_rollback_fault_after.store(-1);
            return false; // Simulated power cut mid-rollback: the restored journal remains
        }
        const uint8_t* ent = journal.data() + header_size + i * kJournalEntrySize;
        // Bypass the m_failed guard: this is the rollback itself
        rolled_back = SeekHostFile(m_file, ReadLe64(ent) * kSector) && std::fwrite(ent + 8, 1, kSector, m_file) == kSector;
        ++rollback_writes;
    }
    rolled_back = rolled_back && SyncHostFile(m_file);
    if (rolled_back) {
        // Not settled while the journal stays: it would block the next commit
        rolled_back = RetireJournalFile(jpath);
    } else {
        LOG_MSG("KIOSK: FAT commit on %s failed; rollback pending at next open (journal kept)", m_path.c_str());
    }
    return rolled_back;
}

void KioskFileSectorDevice::SetJournalOwnerResolver(std::function<KioskJournalOwnerState(const std::string&)> resolver) {
    std::lock_guard<std::mutex> guard(g_owner_resolver_mutex);
    g_owner_resolver = std::move(resolver);
}

// Default two-phase commit: keep the sectors and apply them at Finalize. Not durable, so an
// owner tag (whose outcome recovery would have to settle) is refused.
bool KioskSectorDevice::PrepareSectorsAtomically(const SectorMap& sectors, const std::string& owner_tag) {
    if (m_default_has_prepared || !IsWritable() || !owner_tag.empty()) return false;
    m_default_prepared = sectors;
    m_default_has_prepared = true;
    return true;
}

bool KioskSectorDevice::FinalizePrepared() {
    if (!m_default_has_prepared) return false;
    SectorMap sectors;
    sectors.swap(m_default_prepared);
    m_default_has_prepared = false;
    return CommitSectorsAtomically(sectors);
}

bool KioskSectorDevice::AbortPrepared() {
    m_default_prepared.clear();
    m_default_has_prepared = false;
    return true;
}

// ============================================================================
// KioskMemorySectorDevice / KioskImageDiskSectorDevice
// ============================================================================

bool KioskMemorySectorDevice::ReadSectors(uint64_t lba, uint32_t count, uint8_t* out) {
    if (count == 0 || lba + count > GetSectorCount()) return false;
    std::memcpy(out, m_ro->data() + lba * kSector, static_cast<size_t>(count) * kSector);
    return true;
}

bool KioskMemorySectorDevice::WriteSectorsDirect(uint64_t lba, uint32_t count, const uint8_t* in) {
    if (!m_rw || count == 0 || lba + count > GetSectorCount()) return false;
    std::memcpy(m_rw->data() + lba * kSector, in, static_cast<size_t>(count) * kSector);
    return true;
}

bool KioskMemorySectorDevice::CommitSectorsAtomically(const SectorMap& sectors) {
    if (!m_rw) return false;
    for (SectorMap::const_iterator it = sectors.begin(); it != sectors.end(); ++it) {
        if (it->second.size() != kSector || it->first >= GetSectorCount()) return false;
    }
    for (SectorMap::const_iterator it = sectors.begin(); it != sectors.end(); ++it) {
        std::memcpy(m_rw->data() + it->first * kSector, it->second.data(), kSector);
    }
    return true;
}

KioskImageDiskSectorDevice::KioskImageDiskSectorDevice(imageDisk* disk, bool owns_disk)
    : m_disk(disk), m_owns(owns_disk) {}

KioskImageDiskSectorDevice::~KioskImageDiskSectorDevice() {
    if (m_owns && m_disk) delete m_disk;
    m_disk = nullptr;
}

bool KioskImageDiskSectorDevice::IsUsable() const {
    return m_disk != nullptr && m_disk->getSectSize() == kSector;
}

uint64_t KioskImageDiskSectorDevice::GetSectorCount() const {
    return IsUsable() ? m_disk->getLBA() : 0;
}

bool KioskImageDiskSectorDevice::ReadSectors(uint64_t lba, uint32_t count, uint8_t* out) {
    if (!IsUsable() || count == 0 || lba + count > 0xFFFFFFFFULL) return false;
    for (uint32_t i = 0; i < count; ++i) {
        if (m_disk->Read_AbsoluteSector(static_cast<uint32_t>(lba + i), out + static_cast<size_t>(i) * kSector) !=
            Int13Status::NoError) {
            return false;
        }
    }
    return true;
}

// ============================================================================
// KioskFatVolume: mounting
// ============================================================================

KioskFatVolume::~KioskFatVolume() {
    Close();
}

bool KioskFatVolume::SelectPartition(KioskSectorDevice& device, bool require_within_device,
                                     uint32_t& out_lba, uint32_t& out_sector_count) {
    uint8_t sec0[kSector];
    if (!device.ReadSectors(0, 1, sec0)) return false;
    const uint64_t dev_secs = device.GetSectorCount();

    FatGeometry g;
    if (ParseFatGeometry(sec0, 0, 0, dev_secs, require_within_device, g)) {
        out_lba = 0;
        out_sector_count = g.total_sectors;
        return true;
    }
    if (sec0[510] != 0x55 || sec0[511] != 0xAA) return false;

    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < 4; ++i) {
            const uint8_t* pe = sec0 + 0x1BE + i * 16;
            const uint8_t status = pe[0];
            if (status != 0x00 && status != 0x80) continue;
            if ((pass == 0) != (status == 0x80)) continue; // Active entries first
            const uint32_t lba = ReadLe32(pe + 8);
            const uint32_t count = ReadLe32(pe + 12);
            if (!IsFatPartitionType(pe[4]) || lba == 0 || count == 0) continue;

            uint8_t vbr[kSector];
            if (!device.ReadSectors(lba, 1, vbr)) continue;
            if (ParseFatGeometry(vbr, lba, count, dev_secs, require_within_device, g)) {
                out_lba = lba;
                out_sector_count = g.total_sectors;
                return true;
            }
            if (LooksLikeFatBootSector(vbr)) {
                return false; // A FAT volume is present but inconsistent: never act on another one
            }
        }
    }
    return false;
}

bool KioskFatVolume::MountInternal(KioskSectorDevice* device, bool writable, std::string* out_error) {
    m_device = device;
    m_mounted = false;
    m_writable = writable;
    DiscardChanges();

    if (!device) {
        if (out_error) *out_error = "No disk device";
        return false;
    }
    if (writable && !device->IsWritable()) {
        if (out_error) *out_error = "Disk image is not writable";
        return false;
    }
    uint32_t lba = 0;
    uint32_t count = 0;
    // Trimmed images (BPB extends past EOF) are accepted; writes stay inside the file below.
    if (!SelectPartition(*device, false, lba, count)) {
        if (out_error) *out_error = "Disk image does not contain a usable FAT12/FAT16/FAT32 volume";
        return false;
    }
    uint8_t vbr[kSector];
    FatGeometry g;
    if (!device->ReadSectors(lba, 1, vbr) ||
        !ParseFatGeometry(vbr, lba, lba == 0 ? 0 : count, device->GetSectorCount(), false, g)) {
        if (out_error) *out_error = "Failed to parse FAT boot sector";
        return false;
    }

    m_fs_type = g.type;
    m_part_lba = lba;
    m_sectors_per_cluster = g.sectors_per_cluster;
    m_reserved_sectors = g.reserved;
    m_num_fats = g.num_fats;
    m_total_sectors = g.total_sectors;
    m_fat_size_sectors = g.fat_size;
    m_root_dir_sectors = g.root_dir_sectors;
    m_first_data_sector = g.first_data;
    m_cluster_count = g.clusters;
    m_root_cluster = g.root_cluster;
    m_active_fat = g.active_fat;
    m_fat_mirroring = g.mirroring;
    m_fsinfo_sector = g.fsinfo_sector;
    m_alloc_hint = 2;
    m_alloc_limit = m_cluster_count;
    if (writable) {
        // Metadata regions must exist; only clusters physically inside the file are allocatable.
        const uint64_t data_start = static_cast<uint64_t>(lba) + g.first_data;
        if (data_start > device->GetSectorCount()) {
            if (out_error) *out_error = "Disk image is truncated before its data region";
            return false;
        }
        const uint64_t present = (device->GetSectorCount() - data_start) / g.sectors_per_cluster;
        if (present < m_alloc_limit) m_alloc_limit = static_cast<uint32_t>(present);
    }
    m_mounted = true;
    return true;
}

bool KioskFatVolume::Mount(KioskSectorDevice* device, std::string* out_error) {
    Close();
    return MountInternal(device, device != nullptr && device->IsWritable(), out_error);
}

bool KioskFatVolume::OpenImageFile(const std::string& path, bool writable, std::string* out_error) {
    Close();
    std::string ext = path.size() >= 4 ? ToUpperAscii(path.substr(path.size() - 4)) : std::string();
    if (ext == ".VHD") {
        if (writable) {
            if (out_error) *out_error = "VHD disk images cannot be modified by the kiosk FAT writer: " + path;
            return false;
        }
        imageDisk* vhd = nullptr;
        // Upstream VHD code opens the file with the narrow fopen: give it the ASCII form
        const std::string vhd_path = KioskHost::GetEmulatorPath(path);
        if (imageDiskVHD::Open(vhd_path.c_str(), /*readOnly=*/true, &vhd) != imageDiskVHD::OPEN_SUCCESS || !vhd) {
            if (out_error) *out_error = "Failed to open VHD image: " + path;
            return false;
        }
        vhd->kiosk_write_protected = true;
        vhd->kiosk_host_readonly = true;
        KioskImageDiskSectorDevice* dev = new KioskImageDiskSectorDevice(vhd, /*owns_disk=*/true);
        m_owned_device.reset(dev);
        if (!dev->IsUsable()) {
            if (out_error) *out_error = "VHD image does not use 512-byte sectors: " + path;
            Close();
            return false;
        }
    } else {
        KioskFileSectorDevice* dev = new KioskFileSectorDevice();
        m_owned_device.reset(dev);
        if (!dev->Open(path, writable, out_error)) {
            Close();
            return false;
        }
    }
    if (!MountInternal(m_owned_device.get(), writable, out_error)) {
        Close();
        return false;
    }
    return true;
}

bool KioskFatVolume::OpenImageDisk(imageDisk* non_owning_disk, std::string* out_error) {
    Close();
    KioskImageDiskSectorDevice* dev = new KioskImageDiskSectorDevice(non_owning_disk, /*owns_disk=*/false);
    m_owned_device.reset(dev);
    if (!dev->IsUsable()) {
        if (out_error) *out_error = "Disk does not use 512-byte sectors";
        Close();
        return false;
    }
    if (!MountInternal(dev, false, out_error)) {
        Close();
        return false;
    }
    return true;
}

void KioskFatVolume::Close() {
    if (m_commit_prepared) AbortPreparedCommit();
    DiscardChanges();
    m_mounted = false;
    m_writable = false;
    m_device = nullptr;
    m_owned_device.reset();
}

void KioskFatVolume::DiscardChanges() {
    // Directly written fresh clusters stay unreferenced (free) on disk: nothing to undo.
    m_dirty.clear();
    m_fat_cache.clear();
    m_fresh_clusters.clear();
    m_freed_clusters.clear();
    m_free_cluster_delta = 0;
    m_poisoned = false;
}

// ============================================================================
// Sector, cluster and FAT primitives
// ============================================================================

bool KioskFatVolume::IsFatSector(uint64_t lba) const {
    const uint64_t start = static_cast<uint64_t>(m_part_lba) + m_reserved_sectors;
    return lba >= start && lba < start + static_cast<uint64_t>(m_num_fats) * m_fat_size_sectors;
}

bool KioskFatVolume::ReadSector(uint64_t lba, uint8_t out[512]) const {
    if (!m_mounted) return false;
    std::map<uint64_t, std::vector<uint8_t>>::const_iterator d = m_dirty.find(lba);
    if (d != m_dirty.end()) {
        std::memcpy(out, d->second.data(), kSector);
        return true;
    }
    if (!IsFatSector(lba)) {
        return m_device->ReadSectors(lba, 1, out);
    }
    std::map<uint64_t, std::vector<uint8_t>>::const_iterator c = m_fat_cache.find(lba);
    if (c != m_fat_cache.end()) {
        std::memcpy(out, c->second.data(), kSector);
        return true;
    }
    if (!m_device->ReadSectors(lba, 1, out)) return false;
    if (m_fat_cache.size() >= kMaxFatCacheSectors) m_fat_cache.erase(m_fat_cache.begin());
    m_fat_cache[lba].assign(out, out + kSector);
    return true;
}

bool KioskFatVolume::StageSector(uint64_t lba, const uint8_t in[512]) {
    if (!IsWritable()) return false;
    const uint64_t data_start = static_cast<uint64_t>(m_part_lba) + m_first_data_sector;
    if (lba >= data_start) {
        const uint64_t rel = (lba - data_start) / m_sectors_per_cluster;
        if (rel <= 0xFFFFFFFDULL && m_fresh_clusters.count(static_cast<uint32_t>(rel + 2U)) != 0) {
            return m_device->WriteSectorsDirect(lba, 1, in); // Unreferenced until commit
        }
    }
    m_dirty[lba].assign(in, in + kSector);
    m_fat_cache.erase(lba);
    return true;
}

uint64_t KioskFatVolume::ClusterToLba(uint32_t cluster) const {
    return static_cast<uint64_t>(m_part_lba) + m_first_data_sector +
           static_cast<uint64_t>(cluster - 2U) * m_sectors_per_cluster;
}

bool KioskFatVolume::IsValidCluster(uint32_t cluster) const {
    return cluster >= 2 && (cluster - 2U) < m_cluster_count;
}

bool KioskFatVolume::IsEndOfChain(uint32_t value) const {
    if (m_fs_type == FilesystemType::FAT12) return value >= 0x0FF8U;
    if (m_fs_type == FilesystemType::FAT16) return value >= 0xFFF8U;
    return (value & 0x0FFFFFFFU) >= 0x0FFFFFF8U;
}

uint32_t KioskFatVolume::EndOfChainValue() const {
    if (m_fs_type == FilesystemType::FAT12) return 0x0FFFU;
    if (m_fs_type == FilesystemType::FAT16) return 0xFFFFU;
    return 0x0FFFFFFFU;
}

uint32_t KioskFatVolume::ResolveDirCluster(uint32_t dir_handle) const {
    if (dir_handle == kRootDir && m_fs_type == FilesystemType::FAT32) return m_root_cluster;
    return dir_handle;
}

const uint8_t* KioskFatVolume::PeekFatSector(uint64_t lba) const {
    std::map<uint64_t, std::vector<uint8_t>>::const_iterator d = m_dirty.find(lba);
    if (d != m_dirty.end()) return d->second.data();
    std::map<uint64_t, std::vector<uint8_t>>::const_iterator c = m_fat_cache.find(lba);
    if (c != m_fat_cache.end()) return c->second.data();
    std::vector<uint8_t> buf(kSector);
    if (!m_device->ReadSectors(lba, 1, buf.data())) return nullptr;
    if (m_fat_cache.size() >= kMaxFatCacheSectors) m_fat_cache.erase(m_fat_cache.begin());
    std::vector<uint8_t>& slot = m_fat_cache[lba];
    slot.swap(buf);
    return slot.data();
}

bool KioskFatVolume::GetFatEntry(uint32_t cluster, uint32_t& out_value) const {
    if (!m_mounted || !IsValidCluster(cluster)) return false;
    const uint64_t fat_lba = static_cast<uint64_t>(m_part_lba) + m_reserved_sectors +
                             static_cast<uint64_t>(m_active_fat) * m_fat_size_sectors;

    if (m_fs_type == FilesystemType::FAT12) {
        const uint64_t off = static_cast<uint64_t>(cluster) + cluster / 2U;
        const uint64_t idx = off / kSector;
        const uint32_t in = static_cast<uint32_t>(off % kSector);
        if (idx >= m_fat_size_sectors) return false;
        const uint8_t* sec = PeekFatSector(fat_lba + idx);
        if (!sec) return false;
        uint16_t raw = 0;
        if (in == kSector - 1U) {
            const uint8_t lo = sec[kSector - 1U]; // Copy before the next peek may evict this sector
            if (idx + 1U >= m_fat_size_sectors) return false;
            const uint8_t* next = PeekFatSector(fat_lba + idx + 1U);
            if (!next) return false;
            raw = static_cast<uint16_t>(lo | (static_cast<uint16_t>(next[0]) << 8));
        } else {
            raw = ReadLe16(sec + in);
        }
        out_value = (cluster & 1U) ? static_cast<uint32_t>(raw >> 4) : static_cast<uint32_t>(raw & 0x0FFFU);
        return true;
    }

    const uint64_t off = static_cast<uint64_t>(cluster) * (m_fs_type == FilesystemType::FAT16 ? 2U : 4U);
    const uint64_t idx = off / kSector;
    const uint32_t in = static_cast<uint32_t>(off % kSector);
    if (idx >= m_fat_size_sectors) return false;
    const uint8_t* sec = PeekFatSector(fat_lba + idx);
    if (!sec) return false;
    out_value = (m_fs_type == FilesystemType::FAT16) ? ReadLe16(sec + in) : (ReadLe32(sec + in) & 0x0FFFFFFFU);
    return true;
}

bool KioskFatVolume::SetFatEntry(uint32_t cluster, uint32_t value) {
    if (!IsWritable() || !IsValidCluster(cluster)) return false;
    for (uint32_t f = 0; f < m_num_fats; ++f) {
        if (!m_fat_mirroring && f != m_active_fat) continue; // Only the active FAT is live
        const uint64_t fat_lba = static_cast<uint64_t>(m_part_lba) + m_reserved_sectors +
                                 static_cast<uint64_t>(f) * m_fat_size_sectors;
        uint8_t sec[kSector];

        if (m_fs_type == FilesystemType::FAT12) {
            const uint64_t off = static_cast<uint64_t>(cluster) + cluster / 2U;
            const uint64_t idx = off / kSector;
            const uint32_t in = static_cast<uint32_t>(off % kSector);
            if (idx >= m_fat_size_sectors || !ReadSector(fat_lba + idx, sec)) return false;
            const uint16_t v = static_cast<uint16_t>(value & 0x0FFFU);
            if (in == kSector - 1U) {
                uint8_t next[kSector];
                if (idx + 1U >= m_fat_size_sectors || !ReadSector(fat_lba + idx + 1U, next)) return false;
                uint16_t raw = static_cast<uint16_t>(sec[kSector - 1U] | (static_cast<uint16_t>(next[0]) << 8));
                raw = (cluster & 1U) ? static_cast<uint16_t>((raw & 0x000FU) | (v << 4))
                                     : static_cast<uint16_t>((raw & 0xF000U) | v);
                sec[kSector - 1U] = static_cast<uint8_t>(raw & 0xFFU);
                next[0] = static_cast<uint8_t>(raw >> 8);
                if (!StageSector(fat_lba + idx, sec) || !StageSector(fat_lba + idx + 1U, next)) return false;
            } else {
                uint16_t raw = ReadLe16(sec + in);
                raw = (cluster & 1U) ? static_cast<uint16_t>((raw & 0x000FU) | (v << 4))
                                     : static_cast<uint16_t>((raw & 0xF000U) | v);
                WriteLe16(sec + in, raw);
                if (!StageSector(fat_lba + idx, sec)) return false;
            }
            continue;
        }

        const uint64_t off = static_cast<uint64_t>(cluster) * (m_fs_type == FilesystemType::FAT16 ? 2U : 4U);
        const uint64_t idx = off / kSector;
        const uint32_t in = static_cast<uint32_t>(off % kSector);
        if (idx >= m_fat_size_sectors || !ReadSector(fat_lba + idx, sec)) return false;
        if (m_fs_type == FilesystemType::FAT16) {
            WriteLe16(sec + in, static_cast<uint16_t>(value & 0xFFFFU));
        } else {
            const uint32_t old = ReadLe32(sec + in);
            WriteLe32(sec + in, (old & 0xF0000000U) | (value & 0x0FFFFFFFU));
        }
        if (!StageSector(fat_lba + idx, sec)) return false;
    }
    return true;
}

bool KioskFatVolume::AllocateChain(uint32_t count, std::vector<uint32_t>& out_chain) {
    out_chain.clear();
    if (count == 0) return true;
    if (!IsWritable() || m_poisoned) return false;
    const uint32_t end = m_alloc_limit + 2U;
    uint32_t c = (m_alloc_hint >= 2 && m_alloc_hint < end) ? m_alloc_hint : 2U;
    for (uint32_t scanned = 0; scanned < m_alloc_limit && out_chain.size() < count; ++scanned) {
        uint32_t v = 0;
        // Clusters freed during this transaction stay unused: on disk they still hold live data.
        if (GetFatEntry(c, v) && v == 0 && m_freed_clusters.count(c) == 0) {
            out_chain.push_back(c);
        }
        if (++c >= end) c = 2U;
    }
    if (out_chain.size() < count) {
        out_chain.clear();
        return false;
    }
    for (size_t i = 0; i < out_chain.size(); ++i) {
        const uint32_t next = (i + 1 < out_chain.size()) ? out_chain[i + 1] : EndOfChainValue();
        if (!SetFatEntry(out_chain[i], next)) {
            // Partially linked chain: never commit it
            for (size_t k = 0; k < out_chain.size(); ++k) m_freed_clusters.insert(out_chain[k]);
            m_poisoned = true;
            out_chain.clear();
            return false;
        }
        m_fresh_clusters.insert(out_chain[i]);
    }
    m_free_cluster_delta -= static_cast<int64_t>(out_chain.size());
    m_alloc_hint = out_chain.back() + 1U;
    if (m_alloc_hint >= end) m_alloc_hint = 2U;
    return true;
}

bool KioskFatVolume::FreeChain(const std::vector<uint32_t>& chain) {
    bool ok = true;
    for (size_t i = 0; i < chain.size(); ++i) {
        // Reserve first: even if the FAT update only half-stages (e.g. one mirror), the
        // cluster can never be reallocated or written directly in this transaction.
        m_freed_clusters.insert(chain[i]);
        m_fresh_clusters.erase(chain[i]);
        if (SetFatEntry(chain[i], 0)) {
            ++m_free_cluster_delta;
        } else {
            ok = false;
        }
    }
    if (!ok) {
        m_poisoned = true; // FAT copies may now disagree: this transaction must be discarded
        LOG_MSG("KIOSK: FAT free failed; transaction can only be discarded");
    }
    return ok;
}

bool KioskFatVolume::CollectChain(uint32_t first_cluster, std::vector<uint32_t>& out_chain) const {
    out_chain.clear();
    std::unordered_set<uint32_t> visited;
    uint32_t cur = first_cluster;
    while (true) {
        if (!IsValidCluster(cur) || !visited.insert(cur).second || out_chain.size() >= kMaxChainClusters) {
            return false;
        }
        out_chain.push_back(cur);
        uint32_t next = 0;
        if (!GetFatEntry(cur, next)) return false;
        if (IsEndOfChain(next)) return true;
        cur = next;
    }
}

bool KioskFatVolume::WriteClusterData(uint32_t cluster, const uint8_t* data) {
    const uint64_t lba = ClusterToLba(cluster);
    if (m_fresh_clusters.count(cluster) != 0) {
        return m_device->WriteSectorsDirect(lba, m_sectors_per_cluster, data);
    }
    for (uint32_t s = 0; s < m_sectors_per_cluster; ++s) {
        if (!StageSector(lba + s, data + static_cast<size_t>(s) * kSector)) return false;
    }
    return true;
}

// ============================================================================
// Directory reading
// ============================================================================

bool KioskFatVolume::GetDirectorySectors(uint32_t dir_handle, std::vector<uint64_t>& out_lbas,
                                         uint32_t& out_last_cluster) const {
    out_lbas.clear();
    out_last_cluster = 0;
    if (!m_mounted) return false;

    if (dir_handle == kRootDir && m_fs_type != FilesystemType::FAT32) {
        const uint64_t start = static_cast<uint64_t>(m_part_lba) + m_reserved_sectors +
                               static_cast<uint64_t>(m_num_fats) * m_fat_size_sectors;
        for (uint32_t s = 0; s < m_root_dir_sectors; ++s) out_lbas.push_back(start + s);
        return !out_lbas.empty();
    }

    std::vector<uint32_t> chain;
    if (!CollectChain(ResolveDirCluster(dir_handle), chain)) return false;
    for (size_t i = 0; i < chain.size(); ++i) {
        const uint64_t base = ClusterToLba(chain[i]);
        for (uint32_t s = 0; s < m_sectors_per_cluster; ++s) out_lbas.push_back(base + s);
    }
    out_last_cluster = chain.back();
    return true;
}

bool KioskFatVolume::ParseDirectorySectors(const std::vector<uint64_t>& lbas,
                                           std::vector<FatDirEntry>& out_entries) const {
    out_entries.clear();
    bool lfn_active = false;
    uint8_t lfn_checksum = 0;
    uint8_t lfn_expected_ord = 0;
    std::vector<std::vector<uint16_t>> lfn_chunks;
    uint8_t sec[kSector];

    for (size_t s = 0; s < lbas.size(); ++s) {
        if (!ReadSector(lbas[s], sec)) return false;
        for (uint32_t off = 0; off < kSector; off += 32U) {
            const uint8_t* e = sec + off;
            if (e[0] == 0x00) return true; // End of directory
            if (e[0] == 0xE5) {
                lfn_active = false;
                lfn_chunks.clear();
                continue;
            }
            const uint8_t attr = e[11];
            if ((attr & 0x3FU) == 0x0FU) {
                const uint8_t seq = e[0] & 0x1FU;
                const bool is_last = (e[0] & 0x40U) != 0;
                if (seq == 0 || seq > 20) {
                    lfn_active = false;
                    lfn_chunks.clear();
                    continue;
                }
                if (is_last) {
                    lfn_chunks.assign(seq, std::vector<uint16_t>());
                    lfn_checksum = e[13];
                    lfn_expected_ord = seq;
                    lfn_active = true;
                } else if (!lfn_active || e[13] != lfn_checksum || seq != lfn_expected_ord) {
                    lfn_active = false;
                    lfn_chunks.clear();
                    continue;
                }
                std::vector<uint16_t> chars(13, 0);
                for (int k = 0; k < 5; ++k) chars[k] = ReadLe16(e + 1 + k * 2);
                for (int k = 0; k < 6; ++k) chars[5 + k] = ReadLe16(e + 14 + k * 2);
                for (int k = 0; k < 2; ++k) chars[11 + k] = ReadLe16(e + 28 + k * 2);
                lfn_chunks[seq - 1] = chars;
                lfn_expected_ord = static_cast<uint8_t>(seq - 1);
                continue;
            }
            if (attr & 0x08U) { // Volume label
                lfn_active = false;
                lfn_chunks.clear();
                continue;
            }

            const std::string short_name = ShortNameToDisplay(e);
            std::string full_name = short_name;
            if (lfn_active && lfn_expected_ord == 0 && ShortNameChecksum(e) == lfn_checksum) {
                std::vector<uint16_t> combined;
                for (size_t c = 0; c < lfn_chunks.size(); ++c) {
                    combined.insert(combined.end(), lfn_chunks[c].begin(), lfn_chunks[c].end());
                }
                const std::string decoded = Utf16ToUtf8(combined);
                if (!decoded.empty()) full_name = decoded;
            }
            lfn_active = false;
            lfn_chunks.clear();
            if (short_name == "." || short_name == "..") continue;

            FatDirEntry entry;
            entry.name = full_name;
            entry.short_name = ToUpperAscii(short_name);
            entry.is_directory = (attr & 0x10U) != 0;
            entry.attributes = attr;
            const uint32_t hi = (m_fs_type == FilesystemType::FAT32) ? static_cast<uint32_t>(ReadLe16(e + 20)) : 0U;
            entry.first_cluster = ((hi << 16) | ReadLe16(e + 26)) & 0x0FFFFFFFU;
            entry.file_size = ReadLe32(e + 28);
            entry.entry_lba = lbas[s];
            entry.entry_offset = off;
            out_entries.push_back(entry);
        }
    }
    return true;
}

bool KioskFatVolume::ListDirectoryCluster(uint32_t dir_cluster, std::vector<FatDirEntry>& out_entries) const {
    out_entries.clear();
    if (!m_mounted) return false;

    if (dir_cluster == kRootDir && m_fs_type != FilesystemType::FAT32) {
        std::vector<uint64_t> lbas;
        uint32_t last = 0;
        return GetDirectorySectors(kRootDir, lbas, last) && ParseDirectorySectors(lbas, out_entries);
    }

    // Cluster-backed directory: stop at the end-of-directory marker so a damaged chain
    // beyond it does not hide valid entries.
    uint32_t cur = ResolveDirCluster(dir_cluster);
    std::unordered_set<uint32_t> visited;
    std::vector<uint64_t> lbas;
    uint8_t sec[kSector];
    const size_t kMaxDirClusters = 65536U;
    while (true) {
        if (!IsValidCluster(cur) || !visited.insert(cur).second || visited.size() > kMaxDirClusters) return false;
        const uint64_t base = ClusterToLba(cur);
        bool saw_eod = false;
        for (uint32_t s = 0; s < m_sectors_per_cluster && !saw_eod; ++s) {
            if (!ReadSector(base + s, sec)) return false;
            lbas.push_back(base + s);
            for (uint32_t off = 0; off < kSector; off += 32U) {
                if (sec[off] == 0x00) { saw_eod = true; break; }
            }
        }
        if (saw_eod) break;
        uint32_t next = 0;
        if (!GetFatEntry(cur, next)) return false;
        if (IsEndOfChain(next)) break;
        cur = next;
    }
    return ParseDirectorySectors(lbas, out_entries);
}

bool KioskFatVolume::ListDirectory(const FatDirEntry* dir, std::vector<FatDirEntry>& out_entries) const {
    out_entries.clear();
    if (dir == nullptr) return ListDirectoryCluster(kRootDir, out_entries);
    if (!dir->is_directory || !IsValidCluster(dir->first_cluster)) return false;
    return ListDirectoryCluster(dir->first_cluster, out_entries);
}

bool KioskFatVolume::FindInDirectory(uint32_t dir_handle, const std::string& name, FatDirEntry& out_entry) const {
    std::vector<FatDirEntry> entries;
    if (!ListDirectoryCluster(dir_handle, entries)) return false;
    const std::string target = ToUpperAscii(name);
    for (size_t i = 0; i < entries.size(); ++i) {
        if (ToUpperAscii(entries[i].name) == target || entries[i].short_name == target) {
            out_entry = entries[i];
            return true;
        }
    }
    return false;
}

bool KioskFatVolume::FindPath(const std::string& guest_path, FatDirEntry& out_entry) const {
    if (!m_mounted) return false;
    const std::string trimmed = TrimAscii(guest_path);
    if (trimmed.size() >= 2 && trimmed[1] == ':' &&
        std::toupper(static_cast<unsigned char>(trimmed[0])) != 'C') {
        return false; // Only drive-less or C: paths belong to the mounted primary volume
    }
    const std::vector<std::string> parts = SplitGuestPath(trimmed);
    if (parts.empty()) return false;

    uint32_t dir = kRootDir;
    FatDirEntry cur;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (!FindInDirectory(dir, parts[i], cur)) return false;
        if (i + 1 < parts.size()) {
            if (!cur.is_directory || !IsValidCluster(cur.first_cluster)) return false;
            dir = cur.first_cluster;
        }
    }
    out_entry = cur;
    return true;
}

bool KioskFatVolume::PathExists(const std::string& guest_path) const {
    FatDirEntry e;
    return FindPath(guest_path, e);
}

bool KioskFatVolume::ReadFile(const FatDirEntry& entry, std::vector<uint8_t>& out_data, size_t max_bytes) const {
    out_data.clear();
    if (!m_mounted || entry.is_directory) return false;
    if (entry.file_size == 0) return true;
    if (entry.first_cluster < 2) return false;

    const size_t target = (std::min)(static_cast<size_t>(entry.file_size), max_bytes);
    out_data.reserve(target);
    std::unordered_set<uint32_t> visited;
    uint32_t cur = entry.first_cluster;
    uint8_t sec[kSector];

    while (!IsEndOfChain(cur) && out_data.size() < target) {
        if (!IsValidCluster(cur)) return false;
        if (!visited.insert(cur).second) break; // Cycle protection
        const uint64_t lba = ClusterToLba(cur);
        for (uint32_t s = 0; s < m_sectors_per_cluster && out_data.size() < target; ++s) {
            if (!ReadSector(lba + s, sec)) return false;
            const size_t take = (std::min)(static_cast<size_t>(kSector), target - out_data.size());
            out_data.insert(out_data.end(), sec, sec + take);
        }
        if (out_data.size() >= target) break;
        uint32_t next = 0;
        if (!GetFatEntry(cur, next)) return false;
        if (!IsEndOfChain(next) && !IsValidCluster(next)) return false; // Free or out-of-range link
        cur = next;
    }
    return out_data.size() == target;
}

// ============================================================================
// Writing
// ============================================================================

uint64_t KioskFatVolume::ComputeFreeBytes() const {
    if (!m_mounted) return 0;
    uint64_t free_clusters = 0;
    const uint32_t end = (m_writable ? m_alloc_limit : m_cluster_count) + 2U;
    for (uint32_t c = 2; c < end; ++c) {
        uint32_t v = 0;
        if (!GetFatEntry(c, v)) break;
        if (v == 0 && m_freed_clusters.count(c) == 0) ++free_clusters;
    }
    return free_clusters * m_sectors_per_cluster * kSector;
}

bool KioskFatVolume::ShortNameExists(const std::vector<uint64_t>& lbas, const uint8_t sfn[11]) const {
    uint8_t sec[kSector];
    for (size_t s = 0; s < lbas.size(); ++s) {
        if (!ReadSector(lbas[s], sec)) return false;
        for (uint32_t off = 0; off < kSector; off += 32U) {
            const uint8_t* e = sec + off;
            if (e[0] == 0x00) return false;
            if (e[0] == 0xE5 || e[11] == 0x0F || (e[11] & 0x08U)) continue;
            if (std::memcmp(e, sfn, 11) == 0) return true;
        }
    }
    return false;
}

bool KioskFatVolume::AddDirectoryEntry(uint32_t dir_handle, const std::string& name, uint8_t attr,
                                       uint32_t first_cluster, uint32_t file_size, bool allow_lfn,
                                       std::string& out_error) {
    std::vector<uint64_t> lbas;
    uint32_t last_cluster = 0;
    if (!GetDirectorySectors(dir_handle, lbas, last_cluster)) {
        out_error = "Failed to enumerate directory sectors";
        return false;
    }

    std::vector<uint16_t> name16 = Utf8ToUtf16(name);
    if (name16.size() > 255U) name16.resize(255U);

    uint8_t sfn[11];
    bool lossy = false;
    Format83Name(name, sfn, lossy);
    if (ShortNameExists(lbas, sfn)) {
        bool resolved = false;
        for (int n = 1; n <= 9999 && !resolved; ++n) {
            const std::string tilde = "~" + std::to_string(n);
            const size_t tlen = tilde.size();
            uint8_t cand[11];
            std::memcpy(cand, sfn, 11);
            size_t prefix_len = 8 - tlen;
            for (size_t k = 0; k < prefix_len; ++k) {
                if (cand[k] == ' ') { prefix_len = k; break; }
            }
            std::memcpy(cand + prefix_len, tilde.data(), tlen);
            for (size_t k = prefix_len + tlen; k < 8; ++k) cand[k] = ' ';
            if (!ShortNameExists(lbas, cand)) {
                std::memcpy(sfn, cand, 11);
                lossy = true;
                resolved = true;
            }
        }
        if (!resolved) {
            out_error = "Could not generate a unique 8.3 name for " + name;
            return false;
        }
    }

    // Raw 32-byte slots: optional LFN entries (highest ordinal first), then the SFN entry
    std::vector<std::vector<uint8_t>> slots;
    if (allow_lfn && lossy) {
        const uint8_t csum = ShortNameChecksum(sfn);
        const size_t lfn_count = (name16.size() + 12U) / 13U;
        static const int kOffsets[13] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
        for (size_t idx = lfn_count; idx >= 1; --idx) {
            std::vector<uint8_t> lfn(32, 0xFF);
            lfn[0] = static_cast<uint8_t>(idx | ((idx == lfn_count) ? 0x40U : 0x00U));
            lfn[11] = 0x0F;
            lfn[12] = 0x00;
            lfn[13] = csum;
            lfn[26] = 0x00;
            lfn[27] = 0x00;
            const size_t base = (idx - 1U) * 13U;
            for (int k = 0; k < 13; ++k) {
                const size_t ci = base + static_cast<size_t>(k);
                uint16_t u = 0xFFFFU;
                if (ci < name16.size()) u = name16[ci];
                else if (ci == name16.size()) u = 0x0000U;
                WriteLe16(lfn.data() + kOffsets[k], u);
            }
            slots.push_back(lfn);
        }
    }
    std::vector<uint8_t> sfn_ent(32, 0);
    std::memcpy(sfn_ent.data(), sfn, 11);
    sfn_ent[11] = attr;
    StampDosDateTime(sfn_ent.data());
    if (m_fs_type == FilesystemType::FAT32) {
        WriteLe16(sfn_ent.data() + 20, static_cast<uint16_t>((first_cluster >> 16) & 0xFFFFU));
    }
    WriteLe16(sfn_ent.data() + 26, static_cast<uint16_t>(first_cluster & 0xFFFFU));
    WriteLe32(sfn_ent.data() + 28, file_size);
    slots.push_back(sfn_ent);

    // Contiguous free run, never leaving a 0x00 end marker before the new entries
    const size_t need = slots.size();
    const size_t total_slots = lbas.size() * 16U;
    size_t run_start = 0;
    size_t run_len = 0;
    bool found = false;
    size_t eod_slot = total_slots;
    uint8_t sec[kSector];
    for (size_t slot = 0; slot < total_slots; ++slot) {
        if (slot % 16U == 0 && !ReadSector(lbas[slot / 16U], sec)) {
            out_error = "Failed to read directory sector";
            return false;
        }
        const uint8_t b0 = sec[(slot % 16U) * 32U];
        if (b0 == 0x00) {
            eod_slot = (run_len > 0) ? run_start : slot;
            if (total_slots - eod_slot >= need) {
                run_start = eod_slot;
                found = true;
            }
            break;
        } else if (b0 == 0xE5) {
            if (run_len == 0) run_start = slot;
            if (++run_len >= need) {
                found = true;
                break;
            }
        } else {
            run_len = 0;
        }
    }

    if (!found) {
        if (dir_handle == kRootDir && m_fs_type != FilesystemType::FAT32) {
            out_error = "Root directory is full";
            return false;
        }
        const size_t start_slot = eod_slot;
        const size_t remaining = (start_slot < total_slots) ? (total_slots - start_slot) : 0;
        const size_t additional = need - remaining;
        const size_t per_cluster = static_cast<size_t>(m_sectors_per_cluster) * 16U;
        const uint32_t extra_count = static_cast<uint32_t>((additional + per_cluster - 1U) / per_cluster);
        std::vector<uint32_t> extra;
        if (!AllocateChain(extra_count, extra)) {
            out_error = "Insufficient free space to grow directory";
            return false;
        }
        const std::vector<uint8_t> zero(static_cast<size_t>(m_sectors_per_cluster) * kSector, 0);
        for (size_t c = 0; c < extra.size(); ++c) {
            if (!WriteClusterData(extra[c], zero.data())) {
                FreeChain(extra);
                out_error = "Failed to initialize directory cluster";
                return false;
            }
        }
        if (!SetFatEntry(last_cluster, extra[0])) {
            FreeChain(extra);
            out_error = "Failed to link directory cluster";
            return false;
        }
        for (size_t c = 0; c < extra.size(); ++c) {
            const uint64_t base = ClusterToLba(extra[c]);
            for (uint32_t s = 0; s < m_sectors_per_cluster; ++s) lbas.push_back(base + s);
        }
        run_start = start_slot;
    }

    for (size_t i = 0; i < need; ++i) {
        const size_t slot = run_start + i;
        const uint64_t lba = lbas[slot / 16U];
        if (!ReadSector(lba, sec)) {
            out_error = "Failed to read directory sector";
            return false;
        }
        std::memcpy(sec + (slot % 16U) * 32U, slots[i].data(), 32);
        if (!StageSector(lba, sec)) {
            out_error = "Failed to stage directory sector";
            return false;
        }
    }
    return true;
}

bool KioskFatVolume::CreateSubdirectory(uint32_t parent_dir, const std::string& name, bool allow_lfn,
                                        uint32_t& out_cluster, std::string& out_error) {
    std::vector<uint32_t> cl;
    if (!AllocateChain(1, cl)) {
        out_error = "Insufficient free space to create directory " + name;
        return false;
    }
    out_cluster = cl[0];

    std::vector<uint8_t> buf(static_cast<size_t>(m_sectors_per_cluster) * kSector, 0);
    std::memset(buf.data(), ' ', 11);
    buf[0] = '.';
    buf[11] = 0x10;
    StampDosDateTime(buf.data());
    std::memset(buf.data() + 32, ' ', 11);
    buf[32] = '.';
    buf[33] = '.';
    buf[32 + 11] = 0x10;
    StampDosDateTime(buf.data() + 32);
    if (m_fs_type == FilesystemType::FAT32) {
        WriteLe16(buf.data() + 20, static_cast<uint16_t>((out_cluster >> 16) & 0xFFFFU));
        WriteLe16(buf.data() + 32 + 20, static_cast<uint16_t>((parent_dir >> 16) & 0xFFFFU));
    }
    WriteLe16(buf.data() + 26, static_cast<uint16_t>(out_cluster & 0xFFFFU));
    WriteLe16(buf.data() + 32 + 26, static_cast<uint16_t>(parent_dir & 0xFFFFU)); // 0 = root

    if (!WriteClusterData(out_cluster, buf.data())) {
        FreeChain(cl);
        out_error = "Failed to initialize subdirectory cluster";
        return false;
    }
    if (!AddDirectoryEntry(parent_dir, name, 0x10, out_cluster, 0, allow_lfn, out_error)) {
        FreeChain(cl);
        return false;
    }
    return true;
}

bool KioskFatVolume::EnsureChildDirectory(uint32_t parent_dir, const std::string& name, bool allow_lfn,
                                          uint32_t& out_child_dir, std::string& out_error) {
    if (!IsWritable()) {
        out_error = "Volume is not writable";
        return false;
    }
    FatDirEntry existing;
    if (FindInDirectory(parent_dir, name, existing)) {
        if (!existing.is_directory || !IsValidCluster(existing.first_cluster)) {
            out_error = "Path component is a file, not a directory: " + name;
            return false;
        }
        out_child_dir = existing.first_cluster;
        return true;
    }
    return CreateSubdirectory(parent_dir, name, allow_lfn, out_child_dir, out_error);
}

bool KioskFatVolume::EnsureDirectoryPath(const std::string& guest_path, bool allow_lfn,
                                         uint32_t& out_dir_cluster, std::string& out_error) {
    const std::vector<std::string> segs = SplitGuestPath(guest_path);
    uint32_t cur = kRootDir;
    for (size_t i = 0; i < segs.size(); ++i) {
        uint32_t next = 0;
        if (!EnsureChildDirectory(cur, segs[i], allow_lfn, next, out_error)) return false;
        cur = next;
    }
    out_dir_cluster = cur;
    return true;
}

bool KioskFatVolume::AddFileFromReader(uint32_t parent_dir, const std::string& name, uint64_t size,
                                       const ChunkReader& read_chunk, bool allow_lfn, std::string& out_error) {
    if (!IsWritable()) {
        out_error = "Volume is not writable";
        return false;
    }
    if (size > 0xFFFFFFFFULL) {
        out_error = "File is too large for a FAT volume (4 GB or more): " + name;
        return false;
    }
    FatDirEntry existing;
    if (FindInDirectory(parent_dir, name, existing)) {
        out_error = existing.is_directory ? ("Cannot overwrite directory with file: " + name)
                                          : ("Target file already exists on HDD image: " + name);
        return false;
    }
    const size_t cluster_bytes = static_cast<size_t>(m_sectors_per_cluster) * kSector;
    const uint32_t needed = static_cast<uint32_t>((size + cluster_bytes - 1U) / cluster_bytes);
    if (needed > kMaxChainClusters) {
        out_error = "File needs more clusters than the kiosk writes in one chain (" +
                    std::to_string(kMaxChainClusters) + "): " + name;
        return false;
    }
    std::vector<uint32_t> chain;
    if (!AllocateChain(needed, chain)) {
        out_error = "Insufficient free clusters while writing " + name;
        return false;
    }
    // One cluster in memory at a time: new data goes straight into clusters that were free
    std::vector<uint8_t> buf(cluster_bytes, 0);
    for (size_t i = 0; i < chain.size(); ++i) {
        std::fill(buf.begin(), buf.end(), 0);
        const uint64_t off = static_cast<uint64_t>(i) * cluster_bytes;
        const size_t len = static_cast<size_t>((std::min)(static_cast<uint64_t>(cluster_bytes), size - off));
        if (!read_chunk(buf.data(), off, len)) {
            FreeChain(chain);
            out_error = "Failed to read the source of " + name + " (it may have changed while being copied)";
            return false;
        }
        if (!WriteClusterData(chain[i], buf.data())) {
            FreeChain(chain);
            out_error = "Disk write error while writing " + name;
            return false;
        }
    }
    const uint32_t first = chain.empty() ? 0 : chain[0];
    if (!AddDirectoryEntry(parent_dir, name, 0x20, first, static_cast<uint32_t>(size), allow_lfn, out_error)) {
        FreeChain(chain);
        return false;
    }
    return true;
}

bool KioskFatVolume::AddFile(uint32_t parent_dir, const std::string& name, const std::vector<uint8_t>& data,
                             bool allow_lfn, std::string& out_error) {
    return AddFileFromReader(parent_dir, name, data.size(),
                             [&data](uint8_t* out, uint64_t off, size_t len) {
                                 std::memcpy(out, data.data() + off, len);
                                 return true;
                             },
                             allow_lfn, out_error);
}

bool KioskFatVolume::AddFileFromHost(uint32_t parent_dir, const std::string& name, const std::string& host_path,
                                     bool allow_lfn, std::string& out_error) {
    if (!IsWritable()) {
        out_error = "Volume is not writable";
        return false;
    }
    std::FILE* src = KioskHost::OpenFile(host_path, "rb"); // UTF-8 path on every host
    if (!src) {
        out_error = "Failed to open file for HDD injection: " + host_path;
        return false;
    }
    const int64_t size = HostFileSize(src);
    bool ok = size >= 0 && SeekHostFile(src, 0);
    if (ok) {
        uint64_t pos = 0; // Sequential reads; the reader is called in order
        ok = AddFileFromReader(parent_dir, name, static_cast<uint64_t>(size),
                               [src, &pos](uint8_t* out, uint64_t off, size_t len) {
                                   if (off != pos) return false;
                                   if (len > 0 && std::fread(out, 1, len, src) != len) return false;
                                   pos += len;
                                   return true;
                               },
                               allow_lfn, out_error);
        // A file that grew while being copied would be stored truncated: refuse it. The probe
        // must hit a clean end of file; a read error there is a failure too.
        if (ok && (std::fgetc(src) != EOF || std::ferror(src))) {
            out_error = "File changed or could not be read while being copied to the HDD image: " + host_path;
            ok = false;
            m_poisoned = true; // Its directory entry is staged; the caller must discard
        }
    } else {
        out_error = "Failed to read file for HDD injection: " + host_path;
    }
    std::fclose(src);
    return ok;
}

bool KioskFatVolume::WriteFileReplacing(uint32_t parent_dir, const std::string& name,
                                        const std::vector<uint8_t>& data, std::string& out_error) {
    if (!IsWritable()) {
        out_error = "Volume is not writable";
        return false;
    }
    FatDirEntry entry;
    if (!FindInDirectory(parent_dir, name, entry)) {
        return AddFile(parent_dir, name, data, false, out_error);
    }
    if (entry.is_directory) {
        out_error = "Cannot overwrite directory with file: " + name;
        return false;
    }

    const size_t cluster_bytes = static_cast<size_t>(m_sectors_per_cluster) * kSector;
    const size_t needed = (data.size() + cluster_bytes - 1U) / cluster_bytes;
    std::vector<uint32_t> chain;
    if (entry.first_cluster >= 2 && !CollectChain(entry.first_cluster, chain)) {
        out_error = "Existing file has a corrupt cluster chain: " + name;
        return false;
    }
    if (chain.size() < needed) {
        std::vector<uint32_t> extra;
        if (!AllocateChain(static_cast<uint32_t>(needed - chain.size()), extra)) {
            out_error = "Insufficient free clusters while writing " + name;
            return false;
        }
        if (!chain.empty() && !SetFatEntry(chain.back(), extra[0])) {
            out_error = "Failed to extend cluster chain of " + name;
            return false;
        }
        chain.insert(chain.end(), extra.begin(), extra.end());
    } else if (chain.size() > needed) {
        const std::vector<uint32_t> tail(chain.begin() + static_cast<std::ptrdiff_t>(needed), chain.end());
        if (needed > 0 && !SetFatEntry(chain[needed - 1U], EndOfChainValue())) {
            out_error = "Failed to truncate cluster chain of " + name;
            return false;
        }
        if (!FreeChain(tail)) {
            out_error = "Failed to free truncated clusters of " + name;
            return false;
        }
        chain.resize(needed);
    }

    std::vector<uint8_t> buf(cluster_bytes, 0);
    for (size_t i = 0; i < chain.size(); ++i) {
        std::fill(buf.begin(), buf.end(), 0);
        const size_t off = i * cluster_bytes;
        std::memcpy(buf.data(), data.data() + off, (std::min)(cluster_bytes, data.size() - off));
        if (!WriteClusterData(chain[i], buf.data())) {
            out_error = "Disk write error while writing " + name;
            return false;
        }
    }

    uint8_t sec[kSector];
    if (!ReadSector(entry.entry_lba, sec)) {
        out_error = "Failed to read directory entry of " + name;
        return false;
    }
    uint8_t* e = sec + entry.entry_offset;
    const uint32_t first = chain.empty() ? 0 : chain[0];
    if (m_fs_type == FilesystemType::FAT32) {
        WriteLe16(e + 20, static_cast<uint16_t>((first >> 16) & 0xFFFFU));
    }
    WriteLe16(e + 26, static_cast<uint16_t>(first & 0xFFFFU));
    WriteLe32(e + 28, static_cast<uint32_t>(data.size()));
    if (!StageSector(entry.entry_lba, sec)) {
        out_error = "Failed to stage directory entry of " + name;
        return false;
    }
    return true;
}

bool KioskFatVolume::StageFsInfoUpdate() {
    if (m_fs_type != FilesystemType::FAT32 || m_fsinfo_sector == 0) return true;
    const uint64_t lba = static_cast<uint64_t>(m_part_lba) + m_fsinfo_sector;
    uint8_t fsi[kSector];
    if (!ReadSector(lba, fsi)) return true; // Optional structure; guests recompute when absent
    if (ReadLe32(fsi) != 0x41615252U || ReadLe32(fsi + 484) != 0x61417272U) return true;

    const uint32_t free_count = ReadLe32(fsi + 488);
    if (free_count != 0xFFFFFFFFU) {
        int64_t updated = static_cast<int64_t>(free_count) + m_free_cluster_delta;
        if (updated < 0 || updated > static_cast<int64_t>(m_cluster_count)) {
            updated = 0xFFFFFFFFLL; // Inconsistent hint: mark unknown so the guest recounts
        }
        WriteLe32(fsi + 488, static_cast<uint32_t>(updated));
    }
    WriteLe32(fsi + 492, m_alloc_hint);
    return StageSector(lba, fsi);
}

bool KioskFatVolume::Commit(std::string* out_error) {
    if (!IsWritable()) {
        if (out_error) *out_error = "Volume is not writable";
        return false;
    }
    if (m_dirty.empty() && m_fresh_clusters.empty() && m_freed_clusters.empty() && !m_poisoned) return true;
    return PrepareCommit(std::string(), out_error) && FinalizeCommit(out_error);
}

void KioskFatVolume::UnmountAfterFailedCommit() {
    // The device has rolled back (or left its journal for recovery). The staged state no
    // longer matches the disk, so this volume must not be used again.
    m_commit_prepared = false;
    m_device->AbandonAfterFailedCommit();
    DiscardChanges();
    m_mounted = false;
    m_writable = false;
}

bool KioskFatVolume::PrepareCommit(const std::string& owner_tag, std::string* out_error) {
    if (!IsWritable()) {
        if (out_error) *out_error = "Volume is not writable";
        return false;
    }
    if (m_commit_prepared) {
        if (out_error) *out_error = "A commit is already prepared on this volume";
        return false;
    }
    if (m_poisoned) {
        if (out_error) *out_error = "A FAT update failed earlier in this transaction; discard and retry";
        return false;
    }
    if (!StageFsInfoUpdate() || !m_device->PrepareSectorsAtomically(m_dirty, owner_tag)) {
        if (out_error) *out_error = "Failed to commit FAT changes to disk image";
        UnmountAfterFailedCommit();
        return false;
    }
    m_commit_prepared = true;
    return true;
}

bool KioskFatVolume::FinalizeCommit(std::string* out_error) {
    if (!m_commit_prepared) {
        if (out_error) *out_error = "No prepared commit to finalize";
        return false;
    }
    m_commit_prepared = false;
    if (!m_device->FinalizePrepared()) {
        if (out_error) *out_error = "Failed to commit FAT changes to disk image";
        UnmountAfterFailedCommit();
        return false;
    }
    m_dirty.clear();
    m_fat_cache.clear();
    m_fresh_clusters.clear();
    m_freed_clusters.clear();
    m_free_cluster_delta = 0;
    return true;
}

void KioskFatVolume::AbandonPreparedCommit() {
    if (!m_commit_prepared) return;
    LOG_MSG("KIOSK: Prepared FAT commit left for journal recovery (its owner's outcome is unknown)");
    UnmountAfterFailedCommit(); // Closes the device; its valid journal stays on disk
}

bool KioskFatVolume::AbortPreparedCommit() {
    if (!m_commit_prepared) return true;
    m_commit_prepared = false;
    const bool rolled_back = m_device->AbortPrepared();
    UnmountAfterFailedCommit();
    return rolled_back;
}

#endif // defined(C_KIOSK)
