#include "config.h"

#if defined(C_KIOSK)

// Stage 1A: source format detection, innoextract discovery and GOG installer unpacking.

#include "../archive_importer.h"
#include "import_util.h"
#include "process_runner.h"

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

namespace {
const uint32_t kInnoInfoTimeoutMs = 30U * 1000U;           // --info reads the installer's header
const uint32_t kInnoExtractTimeoutMs = 60U * 60U * 1000U;  // Generous for a GOG DOS installer
} // anonymous namespace

std::string ArchiveImporter::FindInnoextractBinary(const std::string& override_path) {
    if (!override_path.empty() && PathExists(override_path) && !IsDirectory(override_path)) {
        return override_path;
    }

#if defined(_WIN32)
    const char* exe_name = "innoextract.exe";
    const char sep = ';';
#else
    const char* exe_name = "innoextract";
    const char sep = ':';
#endif

    const char* path_env = std::getenv("PATH");
    if (path_env && *path_env) {
        std::stringstream ss(path_env);
        std::string dir;
        while (std::getline(ss, dir, sep)) {
            if (dir.empty()) continue;
            std::string cand = JoinPath(dir, exe_name);
            if (PathExists(cand) && !IsDirectory(cand)) {
                return cand;
            }
        }
    }
    return "";
}

IngestSourceFormat ArchiveImporter::DetectSourceFormat(
    const std::string& path,
    const std::string& innoextract_override,
    const std::function<bool()>& should_cancel
) {
    if (path.empty() || !PathExists(path)) return IngestSourceFormat::UNKNOWN;
    if (IsDirectory(path)) return IngestSourceFormat::UNPACKED_DIR;

#if defined(_WIN32)
    FILE* f = _wfopen(Utf8ToWide(path).c_str(), L"rb");
#else
    FILE* f = std::fopen(path.c_str(), "rb");
#endif
    if (!f) return IngestSourceFormat::UNKNOWN;

    uint8_t magic[4] = {0, 0, 0, 0};
    size_t n = std::fread(magic, 1, 4, f);
    if (n < 2) {
        std::fclose(f);
        return IngestSourceFormat::UNKNOWN;
    }

    // PKZIP signature
    if (n >= 4 && magic[0] == 'P' && magic[1] == 'K' &&
        ((magic[2] == 0x03 && magic[3] == 0x04) || (magic[2] == 0x05 && magic[3] == 0x06))) {
        std::fclose(f);
        return IngestSourceFormat::STEAM_ZIP;
    }

    // PE executable: scan for Inno Setup signature marker
    if (magic[0] == 'M' && magic[1] == 'Z') {
        std::fseek(f, 0, SEEK_SET);
        const char* kInnoMarker = "Inno Setup Setup Data";
        const size_t marker_len = std::strlen(kInnoMarker);
        std::vector<char> chunk(262144);
        size_t scanned = 0;
        const size_t kMaxScan = 4U * 1024U * 1024U; // First 4MB covers PE + Inno header
        std::string tail_overlap;
        bool found = false;

        while (scanned < kMaxScan) {
            size_t got = std::fread(chunk.data(), 1, chunk.size(), f);
            if (got == 0) break;
            std::string hay = tail_overlap + std::string(chunk.data(), got);
            if (hay.find(kInnoMarker) != std::string::npos) {
                found = true;
                break;
            }
            if (hay.size() >= marker_len) {
                tail_overlap = hay.substr(hay.size() - marker_len);
            }
            scanned += got;
        }
        std::fclose(f);

        if (found) return IngestSourceFormat::GOG_INNOSETUP;

        // Fallback: ask innoextract --info if installed
        std::string bin = FindInnoextractBinary(innoextract_override);
        if (!bin.empty()) {
            ProcessOptions run;
            run.timeout_ms = kInnoInfoTimeoutMs;
            run.should_cancel = should_cancel;
            const ProcessResult info = RunProcessCaptured(bin, {"--info", "--", path}, run);
            if (info.status == ProcessStatus::EXITED && info.exit_code == 0) {
                return IngestSourceFormat::GOG_INNOSETUP;
            }
        }
        return IngestSourceFormat::UNKNOWN;
    }

    std::fclose(f);
    return IngestSourceFormat::UNKNOWN;
}

bool ArchiveImporter::ExtractGogInstaller(
    const std::string& exe_path,
    const std::string& dest_dir,
    const std::string& innoextract_bin,
    std::string& out_error,
    const std::function<bool()>& should_cancel
) {
    out_error.clear();
    std::string bin = FindInnoextractBinary(innoextract_bin);
    if (bin.empty()) {
        out_error = "innoextract CLI not found in PATH. Install innoextract to unpack GOG offline installers.";
        return false;
    }
    if (!MakeDirRecursive(dest_dir)) {
        out_error = "Failed to create GOG staging directory: " + dest_dir;
        return false;
    }

    std::vector<std::string> args = {
        "--extract",
        "--lowercase",
        "--gog",
        "--exclude-temp",
        "--silent",
        "--output-dir",
        dest_dir,
        "--",
        exe_path
    };
    ProcessOptions run;
    run.timeout_ms = kInnoExtractTimeoutMs;
    run.should_cancel = should_cancel;
    const ProcessResult res = RunProcessCaptured(bin, args, run);
    switch (res.status) {
    case ProcessStatus::EXITED:
        if (res.exit_code == 0) return true;
        out_error = "innoextract failed (exit " + std::to_string(res.exit_code) + "): " + Trim(res.output);
        return false;
    case ProcessStatus::CANCELLED:
        out_error = "Import cancelled while unpacking the GOG installer";
        return false;
    case ProcessStatus::TIMED_OUT:
        out_error = "innoextract timed out after " + std::to_string(kInnoExtractTimeoutMs / 60000U) +
                    " minutes unpacking the GOG installer";
        return false;
    case ProcessStatus::START_FAILED:
    default:
        out_error = "Failed to run innoextract: " + Trim(res.output);
        return false;
    }
}

#endif // defined(C_KIOSK)
