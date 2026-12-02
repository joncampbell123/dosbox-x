#include "config.h"

#if defined(C_KIOSK)

#include "archive_importer.h"
#include "archive/import_util.h"
#include "image_crawler.h"
#include "../fs/fat_volume.h"
#include "signature_matcher.h"
#include "../kiosk_db.h"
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

std::string ArchiveImporter::GetDefaultKioskDataRoot() {
#if defined(_WIN32)
    const char* local_app = std::getenv("LOCALAPPDATA");
    if (local_app && *local_app) {
        return JoinPath(local_app, "DOSBox-Kiosk");
    }
    return ".";
#else
    if (IsDirectory("/var/lib/dosbox-kiosk") && access("/var/lib/dosbox-kiosk", W_OK) == 0) {
        return "/var/lib/dosbox-kiosk";
    }
    const char* home = std::getenv("HOME");
    if (home && *home) {
        return JoinPath(home, ".local/share/dosbox-kiosk");
    }
    return ".";
#endif
}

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

    const std::string data_root = options.kiosk_data_root.empty()
                                    ? GetDefaultKioskDataRoot()
                                    : NormalizeSlashes(options.kiosk_data_root);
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
    // Until the item is published, the media this import wrote into media_pool (files and
    // catalog rows) belongs to it alone: any failure below removes it again.
    struct MediaPoolGuard {
        KioskDatabase& db;
        std::vector<std::string> created_paths;
        std::vector<std::string> registered_ids;
        bool committed = false;
        ~MediaPoolGuard() {
            if (committed) return;
            for (size_t i = 0; i < registered_ids.size(); ++i) {
                db.DeleteMedia(registered_ids[i]);
            }
            for (size_t i = created_paths.size(); i-- > 0;) {
                RemoveTreeRecursive(created_paths[i]);
            }
        }
    } media_guard{db, {}, {}, false};

    std::vector<NormalizedMediaEntry> norm_media;
    if (!NormalizeMediaInSandbox(sandbox_dir, item_slug, media_pool_dir, norm_media, result.error_message,
                                 &media_guard.created_paths)) {
        return result;
    }

    // Register normalized media in KioskDatabase::media_pool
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
        if (!db.InsertMedia(mrec)) {
            result.error_message = "Failed to register normalized media in catalog.db: " + mrec.file_path;
            return result;
        }
        media_guard.registered_ids.push_back(mrec.id);
        ++result.media_registered_count;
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

    if (options.deploy_mode == IngestDeployMode::APPLIANCE_CONTAINER) {
        // Mode A: Appliance Container (INTEGRATED_DOS)
        std::string container_path = JoinPath(containers_dir, item_id);
        if (!CopyDirRecursive(game_root, container_path)) {
            result.error_message = "Failed to deploy game to container directory: " + container_path;
            return result;
        }

        // Find or create an INTEGRATED_DOS machine template for this archetype
        std::string machine_id = options.target_machine_id;
        if (machine_id.empty() && db.IsOpen()) {
            machine_id = GetOrCreateContainerMachine(db, archetype_id, override_delta);
            if (machine_id.empty()) {
                result.error_message = "Failed to create INTEGRATED_DOS template machine in catalog.db";
                return result;
            }
        }

        item.machine_id = machine_id;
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
            KioskFatVolume probe;
            std::string probe_err;
            // Writable (recovery-capable) open: a retry after an interrupted write rolls the
            // image back here instead of being refused forever. Nothing is staged, so the
            // probe never commits. Still refused if the image is busy or recovery fails.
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
        std::string actual_guest_dir;
        if (!InjectDirectoryIntoFatImage(target_mach.primary_hdd_path, game_root, guest_install_dir, allow_lfn, result.error_message, &actual_guest_dir)) {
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

    // Helper to roll back deployed Mode A container & DB rows if final publication fails
    // (media_guard removes the media rows and files)
    auto rollback_publication = [&](bool delete_item_row) {
        if (delete_item_row) {
            db.DeleteCatalogItem(item.id);
        }
        if (options.deploy_mode == IngestDeployMode::APPLIANCE_CONTAINER && !item.host_container_dir.empty()) {
            RemoveTreeRecursive(item.host_container_dir);
        }
    };

    // Persist CatalogItemRecord and CaddyBindingRecords
    if (!db.InsertCatalogItem(item)) {
        rollback_publication(false);
        result.error_message = "Failed to insert imported CatalogItemRecord into catalog.db";
        return result;
    }
    for (size_t i = 0; i < caddy_bindings.size(); ++i) {
        caddy_bindings[i].machine_id.clear();
        if (!db.AddCaddyBinding(caddy_bindings[i])) {
            rollback_publication(true);
            result.error_message = "Failed to persist caddy binding for imported item";
            return result;
        }
        ++result.caddy_bindings_count;
    }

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
