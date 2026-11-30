#ifndef DOSBOX_KIOSK_INGEST_ARCHIVE_JSON_FIELDS_H
#define DOSBOX_KIOSK_INGEST_ARCHIVE_JSON_FIELDS_H

// Minimal top-level JSON field lookups for goggame-*.info metadata. Internal to
// the archive import stages.

#include <string>
#include <vector>

namespace kiosk_import {

// Each lookup reads a member of the root object of json only; members of nested objects
// and arrays are never matched. Pass one element object (from ExtractJsonObjectArrayField)
// to read that object's own members.
bool ExtractJsonStringField(const std::string& json, const std::string& key, std::string& out_val);
bool ExtractJsonBoolField(const std::string& json, const std::string& key, bool& out_val);
// Returns the raw text of every object element of the root member key (an array).
// Non-object elements are skipped. False when key is missing, not an array, or malformed.
bool ExtractJsonObjectArrayField(const std::string& json, const std::string& key, std::vector<std::string>& out_objects);

} // namespace kiosk_import

#endif // DOSBOX_KIOSK_INGEST_ARCHIVE_JSON_FIELDS_H
