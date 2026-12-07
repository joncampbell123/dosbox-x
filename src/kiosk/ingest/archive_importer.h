#ifndef DOSBOX_KIOSK_ARCHIVE_IMPORTER_H
#define DOSBOX_KIOSK_ARCHIVE_IMPORTER_H

#include "../kiosk_types.h"
#include "conf_translator.h"
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

class KioskDatabase;
class KioskFatVolume;
enum class KioskJournalOwnerState; // fs/fat_volume.h

enum class IngestSourceFormat {
    UNKNOWN = 0,
    GOG_INNOSETUP,
    STEAM_ZIP,
    UNPACKED_DIR
};

enum class IngestDeployMode {
    APPLIANCE_CONTAINER = 0, // Mode A: INTEGRATED_DOS container under machines/containers/<uuid>/
    HDD_INJECT               // Mode B: Inject into REAL_HDD_BOOT machine's hdd_c.img (C:\GAMES\<SLUG>\)
};

struct IngestOptions {
    std::string source_path;                                   // Path to setup_*.exe, *.zip, or folder
    IngestDeployMode deploy_mode = IngestDeployMode::APPLIANCE_CONTAINER;
    std::string target_machine_id;                             // Required for HDD_INJECT; optional for Mode A
    std::string archetype_override;                            // Optional Mode A override (e.g. ARCH_AT_286); empty = Auto-Detect
    std::string kiosk_data_root;                               // Defaults to KioskHost::GetDataRootDir()
    std::string innoextract_binary;                            // Optional override; auto-discovered in PATH
    std::string item_type = "GAME";                            // "GAME" or "APPLICATION"
    // Polled while innoextract runs; true kills it and fails the import (nothing is published:
    // innoextract writes only to the staging sandbox). Empty = never cancelled. It is called on
    // the thread running the import (the job worker for StartImport), so it must be thread-safe
    // and anything it captures must outlive the import.
    std::function<bool()> should_cancel;
};

struct IngestMetadata {
    std::string title;
    std::string developer;
    int release_year = 0;
    std::string gog_game_id;
    std::string steam_appid;
    std::string primary_play_task_path;
    std::string primary_play_task_args;
    std::string icon_source_path;
    std::string source_origin = "STEAM_IMPORT";                // "GOG_IMPORT" or "STEAM_IMPORT"
};

struct NormalizedMediaEntry {
    std::string original_rel_path;
    std::string normalized_pool_path;
    std::string media_type;                                    // CDROM_ISO, CDROM_CUE, FLOPPY_*
    std::string volume_label;
    bool has_redbook_audio = false;
    std::string media_pool_id;
};

struct IngestResult {
    bool success = false;
    std::string error_message;
    std::string catalog_item_id;
    std::string machine_id;
    std::string archetype_id;
    std::string title;
    std::string deployed_path;                                 // Container dir (Mode A) or C:\GAMES\<SLUG> (Mode B)
    int media_registered_count = 0;                            // Registered before any rollback (0 media remain on failure)
    int caddy_bindings_count = 0;
    int config_files_patched = 0;
};

class ArchiveImporter {
public:
    // End-to-end 4-stage ingestion pipeline (Unpack -> Normalize -> Translate -> Deploy & Catalog).
    // Signature lookups, the container machine and the catalog item all use db.
    static IngestResult ImportArchive(KioskDatabase& db, const IngestOptions& options);

    // Stage 1A: Format detection & unpacking
    static IngestSourceFormat DetectSourceFormat(
        const std::string& path,
        const std::string& innoextract_override = "",
        const std::function<bool()>& should_cancel = std::function<bool()>()
    );
    static std::string FindInnoextractBinary(const std::string& override_path = "");
    static bool ExtractZipArchive(
        const std::string& zip_path,
        const std::string& dest_dir,
        std::string& out_error
    );
    static bool ExtractGogInstaller(
        const std::string& exe_path,
        const std::string& dest_dir,
        const std::string& innoextract_bin,
        std::string& out_error,
        const std::function<bool()>& should_cancel = std::function<bool()>()
    );

    // Stage 1B & 1C: Metadata harvesting, icon conversion & wrapper cruft sanitization
    static bool ParseGogInfoJson(const std::string& json_text, IngestMetadata& out_meta);
    static bool ExtractIcoToPng(const std::string& ico_path, const std::string& out_png_path);
    // True when data starts with a PNG that would decode: chunk CRCs, IHDR parameters, and an
    // IDAT stream that inflates to exactly the IHDR size with valid filter bytes. out_stream_size
    // receives the PNG length through IEND (trailing bytes excluded).
    static bool IsCompletePngStream(const uint8_t* data, size_t size, size_t* out_stream_size = nullptr);
    static bool HarvestMetadata(
        const std::string& sandbox_dir,
        IngestMetadata& out_meta,
        const std::string& icon_cache_dir,
        const std::string& item_id,
        std::string& out_icon_png_path
    );
    static int SanitizeWrapperCruft(const std::string& sandbox_dir);

    // Stage 2: Optical & floppy media normalizer
    static std::string ExtractIso9660VolumeLabel(const std::string& image_path);
    static bool SanitizeCueSheet(
        const std::string& cue_content,
        const std::string& source_cue_dir,
        const std::string& dest_bin_basename,
        const std::string& audio_subdir_name,
        const std::string& dest_audio_dir,
        std::string& out_rewritten_cue,
        bool& out_has_redbook_audio,
        std::string& out_error,
        const std::string& sandbox_root = "",
        const std::string& dest_bin_dir = "",
        std::vector<std::string>* out_copied_source_bins = nullptr,
        const std::string& fallback_primary_bin = "",
        std::vector<std::string>* out_created_files = nullptr   // Destination files/dirs written
    );
    static bool NormalizeMediaInSandbox(
        const std::string& sandbox_dir,
        const std::string& item_slug,
        const std::string& media_pool_dir,
        std::vector<NormalizedMediaEntry>& out_entries,
        std::string& out_error,
        // On success, receives every media_pool file/dir written (on failure they are removed)
        std::vector<std::string>* out_created_files = nullptr
    );

    // Stage 4B helpers: Mode B config path patching & userspace FAT16/FAT32 HDD injection
    static int PatchGameConfigPaths(
        const std::string& game_root_dir,
        const std::string& guest_install_dir,
        std::string* out_error = nullptr
    );
    // Stages every file of host_source_dir under guest_dest_dir on a writable volume without
    // committing it (the caller prepares/finalizes the commit around catalog publication).
    // Files are streamed a cluster at a time. On failure the caller must discard the volume.
    static bool StageDirectoryIntoFatVolume(
        KioskFatVolume& writer,
        const std::string& host_source_dir,
        const std::string& guest_dest_dir,
        bool allow_vfat_lfn,
        std::string& out_error
    );

    // Utility helpers
    static std::string MakeSlug(const std::string& raw_name, size_t max_len = 8);
    static std::string GetOrCreateContainerMachine(
        KioskDatabase& db,
        const std::string& archetype_id,
        const std::string& custom_conf_overrides = ""
    );
};

// Owner tag of a Mode B injection's prepared FAT commit: "catalog_item:<id>|catalog:<id>", the
// second id being KioskDatabase::GetCatalogId() of the catalog that publishes it.
std::string KioskCatalogJournalOwnerTag(const std::string& item_id, const std::string& catalog_id);
// The journal owner resolver for those tags (see KioskFileSectorDevice::SetJournalOwnerResolver):
// COMMITTED when this catalog has the item, NOT_COMMITTED when it does not, UNKNOWN for other
// tags, a failed lookup, another catalog (a different catalog id), or one that is closed or a
// temporary in-memory fallback.
KioskJournalOwnerState KioskCatalogJournalOwnerState(KioskDatabase& db, const std::string& owner_tag);

#endif // DOSBOX_KIOSK_ARCHIVE_IMPORTER_H
