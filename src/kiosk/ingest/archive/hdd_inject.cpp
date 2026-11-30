#include "config.h"

#if defined(C_KIOSK)

// Stage 4B: Mode B config path patching and FAT HDD image injection.

#include "../archive_importer.h"
#include "../../fs/fat_volume.h"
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

int ArchiveImporter::PatchGameConfigPaths(
    const std::string& game_root_dir,
    const std::string& guest_install_dir,
    std::string* out_error
) {
    if (out_error) out_error->clear();
    std::string target_prefix = guest_install_dir;
    for (size_t i = 0; i < target_prefix.size(); ++i) {
        if (target_prefix[i] == '/') target_prefix[i] = '\\';
    }
    if (!target_prefix.empty() && target_prefix.back() != '\\') {
        target_prefix.push_back('\\');
    }
    std::string target_upper = ToUpperAscii(target_prefix);

    std::vector<std::string> files;
    WalkFilesRecursive(game_root_dir, files);

    int patched_count = 0;
    for (size_t i = 0; i < files.size(); ++i) {
        const std::string& fp = files[i];
        if (!EndsWithLower(fp, ".ini") && !EndsWithLower(fp, ".cfg")) continue;
        uint64_t sz = GetFileSizeBytes(fp);
        if (sz == 0 || sz >= 65536ULL) continue;

        std::vector<uint8_t> bytes;
        if (!ReadFileToBytes(fp, bytes, 65536U)) continue;

        // Skip binary files containing NUL bytes
        bool is_binary = false;
        for (size_t b = 0; b < bytes.size(); ++b) {
            if (bytes[b] == 0) { is_binary = true; break; }
        }
        if (is_binary) continue;

        std::string text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        std::string out;
        out.reserve(text.size() + 64);
        bool modified = false;

        size_t pos = 0;
        while (pos < text.size()) {
            // Look for "C:\" or "c:\"
            if (pos + 2 < text.size() &&
                (text[pos] == 'C' || text[pos] == 'c') &&
                text[pos + 1] == ':' &&
                text[pos + 2] == '\\') {
                // Ensure not part of an identifier (e.g. "PC:\")
                bool boundary_ok = (pos == 0) || !std::isalnum(static_cast<unsigned char>(text[pos - 1]));
                // Avoid double-patching if already pointing to target_prefix
                bool already_patched = (pos + target_upper.size() <= text.size()) &&
                                       (ToUpperAscii(text.substr(pos, target_upper.size())) == target_upper);
                if (boundary_ok && !already_patched) {
                    out += target_prefix;
                    pos += 3;
                    modified = true;
                    continue;
                }
            }
            out.push_back(text[pos++]);
        }

        if (modified) {
            if (!WriteBytesToFile(fp, reinterpret_cast<const uint8_t*>(out.data()), out.size())) {
                if (out_error) *out_error = "Failed to write patched config file: " + fp;
                return -1;
            }
            ++patched_count;
        }
    }

    return patched_count;
}

bool ArchiveImporter::InjectDirectoryIntoFatImage(
    const std::string& hdd_img_path,
    const std::string& host_source_dir,
    const std::string& guest_dest_dir,
    bool allow_vfat_lfn,
    std::string& out_error,
    std::string* out_actual_guest_dir
) {
    out_error.clear();
    if (out_actual_guest_dir) *out_actual_guest_dir = guest_dest_dir;
    if (!IsDirectory(host_source_dir)) {
        out_error = "Source directory does not exist: " + host_source_dir;
        return false;
    }

    // 1. Collect all host files and compute total required bytes (+15% safety margin)
    std::vector<std::string> all_files;
    WalkFilesRecursive(host_source_dir, all_files);
    uint64_t total_bytes = 0;
    for (size_t i = 0; i < all_files.size(); ++i) {
        total_bytes += GetFileSizeBytes(all_files[i]);
    }
    // Add 15% safety margin + 64KB metadata overhead
    uint64_t required_bytes = total_bytes + (total_bytes * 15ULL) / 100ULL + 65536ULL;

    // Shared journaled FAT layer: nothing reaches the image unless every file is staged and
    // Commit() succeeds; any early return discards the whole injection.
    KioskFatVolume writer;
    if (!writer.OpenImageFile(hdd_img_path, /*writable=*/true, &out_error)) {
        return false;
    }
    if (writer.GetFilesystemType() == FilesystemType::FAT12) {
        out_error = "Mode B HDD injection requires a FAT16 or FAT32 partition";
        return false;
    }

    uint64_t free_bytes = writer.ComputeFreeBytes();
    if (required_bytes > free_bytes) {
        out_error = "Insufficient free space on HDD image (need " +
                    std::to_string(required_bytes / 1024ULL) + " KB including 15% safety margin, available " +
                    std::to_string(free_bytes / 1024ULL) + " KB)";
        return false;
    }

    // Honor allow_vfat_lfn on both FAT16 (Win95) and FAT32 (Win95 OSR2 / Win98)
    const bool use_lfn = allow_vfat_lfn;
    if (out_actual_guest_dir) *out_actual_guest_dir = guest_dest_dir;

    uint32_t root_dest_cluster = 0;
    if (!writer.EnsureDirectoryPath(guest_dest_dir, use_lfn, root_dest_cluster, out_error)) {
        return false;
    }

    // Cache source relative directory -> FAT cluster so every file from one long-named directory
    // lands in the same FAT subdirectory even when LFN is disabled.
    std::map<std::string, uint32_t> dir_cluster_cache;
    dir_cluster_cache[""] = root_dest_cluster;

    std::string norm_src = NormalizeSlashes(host_source_dir);
    for (size_t i = 0; i < all_files.size(); ++i) {
        std::string norm_f = NormalizeSlashes(all_files[i]);
        if (norm_f.size() <= norm_src.size() + 1) continue;
        std::string rel = norm_f.substr(norm_src.size() + 1);

        std::string rel_dir = DirnameOf(rel);
        if (rel_dir == ".") rel_dir.clear();
        std::string fname = BasenameOf(rel);
        uint32_t target_cl = root_dest_cluster;
        if (!rel_dir.empty()) {
            auto cit = dir_cluster_cache.find(rel_dir);
            if (cit != dir_cluster_cache.end()) {
                target_cl = cit->second;
            } else {
                std::stringstream ss(rel_dir);
                std::string seg;
                std::string acc_rel;
                uint32_t cur_cl = root_dest_cluster;
                while (std::getline(ss, seg, '/')) {
                    if (seg.empty() || seg == ".") continue;
                    std::string next_rel = acc_rel.empty() ? seg : (acc_rel + "/" + seg);
                    auto nit = dir_cluster_cache.find(next_rel);
                    if (nit != dir_cluster_cache.end()) {
                        cur_cl = nit->second;
                    } else {
                        uint32_t child_cl = 0;
                        if (!writer.EnsureChildDirectory(cur_cl, seg, use_lfn, child_cl, out_error)) {
                            return false;
                        }
                        cur_cl = child_cl;
                        dir_cluster_cache[next_rel] = cur_cl;
                    }
                    acc_rel = next_rel;
                }
                target_cl = cur_cl;
            }
        }

        std::vector<uint8_t> bytes;
        if (!ReadFileToBytes(all_files[i], bytes, 256U * 1024U * 1024U)) {
            out_error = "Failed to read file for HDD injection: " + all_files[i];
            return false;
        }
        if (!writer.AddFile(target_cl, fname, bytes, use_lfn, out_error)) {
            return false;
        }
    }

    return writer.Commit(&out_error);
}

#endif // defined(C_KIOSK)
