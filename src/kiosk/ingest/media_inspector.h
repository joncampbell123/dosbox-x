#ifndef DOSBOX_KIOSK_MEDIA_INSPECTOR_H
#define DOSBOX_KIOSK_MEDIA_INSPECTOR_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

class KioskUsbBridge;

struct InspectedMediaInfo {
    std::string media_type = "FLOPPY_35_1440K";     // MediaType string
    std::string physical_style = "BEIGE_35";        // MediaPhysicalStyle string
    std::string volume_label;                       // Extracted from FAT BPB/Root or ISO9660 PVD
    std::string label_title;                        // Derived or explicit line 1
    std::string label_subtitle;                     // Derived geometry description (e.g., "3.5\" 1.44MB HD")
    bool has_redbook_audio = false;                 // True if CUE sheet contains AUDIO tracks
    uint64_t file_size_bytes = 0;
};

// Non-destructive, UI-free inspection of disk image files (used by the USB bridge, the
// carousel's media pool and the runtime overlay). Safe to call from worker threads.
class MediaInspector {
public:
    // Deterministic CRC32 (IEEE) used for stable media ids and visual variety seeds
    static uint32_t ComputeCrc32(const void* data, size_t length);
    static uint32_t ComputeStringCrc32(const std::string& str);

    // Deterministically resolves physical style ("CHARCOAL_525", "BEIGE_35", "BLUE_35", "BLACK_35", "JEWEL_CD", "GOLD_CD")
    // When a 3.5" floppy uses default/auto style, hashes id/path (CRC32 % 3) across Beige, Blue, and Black.
    static std::string ResolvePhysicalStyle(
        const std::string& media_type,
        const std::string& explicit_style,
        const std::string& seed_id_or_path
    );

    // Inspects file size, FAT12/16 BPB (0x2B) / root volume entry, ISO9660 PVD (0x8028), or CUE sheet.
    // A CUE sheet on one of usb's volumes (active, or still being scanned at mount) has its BIN's
    // label read only when the sheet and every file it references resolve inside such a volume
    // (no CUE-in-CUE).
    static bool InspectMediaFile(const KioskUsbBridge& usb, const std::string& file_path, InspectedMediaInfo& out_info);
    static bool ExtractFatVolumeLabelFromBytes(const uint8_t* data, size_t size, std::string& out_label);
    static bool ExtractIso9660VolumeLabelFromFile(const std::string& file_path, std::string& out_label);
    // The El Torito media type of a cooked (2048-byte sector) ISO's first bootable x86 entry:
    // 0 no emulation, 1-3 floppy emulation (1.2/1.44/2.88 MB), 4 hard disk. False when the
    // image has no boot record or cannot be read.
    static bool ReadElToritoBootMediaType(const std::string& iso_path, int& out_media_type);
    static bool DetectCueSheetRedbookAudio(const std::string& cue_path, std::string& out_first_bin_path);
    // Relative names are joined to the folder of names_relative_to (cue_path when empty): a sheet
    // reached through a link is opened at its target but read by DOSBox-X beside the link's name
    static bool ExtractCueReferencedFiles(const std::string& cue_path, std::vector<std::string>& out_raw_names, std::vector<std::string>& out_resolved_paths,
                                          const std::string& names_relative_to = std::string());
    static std::string HumanReadableMediaTypeBadge(const std::string& media_type);
};

#endif // DOSBOX_KIOSK_MEDIA_INSPECTOR_H
