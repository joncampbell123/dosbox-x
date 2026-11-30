#include "config.h"

#if defined(C_KIOSK)

// Stage 2: optical and floppy media normalization (ISO labels, CUE sheets, media pool).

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

std::string DetectFloppyMediaType(uint64_t file_size) {
    if (file_size == 368640ULL)  return "FLOPPY_525_360K";
    if (file_size == 737280ULL)  return "FLOPPY_35_720K";
    if (file_size == 1228800ULL) return "FLOPPY_525_1200K";
    if (file_size == 1474560ULL) return "FLOPPY_35_1440K";
    if (file_size == 2949120ULL) return "FLOPPY_35_2880K";
    return "";
}

bool IsAudioTrackExt(const std::string& path) {
    return EndsWithLower(path, ".ogg") ||
           EndsWithLower(path, ".mp3") ||
           EndsWithLower(path, ".wav") ||
           EndsWithLower(path, ".flac");
}

// Parses a trimmed CUE line of the form FILE "<path>" <TYPE> or FILE <path> <TYPE>. The quoted
// form may omit the type (BINARY is assumed); the unquoted form needs it. False when the line
// is not a FILE directive or has no operand.
bool ParseCueFileDirective(const std::string& trimmed, std::string& out_ref, std::string& out_type) {
    out_ref.clear();
    out_type.clear();
    if (!StartsWithLower(trimmed, "file ")) return false;
    size_t first_q = trimmed.find('"');
    if (first_q != std::string::npos) {
        size_t second_q = trimmed.find('"', first_q + 1);
        if (second_q != std::string::npos) {
            out_ref = trimmed.substr(first_q + 1, second_q - first_q - 1);
            out_type = Trim(trimmed.substr(second_q + 1));
        }
    } else {
        std::vector<std::string> toks = ConfTranslator::TokenizeCommandLine(trimmed);
        if (toks.size() >= 3) {
            out_ref = toks[1];
            out_type = toks[2];
        }
    }
    if (out_ref.empty()) return false;
    if (out_type.empty()) out_type = "BINARY";
    return true;
}

// Removes what one media-normalization attempt created (files, then directories it made).
void RemoveCreatedMedia(const std::vector<std::string>& created) {
    for (size_t i = created.size(); i-- > 0;) {
        RemoveTreeRecursive(created[i]);
    }
}

} // anonymous namespace

std::string ArchiveImporter::ExtractIso9660VolumeLabel(const std::string& image_path) {
#if defined(_WIN32)
    FILE* f = _wfopen(Utf8ToWide(image_path).c_str(), L"rb");
#else
    FILE* f = std::fopen(image_path.c_str(), "rb");
#endif
    if (!f) return "";

    // Check 2048-byte cooked ISO (0x8000) and 2352-byte raw MODE1/2352 BIN (16 * 2352 + 16 = 0x9310)
    const int64_t offsets[2] = {0x8000LL, 0x9310LL};
    uint8_t pvd[80];
    std::string label;
    for (int i = 0; i < 2; ++i) {
#if defined(_WIN32)
        if (_fseeki64(f, offsets[i], SEEK_SET) != 0) continue;
#else
        if (fseeko(f, static_cast<off_t>(offsets[i]), SEEK_SET) != 0) continue;
#endif
        if (std::fread(pvd, 1, sizeof(pvd), f) == sizeof(pvd)) {
            if (pvd[0] == 0x01 && std::memcmp(pvd + 1, "CD001", 5) == 0) {
                std::string raw(reinterpret_cast<const char*>(pvd + 40), 32);
                label = Trim(raw);
                break;
            }
        }
    }
    std::fclose(f);
    return label;
}

bool ArchiveImporter::SanitizeCueSheet(
    const std::string& cue_content,
    const std::string& source_cue_dir,
    const std::string& dest_bin_basename,
    const std::string& audio_subdir_name,
    const std::string& dest_audio_dir,
    std::string& out_rewritten_cue,
    bool& out_has_redbook_audio,
    std::string& out_error,
    const std::string& sandbox_root,
    const std::string& dest_bin_dir,
    std::vector<std::string>* out_copied_source_bins,
    const std::string& fallback_primary_bin,
    std::vector<std::string>* out_created_files
) {
    out_rewritten_cue.clear();
    out_has_redbook_audio = false;
    out_error.clear();
    if (out_copied_source_bins) out_copied_source_bins->clear();

    const std::string contain_root = sandbox_root.empty() ? source_cue_dir : sandbox_root;
    std::map<std::string, std::string> bin_src_to_dest_base;
    std::map<std::string, std::string> audio_src_to_dest_name;
    std::set<std::string> used_audio_names;
    int bin_track_idx = 0;

    std::istringstream iss(cue_content);
    std::ostringstream oss;
    std::string raw_line;
    bool saw_file = false;

    while (std::getline(iss, raw_line)) {
        std::string trimmed = Trim(raw_line);
        if (trimmed.empty()) {
            oss << "\n";
            continue;
        }

        std::string upper = ToUpperAscii(trimmed);
        if (upper.find("TRACK ") == 0 && upper.find(" AUDIO") != std::string::npos) {
            out_has_redbook_audio = true;
            oss << raw_line << "\n";
            continue;
        }

        if (StartsWithLower(trimmed, "file ")) {
            saw_file = true;
            std::string ref_path;
            std::string file_type;
            if (!ParseCueFileDirective(trimmed, ref_path, file_type)) {
                oss << trimmed << "\n";
                continue;
            }

            if (IsAudioTrackExt(ref_path) || ToUpperAscii(file_type) == "MP3" || ToUpperAscii(file_type) == "WAVE" || ToUpperAscii(file_type) == "OGG") {
                std::string resolved = FindFileCaseInsensitive(source_cue_dir, ref_path, contain_root);
                if (resolved.empty()) {
                    resolved = FindFileCaseInsensitive(source_cue_dir, BasenameOf(ref_path), contain_root);
                }
                if (resolved.empty() && contain_root != source_cue_dir) {
                    resolved = FindFileCaseInsensitive(contain_root, BasenameOf(ref_path), contain_root);
                }
                if (resolved.empty()) {
                    out_error = "CUE references missing audio track: " + ref_path;
                    return false;
                }
                std::string audio_key = ToLowerAscii(NormalizeSlashes(resolved));
                std::string lower_audio;
                auto ait = audio_src_to_dest_name.find(audio_key);
                if (ait != audio_src_to_dest_name.end()) {
                    lower_audio = ait->second;
                } else {
                    std::string base_lower = ToLowerAscii(BasenameOf(resolved));
                    lower_audio = base_lower;
                    if (used_audio_names.count(lower_audio) > 0) {
                        std::string stem = StemOf(base_lower);
                        size_t dot = base_lower.find_last_of('.');
                        std::string ext = (dot == std::string::npos) ? "" : base_lower.substr(dot);
                        for (int dup = 2; dup <= 999; ++dup) {
                            std::string cand = stem + "_" + std::to_string(dup) + ext;
                            if (used_audio_names.count(cand) == 0) {
                                lower_audio = cand;
                                break;
                            }
                        }
                    }
                    used_audio_names.insert(lower_audio);
                    audio_src_to_dest_name[audio_key] = lower_audio;
                    if (!dest_audio_dir.empty()) {
                        if (out_created_files && !IsDirectory(dest_audio_dir)) {
                            if (MakeDirRecursive(dest_audio_dir)) out_created_files->push_back(dest_audio_dir);
                        } else {
                            MakeDirRecursive(dest_audio_dir);
                        }
                        const std::string dest_audio_file = JoinPath(dest_audio_dir, lower_audio);
                        if (out_created_files) out_created_files->push_back(dest_audio_file);
                        if (!CopyFileStream(resolved, dest_audio_file)) {
                            out_error = "Failed to copy audio track to media pool: " + resolved;
                            return false;
                        }
                    }
                }
                std::string cue_rel = audio_subdir_name.empty()
                                        ? lower_audio
                                        : (audio_subdir_name + "/" + lower_audio);
                oss << "FILE \"" << cue_rel << "\" " << file_type << "\n";
            } else {
                // Binary track: preserve every distinct binary file referenced in multi-BIN CUE sheets
                std::string resolved_bin = FindFileCaseInsensitive(source_cue_dir, ref_path, contain_root);
                if (resolved_bin.empty()) {
                    resolved_bin = FindFileCaseInsensitive(contain_root, BasenameOf(ref_path), contain_root);
                }
                if (resolved_bin.empty() && bin_track_idx == 0 && !fallback_primary_bin.empty()) {
                    resolved_bin = fallback_primary_bin;
                }
                std::string key = resolved_bin.empty() ? ToLowerAscii(ref_path) : ToLowerAscii(NormalizeSlashes(resolved_bin));
                std::string out_bin_name;
                auto bit = bin_src_to_dest_base.find(key);
                if (bit != bin_src_to_dest_base.end()) {
                    out_bin_name = bit->second;
                } else {
                    ++bin_track_idx;
                    if (bin_track_idx == 1) {
                        out_bin_name = ToLowerAscii(dest_bin_basename);
                    } else {
                        std::string stem = StemOf(dest_bin_basename);
                        out_bin_name = ToLowerAscii(stem + "_t" + std::to_string(bin_track_idx) + ".bin");
                    }
                    bin_src_to_dest_base[key] = out_bin_name;

                    if (!dest_bin_dir.empty()) {
                        if (resolved_bin.empty()) {
                            out_error = "CUE references missing binary track: " + ref_path;
                            return false;
                        }
                        const std::string dest_bin_file = JoinPath(dest_bin_dir, out_bin_name);
                        if (out_created_files) out_created_files->push_back(dest_bin_file);
                        if (!CopyFileStream(resolved_bin, dest_bin_file)) {
                            out_error = "Failed to copy CD binary track to media pool: " + resolved_bin;
                            return false;
                        }
                        if (out_copied_source_bins) {
                            out_copied_source_bins->push_back(resolved_bin);
                        }
                    }
                }
                oss << "FILE \"" << out_bin_name << "\" " << file_type << "\n";
            }
        } else {
            oss << trimmed << "\n";
        }
    }

    if (!saw_file) {
        out_error = "CUE/INST sheet contains no FILE directives";
        return false;
    }

    out_rewritten_cue = oss.str();
    return true;
}

bool ArchiveImporter::NormalizeMediaInSandbox(
    const std::string& sandbox_dir,
    const std::string& item_slug,
    const std::string& media_pool_dir,
    std::vector<NormalizedMediaEntry>& out_entries,
    std::string& out_error,
    std::vector<std::string>* out_created_files
) {
    out_entries.clear();
    out_error.clear();
    MakeDirRecursive(media_pool_dir);

    // Everything this attempt writes into media_pool. On failure it is all removed again (the
    // sandbox sources are never touched); on success the caller takes ownership of the list.
    std::vector<std::string> created;
    auto fail = [&](const std::string& message) {
        RemoveCreatedMedia(created);
        out_entries.clear();
        out_error = message;
        return false;
    };

    std::vector<std::string> all_files;
    WalkFilesRecursive(sandbox_dir, all_files);
    std::sort(all_files.begin(), all_files.end());

    std::set<std::string> consumed_files;
    std::vector<std::string> deferred_delete_files;
    int cd_index = 0;
    int floppy_index = 0;

    // Pass 1: Process .inst / .ins / .cue sheets (paired with .gog / .bin)
    for (size_t i = 0; i < all_files.size(); ++i) {
        const std::string& cue_path = all_files[i];
        if (!EndsWithLower(cue_path, ".inst") && !EndsWithLower(cue_path, ".ins") && !EndsWithLower(cue_path, ".cue")) {
            continue;
        }
        std::vector<uint8_t> cue_bytes;
        if (!ReadFileToBytes(cue_path, cue_bytes, 1024U * 1024U)) continue;
        std::string cue_text(reinterpret_cast<const char*>(cue_bytes.data()), cue_bytes.size());
        if (ToUpperAscii(cue_text).find("FILE ") == std::string::npos) continue;

        // Locate primary binary image referenced by first FILE ... BINARY line
        std::string src_cue_dir = DirnameOf(cue_path);
        std::string bin_src_path;
        std::istringstream iss(cue_text);
        std::string line;
        while (std::getline(iss, line)) {
            std::string ref, type;
            if (ParseCueFileDirective(Trim(line), ref, type) && ToUpperAscii(type) == "BINARY") {
                bin_src_path = FindFileCaseInsensitive(src_cue_dir, ref, sandbox_dir);
                if (bin_src_path.empty()) {
                    bin_src_path = FindFileCaseInsensitive(sandbox_dir, BasenameOf(ref), sandbox_dir);
                }
                break;
            }
        }
        if (bin_src_path.empty()) {
            // Fallback: same stem with .gog or .bin
            std::string stem = StemOf(cue_path);
            bin_src_path = FindFileCaseInsensitive(src_cue_dir, stem + ".gog", sandbox_dir);
            if (bin_src_path.empty()) bin_src_path = FindFileCaseInsensitive(src_cue_dir, stem + ".bin", sandbox_dir);
        }
        if (bin_src_path.empty()) continue;

        ++cd_index;
        std::string disc_stem = item_slug + "_cd" + std::to_string(cd_index);
        // Avoid overwriting existing media_pool files across sequels or re-imports
        // A stem is free only when none of the names a CUE disc can write exist (sheet, primary
        // BIN, extra BIN tracks, audio dir), so a retry never adopts another attempt's leftovers
        auto stem_in_use = [&](const std::string& stem) {
            return PathExists(JoinPath(media_pool_dir, stem + ".cue")) ||
                   PathExists(JoinPath(media_pool_dir, stem + ".bin")) ||
                   PathExists(JoinPath(media_pool_dir, stem + "_t2.bin")) ||
                   PathExists(JoinPath(media_pool_dir, stem + "_audio"));
        };
        if (stem_in_use(disc_stem)) {
            bool allocated = false;
            for (int dup = 2; dup <= 999; ++dup) {
                std::string cand = item_slug + "_" + std::to_string(dup) + "_cd" + std::to_string(cd_index);
                if (!stem_in_use(cand)) {
                    disc_stem = cand;
                    allocated = true;
                    break;
                }
            }
            if (!allocated) {
                return fail("Could not allocate a unique media_pool path for CD image: " + cue_path);
            }
        }
        std::string bin_base = disc_stem + ".bin";
        std::string cue_base = disc_stem + ".cue";
        std::string audio_subdir = disc_stem + "_audio";
        std::string dest_bin = JoinPath(media_pool_dir, bin_base);
        std::string dest_cue = JoinPath(media_pool_dir, cue_base);
        std::string dest_audio = JoinPath(media_pool_dir, audio_subdir);

        std::string rewritten_cue;
        bool has_redbook = false;
        std::string cue_err;
        std::vector<std::string> copied_bins;
        if (!SanitizeCueSheet(cue_text, src_cue_dir, bin_base, audio_subdir, dest_audio,
                              rewritten_cue, has_redbook, cue_err,
                              sandbox_dir, media_pool_dir, &copied_bins, bin_src_path, &created)) {
            return fail(cue_err);
        }
        // Fallback if CUE referenced a missing stem but we located bin_src_path via stem fallback
        if (copied_bins.empty()) {
            if (!CopyFileStream(bin_src_path, dest_bin)) {
                created.push_back(dest_bin); // May be partially written
                return fail("Failed to copy CD image to media pool: " + bin_src_path);
            }
            created.push_back(dest_bin);
            copied_bins.push_back(bin_src_path);
        }
        created.push_back(dest_cue);
        if (!WriteBytesToFile(dest_cue, reinterpret_cast<const uint8_t*>(rewritten_cue.data()), rewritten_cue.size())) {
            return fail("Failed to write normalized CUE sheet: " + dest_cue);
        }

        consumed_files.insert(ToLowerAscii(NormalizeSlashes(cue_path)));
        deferred_delete_files.push_back(cue_path);
        for (size_t cb = 0; cb < copied_bins.size(); ++cb) {
            consumed_files.insert(ToLowerAscii(NormalizeSlashes(copied_bins[cb])));
            deferred_delete_files.push_back(copied_bins[cb]);
        }

        NormalizedMediaEntry entry;
        entry.original_rel_path = NormalizeSlashes(cue_path);
        entry.normalized_pool_path = dest_cue;
        entry.media_type = "CDROM_CUE";
        entry.volume_label = ExtractIso9660VolumeLabel(dest_bin);
        entry.has_redbook_audio = has_redbook;
        entry.media_pool_id = GenerateUniqueId("media", dest_cue);
        out_entries.push_back(entry);
    }

    // Delete consumed CUE/BIN files only after all CUE sheets are rewritten (handles shared BIN tracks)
    for (size_t d = 0; d < deferred_delete_files.size(); ++d) {
        RemoveFileQuiet(deferred_delete_files[d]);
    }

    // Pass 2: Standalone .gog / .iso images and floppy .img / .ima / .vfd images
    for (size_t i = 0; i < all_files.size(); ++i) {
        const std::string& fp = all_files[i];
        std::string norm_low = ToLowerAscii(NormalizeSlashes(fp));
        if (consumed_files.count(norm_low) > 0 || !PathExists(fp)) continue;

        if (EndsWithLower(fp, ".gog") || EndsWithLower(fp, ".iso")) {
            std::string vol = ExtractIso9660VolumeLabel(fp);
            // For .gog, require valid ISO9660 PVD magic (2048-byte cooked or 2352-byte MODE1 raw)
            if (EndsWithLower(fp, ".gog") && vol.empty()) {
                bool is_iso = false;
#if defined(_WIN32)
                FILE* f = _wfopen(Utf8ToWide(fp).c_str(), L"rb");
#else
                FILE* f = std::fopen(fp.c_str(), "rb");
#endif
                if (f) {
                    const int64_t iso_offsets[2] = {0x8000LL, 0x9310LL};
                    uint8_t sig[6];
                    for (int oi = 0; oi < 2; ++oi) {
#if defined(_WIN32)
                        if (_fseeki64(f, iso_offsets[oi], SEEK_SET) == 0 && std::fread(sig, 1, 6, f) == 6 &&
                            sig[0] == 0x01 && std::memcmp(sig + 1, "CD001", 5) == 0) {
                            is_iso = true;
                            break;
                        }
#else
                        if (fseeko(f, static_cast<off_t>(iso_offsets[oi]), SEEK_SET) == 0 && std::fread(sig, 1, 6, f) == 6 &&
                            sig[0] == 0x01 && std::memcmp(sig + 1, "CD001", 5) == 0) {
                            is_iso = true;
                            break;
                        }
#endif
                    }
                    std::fclose(f);
                }
                if (!is_iso) continue;
            }

            ++cd_index;
            std::string iso_base = item_slug + "_cd" + std::to_string(cd_index) + ".iso";
            if (PathExists(JoinPath(media_pool_dir, iso_base))) {
                bool allocated = false;
                for (int dup = 2; dup <= 999; ++dup) {
                    std::string cand = item_slug + "_" + std::to_string(dup) + "_cd" + std::to_string(cd_index) + ".iso";
                    if (!PathExists(JoinPath(media_pool_dir, cand))) {
                        iso_base = cand;
                        allocated = true;
                        break;
                    }
                }
                if (!allocated) {
                    return fail("Could not allocate a unique media_pool path for ISO image: " + fp);
                }
            }
            std::string dest_iso = JoinPath(media_pool_dir, iso_base);
            created.push_back(dest_iso);
            if (!CopyFileStream(fp, dest_iso)) {
                return fail("Failed to copy ISO image to media pool: " + fp);
            }
            RemoveFileQuiet(fp);

            NormalizedMediaEntry entry;
            entry.original_rel_path = NormalizeSlashes(fp);
            entry.normalized_pool_path = dest_iso;
            entry.media_type = "CDROM_ISO";
            entry.volume_label = vol;
            entry.has_redbook_audio = false;
            entry.media_pool_id = GenerateUniqueId("media", dest_iso);
            out_entries.push_back(entry);
        } else if (EndsWithLower(fp, ".img") || EndsWithLower(fp, ".ima") || EndsWithLower(fp, ".vfd")) {
            std::string flp_type = DetectFloppyMediaType(GetFileSizeBytes(fp));
            if (flp_type.empty()) continue;

            ++floppy_index;
            std::string flp_base = item_slug + "_disk" + std::to_string(floppy_index) + ".img";
            if (PathExists(JoinPath(media_pool_dir, flp_base))) {
                bool allocated = false;
                for (int dup = 2; dup <= 999; ++dup) {
                    std::string cand = item_slug + "_" + std::to_string(dup) + "_disk" + std::to_string(floppy_index) + ".img";
                    if (!PathExists(JoinPath(media_pool_dir, cand))) {
                        flp_base = cand;
                        allocated = true;
                        break;
                    }
                }
                if (!allocated) {
                    return fail("Could not allocate a unique media_pool path for floppy image: " + fp);
                }
            }
            std::string dest_flp = JoinPath(media_pool_dir, flp_base);
            created.push_back(dest_flp);
            if (!CopyFileStream(fp, dest_flp)) {
                return fail("Failed to copy floppy image to media pool: " + fp);
            }
            RemoveFileQuiet(fp);

            NormalizedMediaEntry entry;
            entry.original_rel_path = NormalizeSlashes(fp);
            entry.normalized_pool_path = dest_flp;
            entry.media_type = flp_type;
            entry.has_redbook_audio = false;
            entry.media_pool_id = GenerateUniqueId("media", dest_flp);
            out_entries.push_back(entry);
        }
    }

    if (out_created_files) {
        out_created_files->insert(out_created_files->end(), created.begin(), created.end());
    }
    return true;
}

#endif // defined(C_KIOSK)
