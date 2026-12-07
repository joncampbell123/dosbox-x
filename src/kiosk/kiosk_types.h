#ifndef DOSBOX_KIOSK_TYPES_H
#define DOSBOX_KIOSK_TYPES_H

#include <string>
#include <vector>
#include <cstdint>
#include <atomic>

// Archetype identifier constants
namespace KioskArchetypes {
    constexpr const char* XT_8088      = "ARCH_XT_8088";
    constexpr const char* AT_286       = "ARCH_AT_286";
    constexpr const char* DX_386       = "ARCH_386DX";
    constexpr const char* DX2_486      = "ARCH_486DX2";
    constexpr const char* PENTIUM_3DFX = "ARCH_PENTIUM_3DFX";
}

enum class KioskState {
    DISABLED = 0,
    STATE_KIOSK_BOOT,
    STATE_COUNTDOWN_IDLE,
    STATE_SHELL_INTERACTIVE,
    STATE_SYNTHESIZE_LAUNCH,
    STATE_EMULATION_RUNNING,
    STATE_RUNTIME_OVERLAY
};

enum class KioskBootAction {
    DEFAULT_DOSBOX,
    LAST_PLAYED,
    SPECIFIC_MACHINE,
    SPECIFIC_ITEM
};

enum class CaddyViewMode {
    SKEUOMORPHIC,
    LIST
};

enum class OSFamily {
    MSDOS,
    FREEDOS,
    WIN3X,
    WIN9X
};

enum class FilesystemType {
    FAT12,
    FAT16,
    FAT32
};

enum class InstallStrategy {
    FLOPPY_SEQUENCE,
    BOOTABLE_CD,
    WIN9X_CAB_PRECOPY,
    PREBUILT_IMAGE
};

enum class MediaType {
    FLOPPY_525_360K,
    FLOPPY_525_1200K,
    FLOPPY_35_720K,
    FLOPPY_35_1440K,
    FLOPPY_35_2880K,
    CDROM_ISO,
    CDROM_CUE,
    HDD_IMG
};

enum class MediaPhysicalStyle {
    CHARCOAL_525,
    BEIGE_35,
    BLUE_35,
    BLACK_35,
    JEWEL_CD,
    GOLD_CD
};

enum class LabelFontStyle {
    DOT_MATRIX,
    HANDWRITTEN,
    PRINTED_OEM
};

enum class ItemType {
    GAME,
    APPLICATION
};

enum class SourceOrigin {
    SCANNED,
    GOG_IMPORT,
    STEAM_IMPORT,
    MANUAL
};

enum class LaunchMechanism {
    INTEGRATED_AUTOEXEC,
    DOS_AUTOEXEC_INJECT,
    WIN3X_PROGMAN_HOOK,
    WIN9X_RUNONCE_HOOK
};

enum class BootMode {
    INTEGRATED_DOS,
    REAL_HDD_BOOT
};

// Record-boundary conversions. The DB keeps these as TEXT columns with CHECK constraints;
// everything above KioskDatabase works with the enums.
inline const char* BootModeToString(BootMode mode) {
    switch (mode) {
        case BootMode::INTEGRATED_DOS: return "INTEGRATED_DOS";
        case BootMode::REAL_HDD_BOOT:  return "REAL_HDD_BOOT";
    }
    return ""; // Out-of-range value: the DB CHECK constraint rejects it instead of coercing it
}

// Returns false (and leaves out unchanged) for an unrecognised name
inline bool BootModeFromString(const std::string& name, BootMode& out) {
    if (name == "INTEGRATED_DOS") { out = BootMode::INTEGRATED_DOS; return true; }
    if (name == "REAL_HDD_BOOT")  { out = BootMode::REAL_HDD_BOOT;  return true; }
    return false;
}

inline const char* LaunchMechanismToString(LaunchMechanism mechanism) {
    switch (mechanism) {
        case LaunchMechanism::INTEGRATED_AUTOEXEC: return "INTEGRATED_AUTOEXEC";
        case LaunchMechanism::DOS_AUTOEXEC_INJECT: return "DOS_AUTOEXEC_INJECT";
        case LaunchMechanism::WIN3X_PROGMAN_HOOK:  return "WIN3X_PROGMAN_HOOK";
        case LaunchMechanism::WIN9X_RUNONCE_HOOK:  return "WIN9X_RUNONCE_HOOK";
    }
    return ""; // Out-of-range value: the DB CHECK constraint rejects it instead of coercing it
}

// Returns false (and leaves out unchanged) for an unrecognised name
inline bool LaunchMechanismFromString(const std::string& name, LaunchMechanism& out) {
    if (name == "INTEGRATED_AUTOEXEC") { out = LaunchMechanism::INTEGRATED_AUTOEXEC; return true; }
    if (name == "DOS_AUTOEXEC_INJECT") { out = LaunchMechanism::DOS_AUTOEXEC_INJECT; return true; }
    if (name == "WIN3X_PROGMAN_HOOK")  { out = LaunchMechanism::WIN3X_PROGMAN_HOOK;  return true; }
    if (name == "WIN9X_RUNONCE_HOOK")  { out = LaunchMechanism::WIN9X_RUNONCE_HOOK;  return true; }
    return false;
}

// True for the mechanisms that start the program through Windows (WIN.COM <exe>)
inline bool IsWindowsLaunchMechanism(LaunchMechanism mechanism) {
    return mechanism == LaunchMechanism::WIN3X_PROGMAN_HOOK ||
           mechanism == LaunchMechanism::WIN9X_RUNONCE_HOOK;
}

// --- Record Structs ---

struct KioskConfigRecord {
    int id = 1;
    int boot_timeout_sec = 30;
    std::string default_boot_action = "DEFAULT_DOSBOX";
    std::string default_target_uuid;
    std::string overlay_hotkey = "F12+D";
    std::string default_caddy_view = "SKEUOMORPHIC";
    bool auto_mount_usb_docs = true;
    std::string theme_name = "crt_amber";
};

struct MediaPoolRecord {
    std::string id;
    std::string file_path;
    std::string file_sha1;
    std::string media_type;      // matches MediaType enum name
    std::string physical_style = "BEIGE_35";  // matches MediaPhysicalStyle enum name
    std::string volume_label;
    std::string label_title;
    std::string label_subtitle;
    std::string label_font_style = "DOT_MATRIX"; // matches LabelFontStyle enum name
    bool has_redbook_audio = false;
    bool is_write_protected = false;
    bool is_removable_usb = false;
    std::string media_group;
    std::string created_at;
};

struct OSDistributionRecord {
    std::string id;
    std::string display_name;
    std::string os_family;        // "MSDOS", "FREEDOS", "WIN3X", "WIN9X"
    int min_archetype_tier = 1;
    int recommended_hdd_mb = 250;
    std::string filesystem_type;  // "FAT12", "FAT16", "FAT32"
    std::string install_strategy = "FLOPPY_SEQUENCE"; // "FLOPPY_SEQUENCE", "BOOTABLE_CD", "WIN9X_CAB_PRECOPY", "PREBUILT_IMAGE"
    std::string boot_floppy_media_id;
    std::string install_cd_media_id;
    std::string unattended_answer_file;
};

struct MachineRecord {
    std::string id;
    std::string display_name;
    std::string archetype_id;
    int archetype_tier = 1;
    std::string os_id;
    bool os_installed = false;
    BootMode boot_mode = BootMode::INTEGRATED_DOS;
    std::string primary_hdd_path;
    std::string primary_hdd_chs;
    std::string custom_conf_overrides;        // JSON or INI delta
    std::string last_booted_at;
    std::string created_at;
};

struct CatalogItemRecord {
    std::string id;
    std::string machine_id;
    std::string item_type;        // "GAME" or "APPLICATION"
    std::string title;
    std::string developer;
    int release_year = 0;
    std::string source_origin = "SCANNED"; // "SCANNED", "GOG_IMPORT", etc.
    LaunchMechanism launch_mechanism = LaunchMechanism::INTEGRATED_AUTOEXEC;
    std::string host_container_dir;
    std::string guest_working_dir;
    std::string guest_executable;
    std::string guest_arguments;
    bool return_on_exit = true;
    std::string icon_cache_path;
    std::string screenshot_cache_path;
    std::string executable_crc32;
    int play_count = 0;
    std::string last_launched_at;
    bool is_favorite = false;
};

struct CaddyBindingRecord {
    int id = 0;
    std::string machine_id;
    std::string catalog_item_id;
    std::string media_id;
    std::string target_drive = "A"; // "A", "B", "D", "E"
    int slot_order = 1;
    // Resolved media path (populated on joins / query helpers)
    std::string resolved_file_path;
    std::string resolved_media_type;
    std::string resolved_label;
};

struct SoftwareSignatureRecord {
    std::string exec_filename;
    int64_t file_size_bytes = 0;
    std::string header_crc32;
    std::string detected_title;
    std::string item_type; // "GAME", "APPLICATION", "IGNORE_SYSTEM"
    std::string recommended_archetype;
};

struct LaunchContext {
    std::string machine_id;
    std::string catalog_item_id;
    bool is_real_hdd_boot = false;
    std::string custom_disk_path;
};

struct ArchetypeProfile {
    std::string id;
    std::string display_name;
    std::string era_description;
    int tier = 1; // 1 to 5
    // Hardware specs
    std::string cpu_type;
    std::string cpu_core;
    std::string cpu_cycles;
    bool apm_bios = false;
    std::string apm_version;
    bool isa_pnp = false;
    std::string machine_type;
    int mem_size_mb = 1;
    int vmem_size_kb = 0;
    std::string sound_card;
    std::string sound_base;
    int sound_irq = 7;
    int sound_dma = 1;
    int sound_hdma = 5;
    std::string opl_mode;
    std::string opl_emu;
    bool gus_enabled = false;
    bool voodoo_enabled = false;
    std::string mpu401_mode;
    std::string midi_device;
    std::string soundfont_path;
    std::string dos_version;
    bool xms = false;
    bool ems = false;
    bool umb = false;
    bool dual_ide = false;
};

enum class KioskShutdownReason {
    NONE = 0,
    APM_POWER_OFF,        // INT 15h AX=5307h BX=0001h CX=0003h
    PORT_8900_SHUTDOWN,   // Bochs / KIOSKEXT.COM "Shutdown" sequence on I/O port 0x8900
    PNP_POWER_OFF,        // ISA PnP OS power-off (INT 15h AH=41h)
    SHELL_EXIT,           // Integrated DOS shell EXIT completion
    USER_OVERLAY_ABORT    // User selected "Quit to Kiosk Hub" in F12+D overlay
};

struct KioskGuestShutdownException {
    KioskShutdownReason reason;
    explicit KioskGuestShutdownException(KioskShutdownReason r = KioskShutdownReason::APM_POWER_OFF)
        : reason(r) {}
};

// Deferred guest-shutdown request.
// Sites that may run inside JIT-generated code (I/O port handlers called from the
// dynamic cores) or inside nested UI/debugger loops must never throw
// KioskGuestShutdownException directly: generated code has no unwind info.
// They post a request here instead, and normal_loop() raises it between CPU slices.
inline std::atomic<int>& Kiosk_PendingGuestShutdownSlot() {
    static std::atomic<int> pending(static_cast<int>(KioskShutdownReason::NONE));
    return pending;
}

inline void Kiosk_PostGuestShutdown(KioskShutdownReason reason) {
    Kiosk_PendingGuestShutdownSlot().store(static_cast<int>(reason));
}

inline KioskShutdownReason Kiosk_GetPendingGuestShutdown() {
    return static_cast<KioskShutdownReason>(Kiosk_PendingGuestShutdownSlot().load(std::memory_order_relaxed));
}

inline void Kiosk_ClearPendingGuestShutdown() {
    Kiosk_PendingGuestShutdownSlot().store(static_cast<int>(KioskShutdownReason::NONE));
}

// Kiosk host-program lock (INTEGRATED_DOS catalog launches).
// The generated [autoexec] performs its own MOUNT/IMGMOUNT lines, then runs Z:\SYSTEM\KIOSKLCK.COM
// right before the game. From then on, Z:\ programs that can reach host files, settings,
// ports or the network refuse to run, so an imported game's own .BAT cannot run
// "Z:\MOUNT.COM H C:\" and escape the container. One-way: nothing unlocks it in-session.
// Single source of truth for where the lock program lives: PROGRAMS_MakeFile() registers it
// with these, and ConfigSynthesizer emits Kiosk_HostProgramLockCommand() built from them.
constexpr const char* kKioskLockProgramName = "KIOSKLCK.COM";
constexpr const char* kKioskLockProgramVfsDir = "/SYSTEM/";   // Z:\SYSTEM\ on the virtual drive
inline std::string Kiosk_HostProgramLockCommand() {
    std::string dir(kKioskLockProgramVfsDir);
    for (size_t i = 0; i < dir.size(); ++i) {
        if (dir[i] == '/') dir[i] = '\\';
    }
    return std::string("Z:") + dir + kKioskLockProgramName; // "Z:\\SYSTEM\\KIOSKLCK.COM"
}

// True while the kiosk runs (-kiosk-mode), set by KioskManager::SetKioskModeActive. Upstream
// DOSBox-X files gate their kiosk behaviour changes on it, so a kiosk build started without
// -kiosk-mode behaves like upstream. Header-only, so those files need no kiosk_main.h.
inline std::atomic<bool>& Kiosk_ModeActiveSlot() {
    static std::atomic<bool> active(false);
    return active;
}
inline bool Kiosk_IsModeActive() { return Kiosk_ModeActiveSlot().load(std::memory_order_relaxed); }
inline void Kiosk_SetModeActive(bool active) { Kiosk_ModeActiveSlot().store(active); }

inline std::atomic<bool>& Kiosk_HostProgramLockSlot() {
    static std::atomic<bool> locked(false);
    return locked;
}

inline void Kiosk_EngageHostProgramLock() { Kiosk_HostProgramLockSlot().store(true); }
inline bool Kiosk_IsHostProgramLocked() { return Kiosk_HostProgramLockSlot().load(); }

inline bool Kiosk_IsHostReachingProgram(const std::string& program_name) {
    static const char* const kBlocked[] = {
        "MOUNT.COM", "IMGMOUNT.COM", "IMGMAKE.COM", "VHDMAKE.COM", "BOOT.COM", "CONFIG.COM",
        "CFGTOOL.COM", "START.COM", "SERIAL.COM", "PARALLEL.COM", "ETHNET.COM", "IPXNET.COM",
        "LOADROM.COM"
    };
    std::string upper(program_name);
    for (size_t i = 0; i < upper.size(); ++i) {
        if (upper[i] >= 'a' && upper[i] <= 'z') upper[i] = static_cast<char>(upper[i] - 'a' + 'A');
    }
    for (size_t i = 0; i < sizeof(kBlocked) / sizeof(kBlocked[0]); ++i) {
        if (upper == kBlocked[i]) return true;
    }
    return false;
}

// Throws (and clears) the pending request, if any. Call only from plain C++ frames
// that are safe to unwind, i.e. normal_loop() outside the CPU decoder.
// Note: in C_DEBUG builds a request posted while the debugger owns the loop (DEBUG_Loop
// replaces normal_loop) is raised once the debugger returns control.
inline void Kiosk_RaisePendingGuestShutdown() {
    std::atomic<int>& slot = Kiosk_PendingGuestShutdownSlot();
    if (slot.load(std::memory_order_relaxed) == static_cast<int>(KioskShutdownReason::NONE)) return;
    const int pending = slot.exchange(static_cast<int>(KioskShutdownReason::NONE));
    if (pending != static_cast<int>(KioskShutdownReason::NONE)) {
        throw KioskGuestShutdownException(static_cast<KioskShutdownReason>(pending));
    }
}

// Deferred runtime-overlay request (F12+D). GFX_Events() is also reached from the debugger loop
// with the CPU suspended mid-slice, so the hotkey only posts a request; normal_loop() opens the
// overlay between CPU slices through Kiosk_ServiceSliceBoundary(). The runner is the host's modal
// overlay loop (sdlmain.cpp); none is set when running headless. In C_DEBUG builds a request
// posted while the debugger owns the loop opens once the debugger returns control.
typedef void (*KioskOverlayRunner)();
inline std::atomic<bool>& Kiosk_RuntimeOverlayRequestSlot() {
    static std::atomic<bool> requested(false);
    return requested;
}
inline std::atomic<KioskOverlayRunner>& Kiosk_RuntimeOverlayRunnerSlot() {
    static std::atomic<KioskOverlayRunner> runner(nullptr);
    return runner;
}
inline void Kiosk_SetRuntimeOverlayRunner(KioskOverlayRunner runner) { Kiosk_RuntimeOverlayRunnerSlot().store(runner); }
inline void Kiosk_RequestRuntimeOverlay() { Kiosk_RuntimeOverlayRequestSlot().store(true); }
inline void Kiosk_ClearRuntimeOverlayRequest() { Kiosk_RuntimeOverlayRequestSlot().store(false); }

// normal_loop()'s kiosk hook, run between CPU slices: raises a pending guest shutdown, opens a
// requested overlay, then raises an abort chosen in it
inline void Kiosk_ServiceSliceBoundary() {
    Kiosk_RaisePendingGuestShutdown(); // A shutdown already posted wins over opening the overlay
    std::atomic<bool>& requested = Kiosk_RuntimeOverlayRequestSlot();
    if (requested.load(std::memory_order_relaxed) && requested.exchange(false)) {
        const KioskOverlayRunner runner = Kiosk_RuntimeOverlayRunnerSlot().load();
        if (runner != nullptr) runner();
    }
    Kiosk_RaisePendingGuestShutdown();
}

inline const char* KioskShutdownReasonToString(KioskShutdownReason reason) {
    switch (reason) {
        case KioskShutdownReason::APM_POWER_OFF:      return "APM_POWER_OFF";
        case KioskShutdownReason::PORT_8900_SHUTDOWN: return "PORT_8900_SHUTDOWN";
        case KioskShutdownReason::PNP_POWER_OFF:      return "PNP_POWER_OFF";
        case KioskShutdownReason::SHELL_EXIT:         return "SHELL_EXIT";
        case KioskShutdownReason::USER_OVERLAY_ABORT: return "USER_OVERLAY_ABORT";
        default:                                      return "NONE";
    }
}

#endif // DOSBOX_KIOSK_TYPES_H
