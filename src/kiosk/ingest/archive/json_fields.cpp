#include "config.h"

#if defined(C_KIOSK)

// Minimal JSON field extraction for goggame-*.info metadata: root-object members only,
// with brackets and braces inside strings ignored.

#include "json_fields.h"

#include <cctype>
#include <cstdlib>
#include <string>
#include <vector>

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
                    if (pos + 4 > json.size()) return false;
                    for (size_t h = 0; h < 4; ++h) {
                        if (!std::isxdigit(static_cast<unsigned char>(json[pos + h]))) return false;
                    }
                    {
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

// Advances pos past one JSON value of any type. Brackets inside strings are ignored.
bool SkipJsonValue(const std::string& json, size_t& pos) {
    SkipJsonWs(json, pos);
    if (pos >= json.size()) return false;
    const char c = json[pos];
    if (c == '"') {
        std::string ignored;
        return ParseJsonStringAt(json, pos, ignored);
    }
    if (c == '{' || c == '[') {
        int depth = 0;
        while (pos < json.size()) {
            const char d = json[pos];
            if (d == '"') {
                std::string ignored;
                if (!ParseJsonStringAt(json, pos, ignored)) return false;
                continue;
            }
            if (d == '{' || d == '[') {
                ++depth;
            } else if (d == '}' || d == ']') {
                if (--depth == 0) {
                    ++pos;
                    return true;
                }
            }
            ++pos;
        }
        return false;
    }
    // Number or literal (true / false / null)
    const size_t start = pos;
    while (pos < json.size() && json[pos] != ',' && json[pos] != '}' && json[pos] != ']' &&
           json[pos] != ' ' && json[pos] != '\t' && json[pos] != '\r' && json[pos] != '\n') {
        ++pos;
    }
    return pos > start;
}

// Finds key among the members of the root object only (nested objects are skipped whole).
// On success value_pos points at the first character of the member's value.
bool FindRootMember(const std::string& json, const std::string& key, size_t& value_pos) {
    size_t pos = 0;
    if (json.compare(0, 3, "\xEF\xBB\xBF") == 0) pos = 3; // UTF-8 BOM
    SkipJsonWs(json, pos);
    if (pos >= json.size() || json[pos] != '{') return false;
    ++pos;
    while (true) {
        SkipJsonWs(json, pos);
        if (pos >= json.size() || json[pos] == '}') return false;
        std::string member;
        if (!ParseJsonStringAt(json, pos, member)) return false;
        SkipJsonWs(json, pos);
        if (pos >= json.size() || json[pos] != ':') return false;
        ++pos;
        SkipJsonWs(json, pos);
        if (member == key) {
            value_pos = pos;
            return pos < json.size();
        }
        if (!SkipJsonValue(json, pos)) return false;
        SkipJsonWs(json, pos);
        if (pos < json.size() && json[pos] == ',') {
            ++pos;
            continue;
        }
        return false;
    }
}

} // anonymous namespace

namespace kiosk_import {

bool ExtractJsonStringField(const std::string& json, const std::string& key, std::string& out_val) {
    size_t pos = 0;
    if (!FindRootMember(json, key, pos) || json[pos] != '"') return false;
    return ParseJsonStringAt(json, pos, out_val);
}

bool ExtractJsonBoolField(const std::string& json, const std::string& key, bool& out_val) {
    size_t pos = 0;
    if (!FindRootMember(json, key, pos)) return false;
    if (json.compare(pos, 4, "true") == 0) {
        out_val = true;
        return true;
    }
    if (json.compare(pos, 5, "false") == 0) {
        out_val = false;
        return true;
    }
    return false;
}

bool ExtractJsonObjectArrayField(const std::string& json, const std::string& key, std::vector<std::string>& out_objects) {
    out_objects.clear();
    size_t pos = 0;
    if (!FindRootMember(json, key, pos) || json[pos] != '[') return false;
    ++pos;
    while (true) {
        SkipJsonWs(json, pos);
        if (pos >= json.size()) return false;
        if (json[pos] == ']') return true;
        const size_t start = pos;
        const bool is_object = json[pos] == '{';
        if (!SkipJsonValue(json, pos)) return false;
        if (is_object) out_objects.push_back(json.substr(start, pos - start));
        SkipJsonWs(json, pos);
        if (pos < json.size() && json[pos] == ',') {
            ++pos;
            continue;
        }
        if (pos < json.size() && json[pos] == ']') return true;
        return false;
    }
}

} // namespace kiosk_import

#endif // defined(C_KIOSK)
