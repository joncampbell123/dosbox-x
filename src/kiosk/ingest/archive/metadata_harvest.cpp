#include "config.h"

#if defined(C_KIOSK)

// Stage 1B/1C: GOG metadata harvesting and wrapper cruft sanitization.

#include "../archive_importer.h"
#include "import_util.h"
#include "json_fields.h"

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

bool ArchiveImporter::ParseGogInfoJson(const std::string& json_text, IngestMetadata& out_meta) {
    if (json_text.empty()) return false;

    std::string name, dev, rel_date, game_id;
    bool found_any = false;
    if (ExtractJsonStringField(json_text, "name", name) && !name.empty()) {
        out_meta.title = name;
        found_any = true;
    }
    if (ExtractJsonStringField(json_text, "gameId", game_id) && !game_id.empty()) {
        out_meta.gog_game_id = game_id;
        found_any = true;
    }
    if (ExtractJsonStringField(json_text, "developer", dev) && !dev.empty()) {
        out_meta.developer = dev;
    }
    if (ExtractJsonStringField(json_text, "releaseDate", rel_date) && rel_date.size() >= 4) {
        int yr = std::atoi(rel_date.substr(0, 4).c_str());
        if (yr >= 1975 && yr <= 2030) out_meta.release_year = yr;
    }

    // Parse playTasks array for primary game task
    size_t pt_pos = json_text.find("\"playTasks\"");
    if (pt_pos != std::string::npos) {
        size_t arr_start = json_text.find('[', pt_pos);
        size_t arr_end = (arr_start != std::string::npos) ? json_text.find(']', arr_start) : std::string::npos;
        if (arr_start != std::string::npos && arr_end != std::string::npos) {
            std::string arr = json_text.substr(arr_start + 1, arr_end - arr_start - 1);
            size_t obj_pos = 0;
            std::string fallback_path, fallback_args;
            while ((obj_pos = arr.find('{', obj_pos)) != std::string::npos) {
                size_t obj_end = arr.find('}', obj_pos);
                if (obj_end == std::string::npos) break;
                std::string obj = arr.substr(obj_pos, obj_end - obj_pos + 1);
                obj_pos = obj_end + 1;

                std::string tpath, targs, tcat;
                bool is_primary = false;
                ExtractJsonStringField(obj, "path", tpath);
                ExtractJsonStringField(obj, "arguments", targs);
                ExtractJsonStringField(obj, "category", tcat);
                ExtractJsonBoolField(obj, "isPrimary", is_primary);

                if (is_primary && !tpath.empty()) {
                    out_meta.primary_play_task_path = tpath;
                    out_meta.primary_play_task_args = targs;
                    break;
                }
                if (fallback_path.empty() && ToLowerAscii(tcat) == "game" && !tpath.empty()) {
                    fallback_path = tpath;
                    fallback_args = targs;
                }
            }
            if (out_meta.primary_play_task_path.empty() && !fallback_path.empty()) {
                out_meta.primary_play_task_path = fallback_path;
                out_meta.primary_play_task_args = fallback_args;
            }
        }
    }

    if (found_any) {
        out_meta.source_origin = "GOG_IMPORT";
    }
    return found_any;
}

bool ArchiveImporter::HarvestMetadata(
    const std::string& sandbox_dir,
    IngestMetadata& out_meta,
    const std::string& icon_cache_dir,
    const std::string& item_id,
    std::string& out_icon_png_path
) {
    out_icon_png_path.clear();
    std::vector<std::string> files;
    WalkFilesRecursive(sandbox_dir, files);

    bool found = false;
    std::string best_ico;
    uint64_t best_ico_size = 0;
    std::string fallback_ico;
    uint64_t fallback_ico_size = 0;

    for (size_t i = 0; i < files.size(); ++i) {
        std::string base = ToLowerAscii(BasenameOf(files[i]));
        if (StartsWithLower(base, "goggame-") && EndsWithLower(base, ".info")) {
            std::vector<uint8_t> bytes;
            if (ReadFileToBytes(files[i], bytes, 1024U * 1024U)) {
                std::string text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
                if (ParseGogInfoJson(text, out_meta)) {
                    found = true;
                }
            }
        } else if (StartsWithLower(base, "goggame-") && EndsWithLower(base, ".ico")) {
            uint64_t sz = GetFileSizeBytes(files[i]);
            if (sz > best_ico_size) {
                best_ico_size = sz;
                best_ico = files[i];
            }
        } else if (EndsWithLower(base, ".ico")) {
            uint64_t sz = GetFileSizeBytes(files[i]);
            if (sz > fallback_ico_size) {
                fallback_ico_size = sz;
                fallback_ico = files[i];
            }
        } else if (base == "steam_appid.txt") {
            std::vector<uint8_t> bytes;
            if (ReadFileToBytes(files[i], bytes, 1024)) {
                std::string appid = Trim(std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
                if (!appid.empty()) {
                    out_meta.steam_appid = appid;
                    if (out_meta.source_origin != "GOG_IMPORT") {
                        out_meta.source_origin = "STEAM_IMPORT";
                    }
                    found = true;
                }
            }
        }
    }

    if (best_ico.empty()) {
        best_ico = fallback_ico;
    }
    if (!best_ico.empty()) {
        out_meta.icon_source_path = best_ico;
        if (!icon_cache_dir.empty() && !item_id.empty()) {
            MakeDirRecursive(icon_cache_dir);
            std::string png_path = JoinPath(icon_cache_dir, item_id + ".png");
            if (ExtractIcoToPng(best_ico, png_path)) {
                out_icon_png_path = png_path;
            }
        }
    }

    return found;
}

int ArchiveImporter::SanitizeWrapperCruft(const std::string& sandbox_dir) {
    static const char* kCruftDirs[] = {
        "dosbox", "__support", "__redist", "commonredist",
        "commonappdata", "directx", "_redist", "tmp"
    };
    static const char* kCruftExactFiles[] = {
        "dosbox.exe", "gogdosconfig.exe", "sdl.dll", "sdl_net.dll",
        "ddraw.dll", "unins000.exe", "unins000.dat", "galaxy.dll",
        "galaxy64.dll", "webcache.zip", "nglide_config.exe", "testapp.exe"
    };
    static const char* kCruftPrefixes[] = {
        "libogg", "libvorbis", "nglide", "3dfxspl"
    };

    int removed = 0;

    // Helper lambda via recursive walk on top-level & nested dirs
    std::vector<std::string> dir_queue;
    dir_queue.push_back(sandbox_dir);

    while (!dir_queue.empty()) {
        std::string cur = dir_queue.back();
        dir_queue.pop_back();

        std::vector<FsDirEntry> entries;
        if (!ListDirEntries(cur, entries)) continue;

        for (size_t i = 0; i < entries.size(); ++i) {
            std::string full = JoinPath(cur, entries[i].name);
            std::string low = ToLowerAscii(entries[i].name);

            if (entries[i].is_dir) {
                bool is_cruft_dir = false;
                for (size_t k = 0; k < sizeof(kCruftDirs) / sizeof(kCruftDirs[0]); ++k) {
                    if (low == kCruftDirs[k]) {
                        is_cruft_dir = true;
                        break;
                    }
                }
                if (is_cruft_dir) {
                    if (RemoveTreeRecursive(full)) ++removed;
                } else {
                    dir_queue.push_back(full);
                }
            } else {
                bool is_cruft_file = false;
                for (size_t k = 0; k < sizeof(kCruftExactFiles) / sizeof(kCruftExactFiles[0]); ++k) {
                    if (low == kCruftExactFiles[k]) {
                        is_cruft_file = true;
                        break;
                    }
                }
                if (!is_cruft_file && EndsWithLower(low, ".dll")) {
                    for (size_t k = 0; k < sizeof(kCruftPrefixes) / sizeof(kCruftPrefixes[0]); ++k) {
                        if (StartsWithLower(low, kCruftPrefixes[k])) {
                            is_cruft_file = true;
                            break;
                        }
                    }
                }
                if (is_cruft_file) {
                    if (RemoveFileQuiet(full)) ++removed;
                }
            }
        }
    }

    return removed;
}

#endif // defined(C_KIOSK)
