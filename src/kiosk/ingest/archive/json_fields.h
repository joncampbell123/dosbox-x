#ifndef DOSBOX_KIOSK_INGEST_ARCHIVE_JSON_FIELDS_H
#define DOSBOX_KIOSK_INGEST_ARCHIVE_JSON_FIELDS_H

// Minimal top-level JSON field lookups for goggame-*.info metadata. Internal to
// the archive import stages.

#include <string>

namespace kiosk_import {

bool ExtractJsonStringField(const std::string& json, const std::string& key, std::string& out_val);
bool ExtractJsonBoolField(const std::string& json, const std::string& key, bool& out_val);

} // namespace kiosk_import

#endif // DOSBOX_KIOSK_INGEST_ARCHIVE_JSON_FIELDS_H
