#include "config.h"

#if defined(C_KIOSK)

// Minimal JSON field extraction for goggame-*.info metadata.

#include "json_fields.h"

#include <cstdlib>
#include <string>

namespace {

// ============================================================================
// Minimal JSON Field Parser for goggame-*.info
// ============================================================================

bool ParseJsonStringAt(const std::string& json, size_t& pos, std::string& out_str) {
    out_str.clear();
    if (pos >= json.size() || json[pos] != '"') return false;
    ++pos;
    while (pos < json.size()) {
        char c = json[pos++];
        if (c == '"') return true;
        if (c == '\\' && pos < json.size()) {
            char esc = json[pos++];
            switch (esc) {
                case '"':  out_str.push_back('"'); break;
                case '\\': out_str.push_back('\\'); break;
                case '/':  out_str.push_back('/'); break;
                case 'n':  out_str.push_back('\n'); break;
                case 'r':  out_str.push_back('\r'); break;
                case 't':  out_str.push_back('\t'); break;
                case 'u': {
                    if (pos + 4 <= json.size()) {
                        unsigned int cp = 0;
                        std::string hex = json.substr(pos, 4);
                        cp = static_cast<unsigned int>(std::strtoul(hex.c_str(), nullptr, 16));
                        pos += 4;
                        if (cp < 0x80) {
                            out_str.push_back(static_cast<char>(cp));
                        } else if (cp < 0x800) {
                            out_str.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                            out_str.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        } else {
                            out_str.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                            out_str.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                            out_str.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        }
                    }
                    break;
                }
                default: out_str.push_back(esc); break;
            }
        } else {
            out_str.push_back(c);
        }
    }
    return false;
}

void SkipJsonWs(const std::string& json, size_t& pos) {
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' || json[pos] == '\n')) {
        ++pos;
    }
}

} // anonymous namespace

namespace kiosk_import {

bool ExtractJsonStringField(const std::string& json, const std::string& key, std::string& out_val) {
    std::string needle = "\"" + key + "\"";
    size_t search_pos = 0;
    while ((search_pos = json.find(needle, search_pos)) != std::string::npos) {
        size_t pos = search_pos + needle.size();
        SkipJsonWs(json, pos);
        if (pos < json.size() && json[pos] == ':') {
            ++pos;
            SkipJsonWs(json, pos);
            if (pos < json.size() && json[pos] == '"') {
                return ParseJsonStringAt(json, pos, out_val);
            }
        }
        search_pos += needle.size();
    }
    return false;
}

bool ExtractJsonBoolField(const std::string& json, const std::string& key, bool& out_val) {
    std::string needle = "\"" + key + "\"";
    size_t search_pos = 0;
    while ((search_pos = json.find(needle, search_pos)) != std::string::npos) {
        size_t pos = search_pos + needle.size();
        SkipJsonWs(json, pos);
        if (pos < json.size() && json[pos] == ':') {
            ++pos;
            SkipJsonWs(json, pos);
            if (json.compare(pos, 4, "true") == 0) {
                out_val = true;
                return true;
            }
            if (json.compare(pos, 5, "false") == 0) {
                out_val = false;
                return true;
            }
        }
        search_pos += needle.size();
    }
    return false;
}

} // namespace kiosk_import

#endif // defined(C_KIOSK)
