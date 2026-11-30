#include "config.h"

#if defined(C_KIOSK)

// ZIP archive extraction (stored + deflate) for Steam/plain ZIP imports.

#include "../archive_importer.h"
#include "import_util.h"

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

#include <zlib.h>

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

using namespace kiosk_import;

namespace {

bool IsSafeRelativeZipPath(const std::string& raw_path, std::string& out_norm) {
    out_norm.clear();
    if (raw_path.empty()) return false;
    if (raw_path.find('\0') != std::string::npos) return false;

    std::string p = raw_path;
    for (size_t i = 0; i < p.size(); ++i) {
        if (p[i] == '\\') p[i] = '/';
    }
    if (p[0] == '/') return false;
    if (p.size() >= 2 && std::isalpha(static_cast<unsigned char>(p[0])) && p[1] == ':') return false;

    std::vector<std::string> parts;
    std::stringstream ss(p);
    std::string seg;
    while (std::getline(ss, seg, '/')) {
        if (seg.empty()) continue;
        // Reject control characters and Win32-illegal filename characters (e.g. ':', '<', '>', '|', '?', '*')
        for (size_t c = 0; c < seg.size(); ++c) {
            unsigned char uc = static_cast<unsigned char>(seg[c]);
            if (uc < 0x20 || seg[c] == ':' || seg[c] == '<' || seg[c] == '>' ||
                seg[c] == '"' || seg[c] == '|' || seg[c] == '?' || seg[c] == '*') {
                return false;
            }
        }
        // Win32 normalizes away trailing spaces and dots (so ".. " or "..." can become "..")
        std::string win_norm = seg;
        while (!win_norm.empty() && (win_norm.back() == ' ' || win_norm.back() == '.')) {
            win_norm.pop_back();
        }
        if (seg == ".") continue;
        if (seg == ".." || win_norm.empty() || win_norm == "." || win_norm == "..") {
            return false; // Zip-Slip / Win32-normalized traversal attempt
        }
        // Also reject trailing spaces/dots on Win32-sensitive path segments
        if (seg.back() == ' ' || seg.back() == '.') {
            return false;
        }
        parts.push_back(seg);
    }
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out_norm.push_back('/');
        out_norm += parts[i];
    }
    return !out_norm.empty();
}

} // anonymous namespace

bool ArchiveImporter::ExtractZipArchive(
    const std::string& zip_path,
    const std::string& dest_dir,
    std::string& out_error
) {
    out_error.clear();
#if defined(_WIN32)
    FILE* f = _wfopen(Utf8ToWide(zip_path).c_str(), L"rb");
#else
    FILE* f = std::fopen(zip_path.c_str(), "rb");
#endif
    if (!f) {
        out_error = "Failed to open ZIP archive: " + zip_path;
        return false;
    }

#if defined(_WIN32)
    _fseeki64(f, 0, SEEK_END);
    int64_t file_size = _ftelli64(f);
#else
    fseeko(f, 0, SEEK_END);
    int64_t file_size = static_cast<int64_t>(ftello(f));
#endif
    if (file_size < 22) {
        std::fclose(f);
        out_error = "ZIP archive is too small or truncated";
        return false;
    }

    // Search last 65557 bytes for EOCD signature (0x06054b50)
    int64_t search_len = (std::min)(file_size, static_cast<int64_t>(65557));
    std::vector<uint8_t> tail(static_cast<size_t>(search_len));
#if defined(_WIN32)
    _fseeki64(f, file_size - search_len, SEEK_SET);
#else
    fseeko(f, static_cast<off_t>(file_size - search_len), SEEK_SET);
#endif
    if (std::fread(tail.data(), 1, tail.size(), f) != tail.size()) {
        std::fclose(f);
        out_error = "Failed to read ZIP End-of-Central-Directory";
        return false;
    }

    int64_t eocd_off = -1;
    for (int64_t i = search_len - 22; i >= 0; --i) {
        if (ReadLe32(tail.data() + i) == 0x06054b50U) {
            eocd_off = i;
            break;
        }
    }
    if (eocd_off < 0) {
        std::fclose(f);
        out_error = "Invalid ZIP archive: EOCD signature not found";
        return false;
    }

    const uint8_t* eocd = tail.data() + eocd_off;
    uint16_t entry_count = ReadLe16(eocd + 10);
    uint32_t cd_size = ReadLe32(eocd + 12);
    uint32_t cd_offset = ReadLe32(eocd + 16);

    if (entry_count > 50000 || static_cast<int64_t>(cd_offset) + static_cast<int64_t>(cd_size) > file_size) {
        std::fclose(f);
        out_error = "ZIP Central Directory is out of bounds or exceeds entry limit";
        return false;
    }

    // The central directory is metadata: 50000 entries of typical size fit well inside 64 MiB.
    // Reject larger spans before allocating, so a crafted EOCD cannot size the buffer to the archive.
    static const uint32_t kMaxCentralDirectoryBytes = 64U * 1024U * 1024U;
    if (cd_size > kMaxCentralDirectoryBytes) {
        std::fclose(f);
        out_error = "ZIP Central Directory exceeds the metadata size limit";
        return false;
    }

    std::vector<uint8_t> cd(cd_size);
#if defined(_WIN32)
    _fseeki64(f, static_cast<int64_t>(cd_offset), SEEK_SET);
#else
    fseeko(f, static_cast<off_t>(cd_offset), SEEK_SET);
#endif
    if (cd_size > 0 && std::fread(cd.data(), 1, cd_size, f) != cd_size) {
        std::fclose(f);
        out_error = "Failed to read ZIP Central Directory";
        return false;
    }

    struct ZipEntryMeta {
        std::string safe_path;
        bool is_dir = false;
        uint16_t method = 0;
        uint32_t crc32 = 0;
        uint32_t comp_size = 0;
        uint32_t uncomp_size = 0;
        uint32_t local_header_offset = 0;
    };

    std::vector<ZipEntryMeta> entries;
    entries.reserve(entry_count);

    size_t pos = 0;
    uint64_t total_uncomp = 0;
    bool saw_steam_backup_csd = false;
    bool saw_steam_backup_sis = false;

    for (uint16_t i = 0; i < entry_count; ++i) {
        if (pos + 46 > cd.size() || ReadLe32(cd.data() + pos) != 0x02014b50U) {
            std::fclose(f);
            out_error = "Corrupt ZIP Central Directory entry";
            return false;
        }
        uint16_t method = ReadLe16(cd.data() + pos + 10);
        uint32_t crc = ReadLe32(cd.data() + pos + 16);
        uint32_t csz = ReadLe32(cd.data() + pos + 20);
        uint32_t usz = ReadLe32(cd.data() + pos + 24);
        uint16_t nlen = ReadLe16(cd.data() + pos + 28);
        uint16_t elen = ReadLe16(cd.data() + pos + 30);
        uint16_t clen = ReadLe16(cd.data() + pos + 32);
        uint32_t lhoff = ReadLe32(cd.data() + pos + 42);

        if (pos + 46 + nlen + elen + clen > cd.size()) {
            std::fclose(f);
            out_error = "Truncated ZIP Central Directory entry";
            return false;
        }

        std::string raw_name(reinterpret_cast<const char*>(cd.data() + pos + 46), nlen);
        pos += 46 + nlen + elen + clen;

        bool is_dir = (!raw_name.empty() && (raw_name.back() == '/' || raw_name.back() == '\\'));
        std::string safe_rel;
        if (!IsSafeRelativeZipPath(raw_name, safe_rel)) {
            std::fclose(f);
            out_error = "Rejected unsafe ZIP path (Zip-Slip protection): " + raw_name;
            return false;
        }

        std::string low_base = ToLowerAscii(BasenameOf(safe_rel));
        if (low_base == "sku.sis") saw_steam_backup_sis = true;
        if (EndsWithLower(low_base, ".csd") || EndsWithLower(low_base, ".csm")) saw_steam_backup_csd = true;

        total_uncomp += usz;
        if (total_uncomp > 4ULL * 1024ULL * 1024ULL * 1024ULL) {
            std::fclose(f);
            out_error = "ZIP uncompressed size exceeds 4 GiB safety limit";
            return false;
        }

        ZipEntryMeta em;
        em.safe_path = safe_rel;
        em.is_dir = is_dir;
        em.method = method;
        em.crc32 = crc;
        em.comp_size = csz;
        em.uncomp_size = usz;
        em.local_header_offset = lhoff;
        entries.push_back(em);
    }

    if (saw_steam_backup_sis && saw_steam_backup_csd) {
        std::fclose(f);
        out_error = "Detected Steam encrypted backup format (sku.sis / .csd). "
                    "Please archive the installed steamapps/common/<Game> folder directly instead of using Steam's backup tool.";
        return false;
    }

    // Detect and strip redundant top-level wrapper folders (e.g., SteamApps/common/<Game>/ or single root folder)
    std::string strip_prefix;
    for (int pass = 0; pass < 3; ++pass) {
        std::string common_top;
        bool all_share_top = !entries.empty();
        for (size_t i = 0; i < entries.size(); ++i) {
            std::string rel = entries[i].safe_path;
            if (!strip_prefix.empty()) {
                if (rel.compare(0, strip_prefix.size(), strip_prefix) != 0) { all_share_top = false; break; }
                rel = rel.substr(strip_prefix.size());
                if (rel.empty()) continue;
            }
            size_t slash = rel.find('/');
            if (slash == std::string::npos) {
                if (!entries[i].is_dir) { all_share_top = false; break; }
                if (common_top.empty()) common_top = rel;
                else if (common_top != rel) { all_share_top = false; break; }
            } else {
                std::string top = rel.substr(0, slash);
                if (common_top.empty()) common_top = top;
                else if (common_top != top) { all_share_top = false; break; }
            }
        }
        if (all_share_top && !common_top.empty()) {
            strip_prefix += common_top + "/";
        } else {
            break;
        }
    }

    if (!MakeDirRecursive(dest_dir)) {
        std::fclose(f);
        out_error = "Failed to create extraction directory: " + dest_dir;
        return false;
    }

    // Extract each entry
    for (size_t i = 0; i < entries.size(); ++i) {
        const ZipEntryMeta& em = entries[i];
        std::string rel = em.safe_path;
        if (!strip_prefix.empty() && rel.size() >= strip_prefix.size()) {
            rel = rel.substr(strip_prefix.size());
        } else if (!strip_prefix.empty()) {
            continue;
        }
        if (rel.empty()) continue;

        std::string out_path = JoinPath(dest_dir, rel);
        if (em.is_dir) {
            if (!MakeDirRecursive(out_path)) {
                std::fclose(f);
                out_error = "Failed to create extracted directory: " + out_path;
                return false;
            }
            continue;
        }

        // Read Local File Header
        uint8_t lfh[30];
#if defined(_WIN32)
        _fseeki64(f, static_cast<int64_t>(em.local_header_offset), SEEK_SET);
#else
        fseeko(f, static_cast<off_t>(em.local_header_offset), SEEK_SET);
#endif
        if (std::fread(lfh, 1, 30, f) != 30 || ReadLe32(lfh) != 0x04034b50U) {
            std::fclose(f);
            out_error = "Invalid ZIP local file header for: " + rel;
            return false;
        }
        uint16_t lf_nlen = ReadLe16(lfh + 26);
        uint16_t lf_elen = ReadLe16(lfh + 28);
        int64_t data_offset = static_cast<int64_t>(em.local_header_offset) + 30 + lf_nlen + lf_elen;
        if (data_offset + static_cast<int64_t>(em.comp_size) > file_size) {
            std::fclose(f);
            out_error = "Truncated ZIP entry data for: " + rel;
            return false;
        }

#if defined(_WIN32)
        _fseeki64(f, data_offset, SEEK_SET);
#else
        fseeko(f, static_cast<off_t>(data_offset), SEEK_SET);
#endif

        // Stream entry directly to disk in 64KB chunks (supports 600+ MiB CD images without large RAM allocations)
        if (em.method == 0 && em.comp_size != em.uncomp_size) {
            std::fclose(f);
            out_error = "Invalid Stored ZIP entry size mismatch for: " + rel;
            return false;
        }
        if (em.method != 0 && em.method != 8) {
            std::fclose(f);
            out_error = "Unsupported ZIP compression method (" + std::to_string(em.method) + ") for: " + rel;
            return false;
        }

        MakeDirRecursive(DirnameOf(out_path));
#if defined(_WIN32)
        FILE* out_f = _wfopen(Utf8ToWide(out_path).c_str(), L"wb");
#else
        FILE* out_f = std::fopen(out_path.c_str(), "wb");
#endif
        if (!out_f) {
            std::fclose(f);
            out_error = "Failed to open extracted file for writing: " + out_path;
            return false;
        }

        uint8_t in_chunk[65536];
        uint8_t out_chunk[65536];
        uLong crc_state = ::crc32(0L, Z_NULL, 0);
        uint64_t remaining_in = em.comp_size;
        uint64_t written_total = 0;
        bool stream_ok = true;

        if (em.method == 0) {
            while (remaining_in > 0) {
                size_t to_read = static_cast<size_t>((std::min)(remaining_in, static_cast<uint64_t>(sizeof(in_chunk))));
                if (std::fread(in_chunk, 1, to_read, f) != to_read) {
                    out_error = "Failed reading stored ZIP bytes for: " + rel;
                    stream_ok = false;
                    break;
                }
                if (std::fwrite(in_chunk, 1, to_read, out_f) != to_read) {
                    out_error = "Failed writing extracted file: " + out_path;
                    stream_ok = false;
                    break;
                }
                crc_state = ::crc32(crc_state, in_chunk, static_cast<uInt>(to_read));
                remaining_in -= to_read;
                written_total += to_read;
            }
        } else {
            z_stream zs;
            std::memset(&zs, 0, sizeof(zs));
            if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
                out_error = "zlib inflateInit2 failed for: " + rel;
                stream_ok = false;
            } else {
                int zrc = Z_OK;
                while (zrc != Z_STREAM_END) {
                    if (zs.avail_in == 0 && remaining_in > 0) {
                        size_t to_read = static_cast<size_t>((std::min)(remaining_in, static_cast<uint64_t>(sizeof(in_chunk))));
                        if (std::fread(in_chunk, 1, to_read, f) != to_read) {
                            out_error = "Failed reading deflated ZIP bytes for: " + rel;
                            stream_ok = false;
                            break;
                        }
                        zs.next_in = in_chunk;
                        zs.avail_in = static_cast<uInt>(to_read);
                        remaining_in -= to_read;
                    }
                    zs.next_out = out_chunk;
                    zs.avail_out = static_cast<uInt>(sizeof(out_chunk));
                    zrc = inflate(&zs, (remaining_in == 0) ? Z_FINISH : Z_NO_FLUSH);
                    size_t produced = sizeof(out_chunk) - zs.avail_out;
                    if (produced > 0) {
                        if (written_total + produced > em.uncomp_size) {
                            out_error = "Deflated ZIP entry exceeded declared uncompressed size: " + rel;
                            stream_ok = false;
                            break;
                        }
                        if (std::fwrite(out_chunk, 1, produced, out_f) != produced) {
                            out_error = "Failed writing extracted file: " + out_path;
                            stream_ok = false;
                            break;
                        }
                        crc_state = ::crc32(crc_state, out_chunk, static_cast<uInt>(produced));
                        written_total += produced;
                    }
                    if (zrc != Z_OK && zrc != Z_STREAM_END && zrc != Z_BUF_ERROR) {
                        out_error = "zlib inflate failed for: " + rel;
                        stream_ok = false;
                        break;
                    }
                    if (zrc == Z_BUF_ERROR && remaining_in == 0 && produced == 0) {
                        out_error = "Truncated deflate stream in ZIP entry: " + rel;
                        stream_ok = false;
                        break;
                    }
                }
                inflateEnd(&zs);
            }
        }

        if (std::fclose(out_f) != 0) {
            if (stream_ok) out_error = "Failed to flush extracted file: " + out_path;
            stream_ok = false;
        }
        if (!stream_ok || written_total != em.uncomp_size || static_cast<uint32_t>(crc_state) != em.crc32) {
            RemoveFileQuiet(out_path);
            std::fclose(f);
            if (out_error.empty()) {
                out_error = (written_total != em.uncomp_size)
                                ? ("Uncompressed size mismatch in ZIP entry: " + rel)
                                : ("CRC32 mismatch in ZIP entry: " + rel);
            }
            return false;
        }
    }

    std::fclose(f);
    return true;
}

#endif // defined(C_KIOSK)
