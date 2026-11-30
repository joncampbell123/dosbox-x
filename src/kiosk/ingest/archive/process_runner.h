#ifndef DOSBOX_KIOSK_INGEST_ARCHIVE_PROCESS_RUNNER_H
#define DOSBOX_KIOSK_INGEST_ARCHIVE_PROCESS_RUNNER_H

// Runs a subprocess without a shell and captures its combined output. Used by
// the archive import stages to drive innoextract. Internal to the import stages.

#include <string>
#include <vector>

namespace kiosk_import {

bool RunProcessCaptured(
    const std::string& exe_path,
    const std::vector<std::string>& args,
    int& out_exit_code,
    std::string& out_output
);

} // namespace kiosk_import

#endif // DOSBOX_KIOSK_INGEST_ARCHIVE_PROCESS_RUNNER_H
