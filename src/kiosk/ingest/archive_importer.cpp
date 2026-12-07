#include "config.h"

#if defined(C_KIOSK)

#include "archive_importer.h"
#include "archive/import_util.h"
#include "image_crawler.h"
#include "../fs/fat_volume.h"
#include "signature_matcher.h"
#include "../kiosk_db.h"
#include "../kiosk_host.h"
#include "../machine/archetypes.h"
#include "logging.h"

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

// ============================================================================
// Public ArchiveImporter Implementation
// ============================================================================

std::string ArchiveImporter::MakeSlug(const std::string& raw_name, size_t max_len) {
    std::string slug;
    for (size_t i = 0; i < raw_name.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(raw_name[i]);
        if (std::isalnum(c)) {
            slug.push_back(static_cast<char>(std::tolower(c)));
            if (slug.size() >= max_len) break;
        }
    }
    if (slug.empty()) slug = "game";
    return slug;
}
IngestResult ArchiveImporter::ImportArchive(KioskDatabase& db, const IngestOptions& options) {
    IngestResult result;

    if (!db.IsOpen()) {
        result.error_message = "Catalog database is not open; cannot persist imported game";
        return result;
    }

    if (options.source_path.empty() || !PathExists(options.source_path)) {
        result.error_message = "Source archive or directory not found: " + options.source_path;
        return result;
    }

    // The same root as the catalog and EnsureDataDirectories (UTF-8 on Windows), in the
    // forward-slash form the importer stores in catalog rows
    const std::string data_root = NormalizeSlashes(options.kiosk_data_root.empty()
                                                       ? KioskHost::GetDataRootDir()
                                                       : options.kiosk_data_root);
    const std::string job_uuid = GenerateUniqueId("job", options.source_path);
    const std::string sandbox_dir = JoinPath(JoinPath(data_root, "ingest_staging"), job_uuid);
    const std::string preserved_save_dir = sandbox_dir + "_save";
    const std::string preserved_overlay_dir = sandbox_dir + "_ovl";
    const std::string media_pool_dir = JoinPath(data_root, "media_pool");
    const std::string icon_cache_dir = JoinPath(JoinPath(data_root, "cache"), "icons");
    const std::string containers_dir = JoinPath(JoinPath(data_root, "machines"), "containers");

    // Ensure sandbox & temporary overlay cleanup on every exit path
    struct SandboxGuard {
        std::string dir;
        std::string save_dir;
        std::string ovl_dir;
        ~SandboxGuard() {
            if (!ovl_dir.empty()) RemoveTreeRecursive(ovl_dir);
            if (!save_dir.empty()) RemoveTreeRecursive(save_dir);
            if (!dir.empty()) RemoveTreeRecursive(dir);
        }
    } sandbox_guard{sandbox_dir, preserved_save_dir, preserved_overlay_dir};

    // Stage 4 can do work that is not undone if publication then fails (Mode B writes into the
    // guest disk). Refuse a catalog that would refuse the publication before any of it, and,
    // for Mode B, one that is a temporary in-memory fallback (the game would be on the disk but
    // its catalog entry gone at exit).
    if (!db.IsWritable()) {
        result.error_message = "catalog.db is read-only or not open; nothing was imported";
        return result;
    }
    if (options.deploy_mode != IngestDeployMode::APPLIANCE_CONTAINER && db.IsFallbackInMemory()) {
        result.error_message = std::string("catalog.db could not be used (") +
                               KioskDatabase::DescribeFallback(db.GetFallbackReason()) +
                               "); a disk import would not be kept, so nothing was imported";
        return result;
    }
    if (options.deploy_mode != IngestDeployMode::APPLIANCE_CONTAINER && db.GetCatalogId().empty()) {
        // Its journal must name this catalog, or a crash mid-import could never be settled
        result.error_message = "catalog.db has no catalog id; a disk import could not be recovered, so nothing was imported";
        return result;
    }

    // --- Stage 1A: Detect & Unpack ---
    IngestSourceFormat fmt = DetectSourceFormat(options.source_path, options.innoextract_binary, options.should_cancel);
    if (fmt == IngestSourceFormat::UNKNOWN && options.should_cancel && options.should_cancel()) {
        result.error_message = "Import cancelled while detecting the archive format";
        return result;
    }
    if (fmt == IngestSourceFormat::UNKNOWN) {
        result.error_message = "Unsupported archive format (expected GOG Inno Setup .exe, Steam .zip, or unpacked folder): " + options.source_path;
        return result;
    }

    if (fmt == IngestSourceFormat::GOG_INNOSETUP) {
        if (!ExtractGogInstaller(options.source_path, sandbox_dir, options.innoextract_binary, result.error_message,
                                 options.should_cancel)) {
            return result;
        }
    } else if (fmt == IngestSourceFormat::STEAM_ZIP) {
        if (!ExtractZipArchive(options.source_path, sandbox_dir, result.error_message)) {
            return result;
        }
    } else {
        if (!CopyDirRecursive(options.source_path, sandbox_dir)) {
            result.error_message = "Failed to stage unpacked directory: " + options.source_path;
            return result;
        }
    }

    const std::string item_id = GenerateUniqueId("item", options.source_path);

    // --- Stage 1B: Harvest Metadata, Icons & .conf files BEFORE Sanitization ---
    IngestMetadata meta;
    meta.source_origin = (fmt == IngestSourceFormat::GOG_INNOSETUP) ? "GOG_IMPORT" : "STEAM_IMPORT";
    std::string icon_png_path;
    HarvestMetadata(sandbox_dir, meta, icon_cache_dir, item_id, icon_png_path);

    if (meta.title.empty()) {
        meta.title = SignatureMatcher::PrettifyTitle(StemOf(options.source_path));
    }
    const std::string item_slug = MakeSlug(meta.title, 8);

    // Collect DOSBox configuration files (dosbox*.conf, including __support/app/dosbox*.conf)
    std::vector<std::string> all_sandbox_files;
    WalkFilesRecursive(sandbox_dir, all_sandbox_files);
    std::vector<std::string> conf_files;
    for (size_t i = 0; i < all_sandbox_files.size(); ++i) {
        std::string base = ToLowerAscii(BasenameOf(all_sandbox_files[i]));
        if (StartsWithLower(base, "dosbox") && EndsWithLower(base, ".conf") && !ConfTranslator::IsSecondaryProfileConf(base)) {
            conf_files.push_back(all_sandbox_files[i]);
        }
    }

    ConfTranslationResult conf_res;
    bool has_conf = ConfTranslator::ParseAndMergeConfFiles(conf_files, conf_res);

    // Preserve __support/save/ (non-overwriting) and explicit -t overlay dirs (overlay precedence) before sanitizer deletes __support/
    std::string support_save_dir = JoinPath(JoinPath(sandbox_dir, "__support"), "save");
    if (IsDirectory(support_save_dir)) {
        if (!CopyDirRecursive(support_save_dir, preserved_save_dir)) {
            result.error_message = "Failed to preserve __support/save data before sanitization";
            return result;
        }
    }
    for (size_t i = 0; i < conf_res.overlay_dirs.size(); ++i) {
        if (IsPathInsideDir(conf_res.overlay_dirs[i], sandbox_dir) && IsDirectory(conf_res.overlay_dirs[i])) {
            if (!CopyDirRecursive(conf_res.overlay_dirs[i], preserved_overlay_dir, true)) {
                result.error_message = "Failed to preserve overlay directory: " + conf_res.overlay_dirs[i];
                return result;
            }
        }
    }

    // --- Stage 1C: Wrapper & Cruft Sanitization ---
    SanitizeWrapperCruft(sandbox_dir);

    // Determine true Game Root inside sandbox (with strict directory-boundary containment check)
    std::string game_root = sandbox_dir;
    if (has_conf && !conf_res.resolved_game_root.empty() &&
        IsPathInsideDir(conf_res.resolved_game_root, sandbox_dir) &&
        IsDirectory(conf_res.resolved_game_root)) {
        game_root = conf_res.resolved_game_root;
    } else if (IsDirectory(JoinPath(sandbox_dir, "app"))) {
        // Check if actual game executables live under sandbox_dir/app
        std::vector<FsDirEntry> root_entries;
        ListDirEntries(sandbox_dir, root_entries);
        bool root_has_exe = false;
        for (size_t i = 0; i < root_entries.size(); ++i) {
            if (!root_entries[i].is_dir &&
                (EndsWithLower(root_entries[i].name, ".exe") || EndsWithLower(root_entries[i].name, ".com"))) {
                root_has_exe = true;
                break;
            }
        }
        if (!root_has_exe) {
            game_root = JoinPath(sandbox_dir, "app");
        }
    }

    // Merge __support/save (without overwriting base files) and explicit -t overlays (with overlay precedence)
    if (IsDirectory(preserved_save_dir)) {
        if (!CopyDirRecursive(preserved_save_dir, game_root, false)) {
            result.error_message = "Failed to merge preserved save files into game root";
            return result;
        }
        RemoveTreeRecursive(preserved_save_dir);
    }
    if (IsDirectory(preserved_overlay_dir)) {
        if (!CopyDirRecursive(preserved_overlay_dir, game_root, true)) {
            result.error_message = "Failed to apply overlay files into game root";
            return result;
        }
        RemoveTreeRecursive(preserved_overlay_dir);
    }

    // Remove harvested goggame-* metadata files & .conf files from game_root so they don't clutter DOS drive
    {
        std::vector<std::string> cleanup_files;
        WalkFilesRecursive(game_root, cleanup_files);
        for (size_t i = 0; i < cleanup_files.size(); ++i) {
            std::string b = ToLowerAscii(BasenameOf(cleanup_files[i]));
            if ((StartsWithLower(b, "goggame-") && (EndsWithLower(b, ".info") || EndsWithLower(b, ".ico") ||
                                                    EndsWithLower(b, ".hashdb") || EndsWithLower(b, ".script"))) ||
                (StartsWithLower(b, "dosbox") && EndsWithLower(b, ".conf"))) {
                RemoveFileQuiet(cleanup_files[i]);
            }
        }
    }

    // --- Stage 2: Optical & Floppy Media Normalizer ---
    // Until the item is published, the media files this import wrote into media_pool belong to
    // it alone: any failure below removes them again. Their catalog rows are written only with
    // the item itself (Stage 5), so the library never lists media from an unfinished import.
    // A file the catalog lists by the time of the cleanup is kept, though: something else
    // registered it meanwhile (the in-kiosk file picker can add any file to the media pool,
    // ViewCarousel::AddMediaFileToPool), and deleting it would leave that row pointing at nothing.
    struct MediaPoolGuard {
        KioskDatabase& db;
        std::vector<std::string> created_paths;
        bool committed = false;
        ~MediaPoolGuard() {
            if (committed || created_paths.empty()) return;
            // A disc is several files (a CUE, its BINs, an audio folder) and a row names only one
            // of them: if the catalog lists any created file, keep them all
            const std::vector<MediaPoolRecord> listed = db.GetAllMedia();
            for (size_t i = 0; i < created_paths.size(); ++i) {
                for (size_t m = 0; m < listed.size(); ++m) {
                    if (KioskHost::PathIsWithin(listed[m].file_path, created_paths[i])) {
                        LOG_MSG("KIOSK: Import cleanup keeps its media files: the catalog now lists '%s'",
                                listed[m].file_path.c_str());
                        return;
                    }
                }
            }
            for (size_t i = created_paths.size(); i-- > 0;) {
                RemoveTreeRecursive(created_paths[i]);
            }
        }
    } media_guard{db, {}, false};

    std::vector<NormalizedMediaEntry> norm_media;
    if (!NormalizeMediaInSandbox(sandbox_dir, item_slug, media_pool_dir, norm_media, result.error_message,
                                 &media_guard.created_paths)) {
        return result;
    }

    // The media_pool rows for the normalized media, inserted at publication
    std::vector<MediaPoolRecord> media_rows;
    for (size_t i = 0; i < norm_media.size(); ++i) {
        MediaPoolRecord mrec;
        mrec.id = norm_media[i].media_pool_id;
        mrec.file_path = norm_media[i].normalized_pool_path;
        mrec.media_type = norm_media[i].media_type;
        mrec.physical_style = StartsWithLower(norm_media[i].media_type, "cdrom") ? "JEWEL_CD" : "BEIGE_35";
        mrec.volume_label = norm_media[i].volume_label;
        mrec.label_title = meta.title;
        mrec.label_subtitle = "Disc " + std::to_string(i + 1);
        mrec.has_redbook_audio = norm_media[i].has_redbook_audio;
        // Refuse a clash with an existing row now, before Stage 4 writes anything into a guest
        // disk (Mode B is not undone if publication fails). The pool picks names by which files
        // exist, so a stale row whose file is gone can still hold this path.
        MediaPoolRecord clash;
        if (db.GetMediaByPath(mrec.file_path, clash) || db.GetMedia(mrec.id, clash)) {
            result.error_message = "Failed to register normalized media in catalog.db (already listed): " + mrec.file_path;
            return result;
        }
        media_rows.push_back(mrec);
    }


    // --- Stage 3: Inspect Payloads for Win9x PE / DOS Extenders & Score Primary Executable ---
    bool saw_win9x_pe = false;
    bool saw_dos_exec = false;
    bool has_dos_extender = false;
    std::string best_dos_exe;
    std::string best_dos_work_dir = "C:\\";
    std::string best_dos_crc;
    int best_dos_score = -100000;

    std::string best_win_exe;
    std::string best_win_work_dir = "C:\\";
    std::string best_win_crc;
    int best_win_score = -100000;

    std::vector<std::string> game_files;
    WalkFilesRecursive(game_root, game_files);
    const std::string norm_game_root = NormalizeSlashes(game_root);

    for (size_t i = 0; i < game_files.size(); ++i) {
        std::string base_upper = ToUpperAscii(BasenameOf(game_files[i]));
        if (base_upper == "DOS4GW.EXE" || base_upper == "DOS32A.EXE" || base_upper == "CWSDPMI.EXE" ||
            base_upper == "UVCONFIG.EXE" || base_upper == "UNIVBE.EXE") {
            has_dos_extender = true;
            continue;
        }
        if (EndsWithLower(base_upper, ".exe") || EndsWithLower(base_upper, ".com") || EndsWithLower(base_upper, ".bat")) {
            std::vector<uint8_t> head;
            uint64_t fsz = GetFileSizeBytes(game_files[i]);
            if (ReadFilePrefixToBytes(game_files[i], head, 262144U) && !head.empty()) {
                ExecutableFingerprint fp;
                if (SignatureMatcher::ComputeExecutableFingerprint(head.data(), head.size(), base_upper, fp, fsz)) {
                    const bool is_win_pe = (fp.format == KioskExecFormat::WIN32_PE);
                    const bool is_dos_bin = (fp.format == KioskExecFormat::DOS_MZ ||
                                             fp.format == KioskExecFormat::DOS_LE ||
                                             fp.format == KioskExecFormat::DOS_LX ||
                                             fp.format == KioskExecFormat::DOS_BW ||
                                             fp.format == KioskExecFormat::RAW_COM ||
                                             fp.format == KioskExecFormat::BATCH_SCRIPT);
                    if (is_win_pe) saw_win9x_pe = true;
                    if (is_dos_bin && !ImageCrawler::IsIgnoredUtilityBinary(base_upper)) saw_dos_exec = true;
                    if (fp.has_dos_extender_stub || fp.format == KioskExecFormat::DOS_LE || fp.format == KioskExecFormat::DOS_LX) {
                        has_dos_extender = true;
                    }

                    if (!ImageCrawler::IsIgnoredUtilityBinary(base_upper)) {
                        // Compute guest working directory relative to game_root (e.g. "C:\ATLANTIS")
                        std::string norm_f = NormalizeSlashes(game_files[i]);
                        std::string rel_dir;
                        if (norm_f.size() > norm_game_root.size() + 1) {
                            std::string rel = norm_f.substr(norm_game_root.size() + 1);
                            std::string d = DirnameOf(rel);
                            if (d != "." && !d.empty()) rel_dir = d;
                        }
                        std::string guest_dir = "C:\\";
                        if (!rel_dir.empty()) {
                            std::string dos_sub = ToUpperAscii(rel_dir);
                            for (size_t k = 0; k < dos_sub.size(); ++k) {
                                if (dos_sub[k] == '/') dos_sub[k] = '\\';
                            }
                            guest_dir += dos_sub;
                        }
                        std::string parent_name = rel_dir.empty() ? BasenameOf(norm_game_root) : BasenameOf(rel_dir);

                        SoftwareSignatureRecord sig;
                        bool has_sig = db.IsOpen() && SignatureMatcher::MatchSignature(db, base_upper, fp, sig);
                        bool is_ignore_sig = has_sig && (sig.item_type == "IGNORE_SYSTEM");
                        int score = ImageCrawler::ScoreDosCandidate(
                            base_upper, parent_name, fp, false, has_sig, is_ignore_sig);

                        // Prefer valid 8.3 DOS filenames over long Windows wrapper names (e.g. "Indiana Jones ... .exe")
                        if (base_upper.find(' ') != std::string::npos || StemOf(base_upper).size() > 8) {
                            score -= 80;
                        }
                        // Mild preference for larger main game binaries over tiny stubs
                        if (fsz >= 32768ULL) score += 20;
                        // Penalize .BAT scripts that hardcode drive switches (e.g. "d:\n cd \games\...")
                        if (fp.format == KioskExecFormat::BATCH_SCRIPT) {
                            std::string bat_text(reinterpret_cast<const char*>(head.data()), head.size());
                            std::istringstream bss(bat_text);
                            std::string bline;
                            while (std::getline(bss, bline)) {
                                std::string t = Trim(bline);
                                if (t.size() == 2 && std::isalpha(static_cast<unsigned char>(t[0])) && t[1] == ':') {
                                    score -= 120;
                                    break;
                                }
                            }
                        }

                        if (is_dos_bin) {
                            if (score > best_dos_score) {
                                best_dos_score = score;
                                best_dos_exe = base_upper;
                                best_dos_work_dir = guest_dir;
                                best_dos_crc = fp.header_crc32;
                            }
                        } else if (is_win_pe) {
                            if (score > best_win_score) {
                                best_win_score = score;
                                best_win_exe = base_upper;
                                best_win_work_dir = guest_dir;
                                best_win_crc = fp.header_crc32;
                            }
                        }
                    }
                }
            }
        }
    }

    // Only classify as Win9x PE if no real DOS game executable was found (ignores Steam Win32 launcher wrappers)
    const bool has_win9x_pe = saw_win9x_pe && !saw_dos_exec;

    std::string override_delta;
    std::string archetype_id;
    if (!options.archetype_override.empty() &&
        ArchetypeManager::GetInstance().GetArchetype(options.archetype_override) != nullptr) {
        archetype_id = options.archetype_override;
    } else {
        archetype_id = ConfTranslator::ScoreArchetype(conf_res, has_win9x_pe, has_dos_extender, override_delta);
    }
    result.archetype_id = archetype_id;

    // Resolve primary executable & working dir
    std::string guest_exe = conf_res.guest_executable;
    std::string guest_args = conf_res.guest_arguments;
    std::string guest_work_dir = conf_res.guest_working_dir.empty() ? "C:\\" : conf_res.guest_working_dir;
    std::string fallback_exe_crc = !best_dos_crc.empty() ? best_dos_crc : best_win_crc;
    if (guest_exe.empty()) {
        if (!best_dos_exe.empty()) {
            guest_exe = best_dos_exe;
            guest_work_dir = best_dos_work_dir;
        } else if (!best_win_exe.empty()) {
            if (options.deploy_mode == IngestDeployMode::APPLIANCE_CONTAINER) {
                result.error_message = "No DOS executable found (only Windows PE binaries were detected). "
                                       "Use Mode B with a Windows 9x machine for Windows games.";
                return result;
            }
            guest_exe = best_win_exe;
            guest_work_dir = best_win_work_dir;
        } else {
            result.error_message = "No launchable executable (.exe, .com, .bat) found in imported archive";
            return result;
        }
    }

    // Build ordered CaddyBindingRecords from [autoexec] imgmount directives (prefer resolved path match, then basename)
    std::vector<CaddyBindingRecord> caddy_bindings;
    std::set<std::string> bound_media_ids;
    std::map<std::string, int> drive_slot_counters;

    for (size_t m = 0; m < conf_res.media_mounts.size(); ++m) {
        const ParsedMountDirective& md = conf_res.media_mounts[m];
        std::string raw_drv(1, md.drive_letter);
        for (size_t p = 0; p < md.raw_paths.size(); ++p) {
            std::string ref_exact = (p < md.resolved_paths.size()) ? NormalizeSlashes(md.resolved_paths[p]) : "";
            std::string ref_resolved = ToLowerAscii(ref_exact);
            std::string ref_base = ToLowerAscii(BasenameOf(md.raw_paths[p]));
            int matched_idx = -1;
            // 1. Exact resolved path match (for case-sensitive POSIX hosts)
            if (!ref_exact.empty()) {
                for (size_t nm = 0; nm < norm_media.size(); ++nm) {
                    if (bound_media_ids.count(norm_media[nm].media_pool_id) > 0) continue;
                    if (norm_media[nm].original_rel_path == ref_exact) {
                        matched_idx = static_cast<int>(nm);
                        break;
                    }
                }
            }
            // 2. Case-folded resolved path match
            if (matched_idx < 0 && !ref_resolved.empty()) {
                for (size_t nm = 0; nm < norm_media.size(); ++nm) {
                    if (bound_media_ids.count(norm_media[nm].media_pool_id) > 0) continue;
                    if (ToLowerAscii(norm_media[nm].original_rel_path) == ref_resolved) {
                        matched_idx = static_cast<int>(nm);
                        break;
                    }
                }
            }
            // 3. Basename fallback
            if (matched_idx < 0) {
                for (size_t nm = 0; nm < norm_media.size(); ++nm) {
                    if (bound_media_ids.count(norm_media[nm].media_pool_id) > 0) continue;
                    if (ToLowerAscii(BasenameOf(norm_media[nm].original_rel_path)) == ref_base) {
                        matched_idx = static_cast<int>(nm);
                        break;
                    }
                }
            }
            if (matched_idx >= 0) {
                const NormalizedMediaEntry& nme = norm_media[static_cast<size_t>(matched_idx)];
                bound_media_ids.insert(nme.media_pool_id);
                // Enforce caddy_bindings CHECK (target_drive IN ('A', 'B', 'D', 'E'))
                std::string drv = raw_drv;
                if (drv != "A" && drv != "B" && drv != "D" && drv != "E") {
                    drv = StartsWithLower(nme.media_type, "cdrom") ? "D" : "A";
                }
                CaddyBindingRecord cb;
                cb.catalog_item_id = item_id;
                cb.media_id = nme.media_pool_id;
                cb.target_drive = drv;
                cb.slot_order = ++drive_slot_counters[drv];
                caddy_bindings.push_back(cb);
            }
        }
    }
    // Bind any remaining normalized media not explicitly matched by [autoexec]
    for (size_t nm = 0; nm < norm_media.size(); ++nm) {
        if (bound_media_ids.insert(norm_media[nm].media_pool_id).second) {
            std::string drv = StartsWithLower(norm_media[nm].media_type, "cdrom") ? "D" : "A";
            CaddyBindingRecord cb;
            cb.catalog_item_id = item_id;
            cb.media_id = norm_media[nm].media_pool_id;
            cb.target_drive = drv;
            cb.slot_order = ++drive_slot_counters[drv];
            caddy_bindings.push_back(cb);
        }
    }

    // --- Stage 4: Dual-Mode Target Deployment ---
    CatalogItemRecord item;
    item.id = item_id;
    item.item_type = options.item_type.empty() ? "GAME" : options.item_type;
    item.title = meta.title;
    item.developer = meta.developer;
    item.release_year = meta.release_year;
    item.source_origin = meta.source_origin;
    item.guest_executable = guest_exe;
    item.guest_arguments = guest_args;
    item.return_on_exit = true;
    item.icon_cache_path = icon_png_path;
    item.executable_crc32 = fallback_exe_crc;

    // Mode B: the guest image, held open (and exclusively locked) from the free-folder probe
    // until publication finalizes or aborts the injection. While it is held no launch, guest
    // pin, scan or journal recovery can touch the image. Declared before the Stage 5
    // transaction, so on an early return the transaction is rolled back (releasing the
    // database) before this aborts the prepared FAT commit (disk I/O).
    KioskFatVolume hdd_writer;

    if (options.deploy_mode == IngestDeployMode::APPLIANCE_CONTAINER) {
        // Mode A: Appliance Container (INTEGRATED_DOS)
        std::string container_path = JoinPath(containers_dir, item_id);
        if (!CopyDirRecursive(game_root, container_path)) {
            result.error_message = "Failed to deploy game to container directory: " + container_path;
            return result;
        }

        // The INTEGRATED_DOS machine template is found or created at publication (Stage 5)
        item.machine_id = options.target_machine_id;
        item.launch_mechanism = LaunchMechanism::INTEGRATED_AUTOEXEC;
        item.host_container_dir = container_path;
        item.guest_working_dir = guest_work_dir;
        result.deployed_path = container_path;
    } else {
        // Mode B: Guest OS Hard Disk Injection (REAL_HDD_BOOT)
        if (options.target_machine_id.empty()) {
            result.error_message = "Mode B (HDD Injection) requires a target_machine_id";
            return result;
        }
        MachineRecord target_mach;
        if (!db.IsOpen() || !db.GetMachine(options.target_machine_id, target_mach)) {
            result.error_message = "Target machine not found in catalog.db: " + options.target_machine_id;
            return result;
        }
        if (target_mach.boot_mode != BootMode::REAL_HDD_BOOT || target_mach.primary_hdd_path.empty()) {
            result.error_message = "Target machine is not a REAL_HDD_BOOT machine with a valid primary_hdd_path";
            return result;
        }

        // Select an unused sibling directory under C:\GAMES BEFORE patching configs or writing files
        std::string base_slug = ToUpperAscii(item_slug);
        std::string guest_install_dir = "C:\\GAMES\\" + base_slug;
        {
            KioskFatVolume& probe = hdd_writer;
            std::string probe_err;
            // Writable (recovery-capable) open: a retry after an interrupted write rolls the
            // image back (or forward) here instead of being refused forever. Still refused if
            // the image is busy or recovery is not possible yet.
            if (!probe.OpenImageFile(target_mach.primary_hdd_path, /*writable=*/true, &probe_err)) {
                // Never fall back to the default folder blindly: it may belong to another game
                result.error_message = probe_err.empty() ? "Cannot inspect target HDD image" : probe_err;
                return result;
            }
            if (probe.PathExists(guest_install_dir)) {
                bool found_free = false;
                for (int dup = 2; dup <= 99; ++dup) {
                    std::string suffix = std::to_string(dup);
                    std::string prefix = base_slug.substr(0, (std::min)(base_slug.size(), static_cast<size_t>(8) - suffix.size()));
                    std::string cand = "C:\\GAMES\\" + prefix + suffix;
                    if (!probe.PathExists(cand)) {
                        guest_install_dir = cand;
                        found_free = true;
                        break;
                    }
                }
                if (!found_free) {
                    result.error_message = "Could not find an unused C:\\GAMES\\<SLUG> folder on HDD image";
                    return result;
                }
            }
        }

        std::string patch_err;
        result.config_files_patched = PatchGameConfigPaths(game_root, guest_install_dir, &patch_err);
        if (result.config_files_patched < 0) {
            result.error_message = patch_err.empty() ? "Failed to patch game configuration files" : patch_err;
            return result;
        }

        bool allow_lfn = (target_mach.archetype_tier >= 5) || has_win9x_pe;
        const std::string actual_guest_dir = guest_install_dir;
        result.deployed_path = actual_guest_dir;
        if (!StageDirectoryIntoFatVolume(hdd_writer, game_root, guest_install_dir, allow_lfn, result.error_message)) {
            return result;
        }

        // Compute guest_working_dir relative to actual_guest_dir
        std::string sub_dir;
        if (guest_work_dir.size() > 3 && guest_work_dir[1] == ':' && guest_work_dir[2] == '\\') {
            sub_dir = guest_work_dir.substr(3);
        }
        item.machine_id = target_mach.id;
        item.launch_mechanism = has_win9x_pe ? LaunchMechanism::WIN9X_RUNONCE_HOOK : LaunchMechanism::DOS_AUTOEXEC_INJECT;
        item.guest_working_dir = sub_dir.empty() ? actual_guest_dir : (actual_guest_dir + "\\" + sub_dir);
        result.deployed_path = actual_guest_dir;
    }

    // --- Stage 5: Publication ---
    // One transaction: the container machine (when one is created), the media rows, the item
    // and its caddy bindings appear together or not at all. A failure leaves no orphan rows,
    // and the UI never lists a half-published import. Everything slow (file copies, the HDD
    // injection) is done above, so the database lock is held only for these inserts.
    //
    // Mode B is a two-phase commit with the guest image. A PENDING publication receipt is
    // committed first; then the injection is prepared (journaled and applied, still undoable);
    // the publishing transaction marks the receipt PUBLISHED; then the injection is finalized.
    // If publication fails it is rolled back only once the catalog confirms it did not commit.
    // A crash in between is settled by journal recovery, which asks the catalog the same
    // question (KioskCatalogJournalOwnerState: the receipt decides). The 2PC relies on
    // catalog.db commits being durable before FinalizeCommit (PRAGMA synchronous = EXTRA, set
    // in KioskDatabase::Open).
    const std::string hdd_owner_tag = KioskCatalogJournalOwnerTag(item.id, db.GetCatalogId());
    if (hdd_writer.IsMounted()) {
        if (!db.RecordPublicationIntent(hdd_owner_tag)) {
            // Nothing is on the disk yet: the staged injection is discarded with the volume
            result.error_message = "Could not record the import in catalog.db; nothing was written to the HDD image";
            return result;
        }
        std::string prep_err;
        if (!hdd_writer.PrepareCommit(hdd_owner_tag, &prep_err)) {
            result.error_message = prep_err.empty() ? "Failed to write the game to the HDD image" : prep_err;
            return result;
        }
    }
    // Database calls only: the transaction (and its lock) has ended when this returns
    auto publish = [&]() -> bool {
        // Undoes the files deployed above if publication fails (the transaction undoes the rows;
        // media_guard removes the media files)
        struct ContainerGuard {
            std::string dir;
            bool committed = false;
            ~ContainerGuard() {
                if (!committed && !dir.empty()) RemoveTreeRecursive(dir);
            }
        } container_guard{options.deploy_mode == IngestDeployMode::APPLIANCE_CONTAINER ? item.host_container_dir : "", false};

        KioskDatabase::Transaction tx(db);
        if (!tx.IsActive()) {
            result.error_message = "Could not publish the import: catalog.db is busy or not open";
            return false;
        }
        if (options.deploy_mode == IngestDeployMode::APPLIANCE_CONTAINER && item.machine_id.empty()) {
            item.machine_id = GetOrCreateContainerMachine(db, archetype_id, override_delta);
            if (item.machine_id.empty()) {
                result.error_message = "Failed to create INTEGRATED_DOS template machine in catalog.db";
                return false;
            }
        }
        for (size_t i = 0; i < media_rows.size(); ++i) {
            if (!db.InsertMedia(media_rows[i])) {
                result.error_message = "Failed to register normalized media in catalog.db: " + media_rows[i].file_path;
                return false;
            }
        }
        if (!db.InsertCatalogItem(item)) {
            result.error_message = "Failed to insert imported CatalogItemRecord into catalog.db";
            return false;
        }
        for (size_t i = 0; i < caddy_bindings.size(); ++i) {
            caddy_bindings[i].machine_id.clear();
            if (!db.AddCaddyBinding(caddy_bindings[i])) {
                result.error_message = "Failed to persist caddy binding for imported item";
                return false;
            }
        }
        if (hdd_writer.HasPreparedCommit() && !db.MarkPublicationPublished(hdd_owner_tag)) {
            result.error_message = "Failed to record the HDD publication in catalog.db";
            return false;
        }
        if (!tx.Commit()) {
            result.error_message = "Failed to commit the imported item to catalog.db";
            return false;
        }
        container_guard.committed = true;
        return true;
    };
    bool published = publish();

    if (hdd_writer.HasPreparedCommit()) {
        if (!published) {
            // A failed COMMIT may still have reached the file (an I/O error after its commit
            // point), so roll the disk back only when the catalog confirms it did not commit
            // (its receipt is still PENDING)
            const KioskJournalOwnerState owner = KioskCatalogJournalOwnerState(db, hdd_owner_tag);
            if (owner == KioskJournalOwnerState::COMMITTED) {
                LOG_MSG("KIOSK: Import of '%s' reported a failed commit, but catalog.db has it; keeping it",
                        item.title.c_str());
                result.error_message.clear();
                published = true;
            } else if (owner == KioskJournalOwnerState::NOT_COMMITTED) {
                hdd_writer.AbortPreparedCommit();
            } else {
                // Cannot tell: leave the journal for recovery, which asks again before the image
                // is used (the launch is refused until then)
                hdd_writer.AbandonPreparedCommit();
                // The catalog may list this import's media too: never delete files a committed
                // publication may still need (if it did not commit, they stay as unlisted
                // files in the media pool)
                media_guard.committed = true;
                result.error_message += "; the HDD image is settled when catalog.db can be read";
            }
        }
        if (published) {
            std::string fin_err;
            if (!hdd_writer.FinalizeCommit(&fin_err)) {
                // The item is published; the image keeps the new files and its journal, which the
                // next open of the image settles (rolls forward: the item exists)
                LOG_MSG("KIOSK: Import of '%s' published; HDD commit completes at the next open of %s (%s)",
                        item.title.c_str(), result.deployed_path.c_str(), fin_err.c_str());
            }
        }
    }
    hdd_writer.Close();
    if (!published) return result;
    result.media_registered_count = static_cast<int>(media_rows.size());
    result.caddy_bindings_count = static_cast<int>(caddy_bindings.size());

    media_guard.committed = true;
    result.success = true;
    result.catalog_item_id = item.id;
    result.machine_id = item.machine_id;
    result.title = item.title;
    LOG_MSG("KIOSK: Imported '%s' (%s) -> %s [%s]",
            result.title.c_str(),
            item.source_origin.c_str(),
            result.deployed_path.c_str(),
            result.archetype_id.c_str());
    return result;
}

namespace {
const char kCatalogItemTagPrefix[] = "catalog_item:";
const char kCatalogIdTagSep[] = "|catalog:";
}

std::string KioskCatalogJournalOwnerTag(const std::string& item_id, const std::string& catalog_id) {
    return kCatalogItemTagPrefix + item_id + kCatalogIdTagSep + catalog_id;
}

KioskJournalOwnerState KioskCatalogJournalOwnerState(KioskDatabase& db, const std::string& owner_tag) {
    const size_t prefix_len = sizeof(kCatalogItemTagPrefix) - 1U;
    if (owner_tag.size() <= prefix_len || owner_tag.compare(0, prefix_len, kCatalogItemTagPrefix) != 0) {
        return KioskJournalOwnerState::UNKNOWN; // Not ours
    }
    const size_t sep = owner_tag.find(kCatalogIdTagSep, prefix_len);
    if (sep == std::string::npos) return KioskJournalOwnerState::UNKNOWN;
    const std::string item_id = owner_tag.substr(prefix_len, sep - prefix_len);
    const std::string catalog_id = owner_tag.substr(sep + sizeof(kCatalogIdTagSep) - 1U);
    if (item_id.empty() || catalog_id.empty()) return KioskJournalOwnerState::UNKNOWN;
    // A temporary in-memory catalog cannot know what catalog.db holds
    if (!db.IsOpen() || db.IsFallbackInMemory()) return KioskJournalOwnerState::UNKNOWN;
    // Only the catalog that published can answer: a different one (another -kiosk-db, a new
    // empty catalog.db) never had the import
    if (db.GetCatalogId() != catalog_id) return KioskJournalOwnerState::UNKNOWN;
    // The receipt decides, not the item row: the item (or its machine) may have been deleted
    // since, and a copy of this catalog older than the import has no receipt at all. Its
    // missing row proves nothing, so it must not roll back an import a newer copy lists.
    KioskDatabase::PublicationState receipt = KioskDatabase::PublicationState::NONE;
    if (!db.GetPublicationState(owner_tag, receipt)) return KioskJournalOwnerState::UNKNOWN;
    switch (receipt) {
        case KioskDatabase::PublicationState::PUBLISHED: return KioskJournalOwnerState::COMMITTED;
        case KioskDatabase::PublicationState::PENDING: return KioskJournalOwnerState::NOT_COMMITTED;
        default: return KioskJournalOwnerState::UNKNOWN;
    }
}

std::string ArchiveImporter::GetOrCreateContainerMachine(
    KioskDatabase& db,
    const std::string& archetype_id,
    const std::string& custom_conf_overrides
) {
    if (!db.IsOpen()) return "";

    std::vector<MachineRecord> machines = db.GetAllMachines();
    for (size_t i = 0; i < machines.size(); ++i) {
        if (machines[i].boot_mode == BootMode::INTEGRATED_DOS &&
            machines[i].archetype_id == archetype_id &&
            machines[i].custom_conf_overrides == custom_conf_overrides) {
            return machines[i].id;
        }
    }

    MachineRecord tpl;
    tpl.id = GenerateUniqueId("mach", archetype_id);
    const ArchetypeProfile* prof = ArchetypeManager::GetInstance().GetArchetype(archetype_id);
    tpl.display_name = prof ? (prof->display_name + " (Container)") : (archetype_id + " (Container)");
    tpl.archetype_id = archetype_id;
    tpl.archetype_tier = prof ? prof->tier : 3;
    tpl.boot_mode = BootMode::INTEGRATED_DOS;
    tpl.os_installed = true;
    tpl.custom_conf_overrides = custom_conf_overrides;
    if (!db.InsertMachine(tpl)) {
        return "";
    }
    return tpl.id;
}

#endif // defined(C_KIOSK)
