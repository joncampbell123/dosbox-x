#ifndef DOSBOX_KIOSK_INGEST_ARCHIVE_IMPORT_UTIL_H
#define DOSBOX_KIOSK_INGEST_ARCHIVE_IMPORT_UTIL_H

// Internal string, path and file-system helpers shared by the archive import
// stages (src/kiosk/ingest/archive/*.cpp and archive_importer.cpp). Not part of
// ArchiveImporter's public API. Paths are UTF-8 on every platform.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace kiosk_import {

std::string ToLowerAscii(const std::string& s);
std::string ToUpperAscii(const std::string& s);
std::string Trim(const std::string& s);
bool EndsWithLower(const std::string& s, const std::string& suffix);
bool StartsWithLower(const std::string& s, const std::string& prefix);
std::string NormalizeSlashes(const std::string& p);
std::string JoinPath(const std::string& a, const std::string& b);
std::string JoinNativePath(const std::string& dir, const std::string& entry_name);
std::string BasenameOf(const std::string& p);
std::string DirnameOf(const std::string& p);
std::string StemOf(const std::string& filename);
uint16_t ReadLe16(const uint8_t* p);
uint32_t ReadLe32(const uint8_t* p);
std::string GenerateUniqueId(const std::string& prefix, const std::string& seed);

#if defined(_WIN32)
std::wstring Utf8ToWide(const std::string& s);
std::string WideToUtf8(const std::wstring& w);
#endif

bool PathExists(const std::string& path);
bool IsDirectory(const std::string& path);
uint64_t GetFileSizeBytes(const std::string& path);
bool MakeDirSingle(const std::string& dir);
bool MakeDirRecursive(const std::string& path);

struct FsDirEntry {
    std::string name;
    bool is_dir = false;
};

bool ListDirEntries(const std::string& dir, std::vector<FsDirEntry>& out_entries);
void WalkFilesRecursive(const std::string& root, std::vector<std::string>& out_files, int depth = 0);
bool RemoveFileQuiet(const std::string& path);
bool RemoveTreeRecursive(const std::string& path, int depth = 0);
bool ReadFileToBytes(const std::string& path, std::vector<uint8_t>& out_data, size_t max_bytes = 64U * 1024U * 1024U);
bool ReadFilePrefixToBytes(const std::string& path, std::vector<uint8_t>& out_data, size_t max_bytes);
bool WriteBytesToFile(const std::string& path, const uint8_t* data, size_t size);
bool CopyFileStream(const std::string& src, const std::string& dst);
bool CopyDirRecursive(const std::string& src_dir, const std::string& dst_dir, bool overwrite = true, int depth = 0);
bool IsPathInsideDir(const std::string& candidate, const std::string& root_dir);

// Case-insensitive relative file resolution under base_dir, bounded inside optional sandbox_root.
std::string FindFileCaseInsensitive(
    const std::string& base_dir,
    const std::string& rel_path,
    const std::string& sandbox_root = ""
);

} // namespace kiosk_import

#endif // DOSBOX_KIOSK_INGEST_ARCHIVE_IMPORT_UTIL_H
