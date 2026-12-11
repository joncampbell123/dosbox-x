#ifndef DOSBOX_KIOSK_CONFIG_SYNTHESIZER_H
#define DOSBOX_KIOSK_CONFIG_SYNTHESIZER_H

#include "kiosk_types.h"
#include <set>
#include <string>
#include <vector>

// Host facts the [autoexec] depends on. The caller gathers them (KioskManager does it from
// the DB, its config and the USB bridge), so synthesis itself never queries global state.
struct AutoexecInputs {
    // REAL_HDD_BOOT: ephemeral dispatch floppy mounted on B: ("" = none)
    std::string dispatch_image_path;
    // REAL_HDD_BOOT machine-only launch: boot the bound installer media instead of C:
    bool boot_installer_media = false;
    // The D: installer CD boots through an emulated floppy (El Torito media type 1-3, e.g.
    // Windows 95/98): IMGMOUNT A -bootcd D + BOOT -l a. Otherwise BOOT -el-torito D:, which
    // boots no-emulation images only. Set by KioskManager::BuildAutoexecInputs.
    bool cd_boot_floppy_emulation = false;
    // Fail closed: until the caller has checked USB containment (KioskManager::
    // BuildAutoexecInputs sets this), every caddy binding that references pool media is dropped.
    bool usb_containment_checked = false;
    // media_pool ids of removable-USB media whose file is no longer inside an active USB
    // mount, or whose media record could not be resolved; caddy bindings to them are dropped
    // instead of mounted
    std::set<std::string> escaped_usb_media_ids;
    // INTEGRATED_DOS: mount usb_documents_dir as E: when no E: media is bound
    bool auto_mount_usb_docs = false;
    std::string usb_documents_dir;
};

class ConfigSynthesizer {
public:
    static ConfigSynthesizer& GetInstance();

    // Builds the complete multi-layer DOSBox-X configuration string
    std::string SynthesizeConfig(
        const MachineRecord& machine,
        const CatalogItemRecord* item = nullptr,
        const std::vector<CaddyBindingRecord>& caddy = {},
        const AutoexecInputs& inputs = AutoexecInputs(),
        const std::string& base_conf_path = ""
    ) const;

    // Builds the dynamic [autoexec] section block
    std::string SynthesizeAutoexec(
        const MachineRecord& machine,
        const CatalogItemRecord* item = nullptr,
        const std::vector<CaddyBindingRecord>& caddy = {},
        const AutoexecInputs& inputs = AutoexecInputs()
    ) const;

    // Writes synthesized config content to a target file
    bool WriteConfigFile(const std::string& config_content, const std::string& target_path) const;

    // Returns standard kiosk base configuration
    std::string GetDefaultBaseConfig() const;

    // Validates that a host path can be safely emitted as a single quoted [autoexec] MOUNT argument
    static bool IsSafeAutoexecMountPath(const std::string& path);

    // Validates a guest DOS directory (drive prefix already stripped) for an unquoted CD line
    static bool IsSafeGuestDosPath(const std::string& path);

    // Validates a guest executable: relative DOS path, bare name or .EXE/.COM/.BAT file
    static bool IsSafeGuestExecutable(const std::string& exe);
    // A .BAT title, or a bare name that may resolve to one (quotes allowed): run it with CALL
    // from another batch file, or DOS chains to it and never runs the return (EXIT,
    // B:\KIOSKEXT.COM) that follows
    static bool IsBatchExecutable(const std::string& exe);

    // True for drive letters a kiosk launch may target (A-E; never Z:)
    static bool IsLaunchableGuestDrive(char drive_letter);

    // Validates guest arguments: no batch expansion, redirection, piping or control chars
    static bool IsSafeGuestArguments(const std::string& args);

private:
    ConfigSynthesizer() = default;
};

#endif // DOSBOX_KIOSK_CONFIG_SYNTHESIZER_H
