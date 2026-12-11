#include "config.h"

#if defined(C_KIOSK)

#include "media_inspector.h"
#include "usb_bridge.h"
#include "../kiosk_host.h"
#include "logging.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <vector>

#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {

// Opens a path read-only without blocking on FIFOs/special files on POSIX.
FILE* OpenRegularFileReadOnly(const std::string& path) {
    if (path.empty()) return nullptr;
#if !defined(_WIN32)
    int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_NOFOLLOW);
    if (fd < 0) return nullptr;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        return nullptr;
    }
    int flags = fcntl(fd, F_GETFL);
    if (flags >= 0) {
        (void)fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
    }
    FILE* fp = fdopen(fd, "rb");
    if (!fp) {
        close(fd);
        return nullptr;
    }
    return fp;
#else
    return KioskHost::OpenFile(path, "rb"); // UTF-8 path (a media pool under a non-ASCII profile)
#endif
}

std::string ToUpperAscii(const std::string& s) {
    std::string out = s;
    for (size_t i = 0; i < out.size(); ++i) {
        out[i] = static_cast<char>(std::toupper(static_cast<unsigned char>(out[i])));
    }
    return out;
}

std::string TrimAsciiLabel(const char* raw, size_t max_len) {
    std::string s;
    s.reserve(max_len);
    for (size_t i = 0; i < max_len; ++i) {
        unsigned char c = static_cast<unsigned char>(raw[i]);
        if (c == 0) {
            break;
        }
        if (c >= 0x20 && c <= 0x7E) {
            s.push_back(static_cast<char>(c));
        } else {
            s.push_back(' ');
        }
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
        s.pop_back();
    }
    size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t')) {
        ++start;
    }
    return s.substr(start);
}

std::string ExtractFilenameStem(const std::string& path) {
    size_t slash = path.find_last_of("/\\");
    std::string fname = (slash == std::string::npos) ? path : path.substr(slash + 1);
    size_t dot = fname.find_last_of('.');
    if (dot != std::string::npos && dot > 0) {
        return fname.substr(0, dot);
    }
    return fname;
}

std::string ExtractExtensionLower(const std::string& path) {
    size_t slash = path.find_last_of("/\\");
    std::string fname = (slash == std::string::npos) ? path : path.substr(slash + 1);
    size_t dot = fname.find_last_of('.');
    if (dot == std::string::npos) {
        return std::string();
    }
    std::string ext = fname.substr(dot);
    for (size_t i = 0; i < ext.size(); ++i) {
        ext[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(ext[i])));
    }
    return ext;
}

std::string ExtractParentDirectory(const std::string& path) {
    size_t slash = path.find_last_of("/\\");
    if (slash == std::string::npos) {
        return std::string();
    }
    return path.substr(0, slash + 1);
}

} // anonymous namespace

uint32_t MediaInspector::ComputeCrc32(const void* data, size_t length) {
    const uint8_t* bytes = static_cast<const uint8_t*>(data);
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < length; ++i) {
        crc ^= static_cast<uint32_t>(bytes[i]);
        for (int bit = 0; bit < 8; ++bit) {
            if (crc & 1u) {
                crc = (crc >> 1) ^ 0xEDB88320u;
            } else {
                crc >>= 1;
            }
        }
    }
    return ~crc;
}

uint32_t MediaInspector::ComputeStringCrc32(const std::string& str) {
    if (str.empty()) {
        return 0u;
    }
    return ComputeCrc32(str.data(), str.size());
}

std::string MediaInspector::ResolvePhysicalStyle(
    const std::string& media_type,
    const std::string& explicit_style,
    const std::string& seed_id_or_path
) {
    if (media_type == "FLOPPY_525_360K" || media_type == "FLOPPY_525_1200K") {
        return "CHARCOAL_525";
    }
    if (media_type == "CDROM_ISO" || media_type == "CDROM_CUE") {
        if (explicit_style == "GOLD_CD") {
            return "GOLD_CD";
        }
        return "JEWEL_CD";
    }

    // 3.5" microfloppy styles
    if (explicit_style == "BEIGE_35" || explicit_style == "BLUE_35" || explicit_style == "BLACK_35") {
        return explicit_style;
    }
    if (!explicit_style.empty() && explicit_style != "AUTO") {
        return "BEIGE_35";
    }

    uint32_t hash = ComputeStringCrc32(seed_id_or_path);
    switch (hash % 3u) {
        case 0:  return "BEIGE_35";
        case 1:  return "BLUE_35";
        default: return "BLACK_35";
    }
}

bool MediaInspector::ExtractFatVolumeLabelFromBytes(const uint8_t* data, size_t size, std::string& out_label) {
    out_label.clear();
    if (!data || size < 512) {
        return false;
    }

    const uint16_t bytes_per_sec = static_cast<uint16_t>(data[0x0B]) |
                                   (static_cast<uint16_t>(data[0x0C]) << 8);
    const uint16_t rsvd_sec = static_cast<uint16_t>(data[0x0E]) |
                              (static_cast<uint16_t>(data[0x0F]) << 8);
    const uint8_t num_fats = data[0x10];
    const uint16_t root_ent_cnt = static_cast<uint16_t>(data[0x11]) |
                                  (static_cast<uint16_t>(data[0x12]) << 8);
    const uint16_t fat_sz_16 = static_cast<uint16_t>(data[0x16]) |
                               (static_cast<uint16_t>(data[0x17]) << 8);

    // 1. Check Root Directory for an explicit Volume Label entry (DIR_Attr == 0x08)
    if (bytes_per_sec >= 128 && bytes_per_sec <= 4096 &&
        rsvd_sec > 0 && num_fats > 0 && fat_sz_16 > 0 && root_ent_cnt > 0) {
        const uint64_t root_dir_offset_u64 =
            (static_cast<uint64_t>(rsvd_sec) + static_cast<uint64_t>(num_fats) * fat_sz_16) * bytes_per_sec;
        if (root_dir_offset_u64 <= static_cast<uint64_t>(size)) {
            for (uint16_t i = 0; i < root_ent_cnt; ++i) {
                const uint64_t entry_ofs_u64 = root_dir_offset_u64 + static_cast<uint64_t>(i) * 32u;
                if (entry_ofs_u64 > static_cast<uint64_t>(size)) {
                    break;
                }
                const size_t entry_ofs = static_cast<size_t>(entry_ofs_u64);
                if (size - entry_ofs < 32u) {
                    break;
                }
                const uint8_t first_byte = data[entry_ofs];
                if (first_byte == 0x00) {
                    break; // End of root directory
                }
                if (first_byte == 0xE5) {
                    continue; // Deleted entry
                }
                const uint8_t attr = data[entry_ofs + 11];
                if (attr == 0x0F) {
                    continue; // LFN entry
                }
                if ((attr & 0x08) != 0 && (attr & 0x10) == 0) {
                    std::string candidate = TrimAsciiLabel(reinterpret_cast<const char*>(data + entry_ofs), 11);
                    if (!candidate.empty() && ToUpperAscii(candidate) != "NO NAME") {
                        out_label = candidate;
                        return true;
                    }
                }
            }
        }
    }

    // 2. Fallback to FAT12/16 Extended BPB Volume Label at offset 0x2B (when BootSig at 0x26 is 0x28 or 0x29)
    if (data[0x26] == 0x28 || data[0x26] == 0x29) {
        std::string bpb_label = TrimAsciiLabel(reinterpret_cast<const char*>(data + 0x2B), 11);
        if (!bpb_label.empty() && ToUpperAscii(bpb_label) != "NO NAME") {
            out_label = bpb_label;
            return true;
        }
    }

    // 3. Fallback to FAT32 Extended BPB Volume Label at offset 0x47 (when BootSig at 0x42 is 0x28 or 0x29)
    if (root_ent_cnt == 0 && fat_sz_16 == 0 && (data[0x42] == 0x28 || data[0x42] == 0x29)) {
        std::string fat32_label = TrimAsciiLabel(reinterpret_cast<const char*>(data + 0x47), 11);
        if (!fat32_label.empty() && ToUpperAscii(fat32_label) != "NO NAME") {
            out_label = fat32_label;
            return true;
        }
    }

    return false;
}

bool MediaInspector::ReadElToritoBootMediaType(const std::string& iso_path, int& out_media_type) {
    out_media_type = -1;
    if (iso_path.empty()) return false;
    FILE* fp = OpenRegularFileReadOnly(iso_path);
    if (!fp) return false;
    auto read_sector = [fp](uint32_t lba, uint8_t* out) -> bool {
        const unsigned long long offset = static_cast<unsigned long long>(lba) * 2048ULL;
        if (offset > 0x7FFFFFFFULL) return false; // Catalogs sit near the start; fseek takes a long
        return std::fseek(fp, static_cast<long>(offset), SEEK_SET) == 0 &&
               std::fread(out, 1, 2048, fp) == 2048;
    };

    // Volume descriptors run from sector 16 to the terminator (type 0xFF); the boot record is type 0
    uint8_t sector[2048];
    uint32_t catalog_lba = 0;
    for (uint32_t lba = 16; lba < 16 + 32 && catalog_lba == 0; ++lba) {
        if (!read_sector(lba, sector) || std::memcmp(sector + 1, "CD001", 5) != 0) break;
        if (sector[0] == 0xFF) break;
        if (sector[0] == 0x00 && std::memcmp(sector + 7, "EL TORITO SPECIFICATION", 23) == 0) {
            catalog_lba = static_cast<uint32_t>(sector[0x47]) | (static_cast<uint32_t>(sector[0x48]) << 8) |
                          (static_cast<uint32_t>(sector[0x49]) << 16) | (static_cast<uint32_t>(sector[0x4A]) << 24);
        }
    }
    if (catalog_lba == 0 || !read_sector(catalog_lba, sector)) {
        std::fclose(fp);
        return false;
    }
    std::fclose(fp);

    // Same walk as DOSBox-X's BOOT (dos_programs.cpp): validation/section headers set the
    // platform; the first bootable (0x88) entry under an x86 header is the one booted.
    int platform = -1;
    for (int i = 0; i < 2048 / 32; ++i) {
        const uint8_t* e = sector + i * 32;
        bool all_zero = true;
        for (int k = 0; k < 32 && all_zero; ++k) all_zero = (e[k] == 0);
        if (all_zero) break;
        if (e[0] == 0x01 || e[0] == 0x90 || e[0] == 0x91) {
            platform = e[1];
        } else if (e[0] == 0x88 && platform == 0x00) {
            out_media_type = e[1] & 0x0F;
            return true;
        }
    }
    return false;
}

bool MediaInspector::ExtractIso9660VolumeLabelFromFile(const std::string& file_path, std::string& out_label) {
    out_label.clear();
    if (file_path.empty()) {
        return false;
    }

    FILE* fp = OpenRegularFileReadOnly(file_path);
    if (!fp) {
        return false;
    }

    // Probe candidate sector 16 offsets:
    // - 0x8000: Standard 2048-byte cooked ISO9660 sector 16 (16 * 2048)
    // - 0x9310: Raw 2352-byte Mode 1 BIN sector 16 (16 * 2352 + 16)
    // - 0x9318: Raw 2352-byte Mode 2 Form 1 BIN sector 16 (16 * 2352 + 24)
    const long candidate_offsets[3] = { 0x8000L, 0x9310L, 0x9318L };
    uint8_t pvd_header[72];

    for (size_t i = 0; i < 3; ++i) {
        if (std::fseek(fp, candidate_offsets[i], SEEK_SET) == 0) {
            if (std::fread(pvd_header, 1, sizeof(pvd_header), fp) == sizeof(pvd_header)) {
                if (pvd_header[0] == 0x01 && std::memcmp(pvd_header + 1, "CD001", 5) == 0) {
                    std::string label = TrimAsciiLabel(reinterpret_cast<const char*>(pvd_header + 40), 32);
                    std::fclose(fp);
                    if (!label.empty()) {
                        out_label = label;
                        return true;
                    }
                    return false;
                }
            }
        }
    }

    std::fclose(fp);
    return false;
}

namespace {

bool ReadLogicalLine(FILE* fp, std::string& out_line) {
    out_line.clear();
    char buf[1024];
    bool got_any = false;
    while (std::fgets(buf, sizeof(buf), fp) != nullptr) {
        got_any = true;
        out_line.append(buf);
        if (!out_line.empty() && out_line.back() == '\n') {
            break;
        }
    }
    while (!out_line.empty() && (out_line.back() == '\n' || out_line.back() == '\r')) {
        out_line.pop_back();
    }
    return got_any;
}

// One line as DOSBox-X's CUE loader reads it (LoadCueSheet: std::getline into a 512-byte buffer,
// split on '\n' only, so a '\r' before it is kept as on POSIX). Returns 1 for a line, 0 at end of
// file, -1 for a line the loader would reject as too long.
int ReadLoaderCueLine(FILE* fp, std::string& out_line) {
    out_line.clear();
    bool got_any = false;
    int c;
    while ((c = std::fgetc(fp)) != EOF) {
        got_any = true;
        if (c == '\n') return 1;
        if (out_line.size() >= 511) return -1;
        out_line.push_back(static_cast<char>(c));
    }
    return got_any ? 1 : 0;
}

} // anonymous namespace

bool MediaInspector::ExtractCueReferencedFiles(
    const std::string& cue_path,
    std::vector<std::string>& out_raw_names,
    std::vector<std::string>& out_resolved_paths,
    const std::string& names_relative_to
) {
    out_raw_names.clear();
    out_resolved_paths.clear();
    if (cue_path.empty()) return false;

    FILE* fp = OpenRegularFileReadOnly(cue_path);
    if (!fp) return false;

    // A sheet is a few hundred bytes; refuse a huge one rather than read it into memory
    const long kMaxCueBytes = 1024L * 1024L;
    if (std::fseek(fp, 0, SEEK_END) != 0 || std::ftell(fp) < 0 || std::ftell(fp) > kMaxCueBytes ||
        std::fseek(fp, 0, SEEK_SET) != 0) {
        std::fclose(fp);
        return false;
    }

    std::vector<std::string> names;
    std::string line;

    // 1. The name DOSBox-X's loader takes (LoadCueSheet and GetCueString): the line up to its first
    //    NUL (what istringstream(buf) sees), FILE as its first token, then the next token, quoted
    //    or not. A token that opens a quote without closing it is re-read up to the next quote.
    int got;
    while ((got = ReadLoaderCueLine(fp, line)) > 0) {
        const size_t nul = line.find('\0');
        if (nul != std::string::npos) line.resize(nul);
        std::istringstream tokens(line);
        std::string command;
        tokens >> command;
        if (ToUpperAscii(command) != "FILE") continue;
        const std::streampos name_pos = tokens.tellg();
        std::string name;
        tokens >> name;
        if (name.empty()) continue;
        if (name[0] == '"') {
            if (name.size() >= 2 && name[name.size() - 1] == '"') {
                name = name.substr(1, name.size() - 2);
            } else {
                // GetCueString reads up to two quotes through 256-byte buffers; a longer segment
                // would be cut short there, so refuse it rather than guess the name
                const size_t start = (name_pos == std::streampos(-1)) ? line.size()
                                                                      : static_cast<size_t>(name_pos);
                const size_t open = line.find('"', start);
                const size_t close = (open == std::string::npos) ? std::string::npos
                                                                 : line.find('"', open + 1);
                const size_t end = (close == std::string::npos) ? line.size() : close;
                if (open == std::string::npos || open - start >= 255 || end - open - 1 >= 255) {
                    got = -1;
                    break;
                }
                name = line.substr(open + 1, end - open - 1);
                // Read to the end of a CRLF line, the name keeps its '\r' on POSIX but not in
                // Windows text mode: check both
                if (!name.empty() && name[name.size() - 1] == '\r') {
                    names.push_back(name.substr(0, name.size() - 1));
                }
            }
        }
        if (!name.empty()) names.push_back(name);
    }
    if (got < 0) {
        std::fclose(fp);
        return false;
    }

    // 2. The first quoted string after a FILE word anywhere on a line, read the way the label
    //    reader (DetectCueSheetRedbookAudio) reads lines: every name it can open is checked too
    std::rewind(fp);
    while (ReadLogicalLine(fp, line)) {
        std::string upper = ToUpperAscii(line);
        size_t file_pos = upper.find("FILE");
        if (file_pos != std::string::npos &&
            (file_pos == 0 || std::isspace(static_cast<unsigned char>(upper[file_pos - 1])))) {
            size_t q1 = line.find('"', file_pos + 4);
            if (q1 != std::string::npos) {
                size_t q2 = line.find('"', q1 + 1);
                if (q2 != std::string::npos && q2 > q1 + 1) {
                    names.push_back(line.substr(q1 + 1, q2 - q1 - 1));
                }
            }
        }
    }
    std::fclose(fp);

    const std::string parent_dir = ExtractParentDirectory(names_relative_to.empty() ? cue_path : names_relative_to);
    for (size_t i = 0; i < names.size(); ++i) {
        const std::string& raw = names[i];
        if (std::find(out_raw_names.begin(), out_raw_names.end(), raw) != out_raw_names.end()) continue;
        out_raw_names.push_back(raw);
        if (raw.find(':') != std::string::npos || (!raw.empty() && (raw[0] == '/' || raw[0] == '\\'))) {
            out_resolved_paths.push_back(raw);
        } else {
            out_resolved_paths.push_back(parent_dir + raw);
        }
    }
    return true;
}

bool MediaInspector::DetectCueSheetRedbookAudio(const std::string& cue_path, std::string& out_first_bin_path) {
    out_first_bin_path.clear();
    if (cue_path.empty()) {
        return false;
    }

    FILE* fp = OpenRegularFileReadOnly(cue_path);
    if (!fp) {
        return false;
    }

    const std::string parent_dir = ExtractParentDirectory(cue_path);
    bool has_audio = false;
    std::string line;

    while (ReadLogicalLine(fp, line)) {
        std::string upper = ToUpperAscii(line);

        // Parse FILE "<filename>" BINARY
        if (out_first_bin_path.empty()) {
            size_t file_pos = upper.find("FILE");
            if (file_pos != std::string::npos &&
                (file_pos == 0 || std::isspace(static_cast<unsigned char>(upper[file_pos - 1])))) {
                size_t q1 = line.find('"', file_pos + 4);
                if (q1 != std::string::npos) {
                    size_t q2 = line.find('"', q1 + 1);
                    if (q2 != std::string::npos && q2 > q1 + 1) {
                        std::string rel = line.substr(q1 + 1, q2 - q1 - 1);
                        if (rel.find(':') != std::string::npos || (!rel.empty() && (rel[0] == '/' || rel[0] == '\\'))) {
                            out_first_bin_path = rel;
                        } else {
                            out_first_bin_path = parent_dir + rel;
                        }
                    }
                }
            }
        }

        // Check for TRACK <N> AUDIO
        std::istringstream iss(upper);
        std::string tok1, tok2, tok3;
        if (iss >> tok1 >> tok2 >> tok3) {
            if (tok1 == "TRACK" && tok3 == "AUDIO") {
                has_audio = true;
            }
        }
    }

    std::fclose(fp);
    return has_audio;
}

std::string MediaInspector::HumanReadableMediaTypeBadge(const std::string& media_type) {
    if (media_type == "FLOPPY_525_360K")  return "5.25\" 360KB DD";
    if (media_type == "FLOPPY_525_1200K") return "5.25\" 1.2MB HD";
    if (media_type == "FLOPPY_35_720K")   return "3.5\" 720KB DD";
    if (media_type == "FLOPPY_35_1440K")  return "3.5\" 1.44MB HD";
    if (media_type == "FLOPPY_35_2880K")  return "3.5\" 2.88MB ED";
    if (media_type == "CDROM_ISO")        return "CD-ROM ISO9660";
    if (media_type == "CDROM_CUE")        return "CD-ROM BIN/CUE";
    if (media_type == "HDD_IMG")          return "Fixed Disk";
    return "3.5\" 1.44MB HD";
}

bool MediaInspector::InspectMediaFile(const KioskUsbBridge& usb, const std::string& file_path, InspectedMediaInfo& out_info) {
    out_info = InspectedMediaInfo();
    if (file_path.empty()) {
        return false;
    }

    out_info.label_title = ExtractFilenameStem(file_path);
    const std::string ext = ExtractExtensionLower(file_path);

    if (ext == ".cue") {
        out_info.media_type = "CDROM_CUE";
        out_info.physical_style = "JEWEL_CD";
        std::string first_bin_path;
        out_info.has_redbook_audio = DetectCueSheetRedbookAudio(file_path, first_bin_path);

        FILE* fp = OpenRegularFileReadOnly(file_path);
        if (!fp) {
            return false;
        }
        std::fseek(fp, 0, SEEK_END);
        long sz = std::ftell(fp);
        std::fclose(fp);
        if (sz > 0) {
            out_info.file_size_bytes = static_cast<uint64_t>(sz);
        }

        if (!first_bin_path.empty()) {
            // If this CUE sheet lives on a removable volume (active, or being scanned at mount),
            // ensure its referenced files are also contained
            bool allow_bin_read = true;
            if (usb.IsOnRemovableMountForInspection(file_path)) {
                allow_bin_read = usb.IsPathContainedInRemovableMountForInspection(file_path);
                if (!allow_bin_read) {
                    LOG_MSG("KIOSK: CUE sheet %s references files outside its removable volume; volume label not read.",
                            file_path.c_str());
                }
            }
            if (allow_bin_read) {
                ExtractIso9660VolumeLabelFromFile(first_bin_path, out_info.volume_label);
            }
        }
        out_info.label_subtitle = out_info.has_redbook_audio
                                      ? "CD-ROM + Redbook Audio"
                                      : HumanReadableMediaTypeBadge(out_info.media_type);
        if (!out_info.volume_label.empty() && out_info.label_title.empty()) {
            out_info.label_title = out_info.volume_label;
        }
        return true;
    }

    FILE* fp = OpenRegularFileReadOnly(file_path);
    if (!fp) {
        return false;
    }

#if defined(_WIN32)
    if (_fseeki64(fp, 0, SEEK_END) != 0) {
        std::fclose(fp);
        return false;
    }
    const int64_t file_sz = _ftelli64(fp);
#else
    if (fseeko(fp, 0, SEEK_END) != 0) {
        std::fclose(fp);
        return false;
    }
    const int64_t file_sz = static_cast<int64_t>(ftello(fp));
#endif
    if (file_sz < 0) {
        std::fclose(fp);
        return false;
    }
    out_info.file_size_bytes = static_cast<uint64_t>(file_sz);

    if (ext == ".iso" || ext == ".bin" || out_info.file_size_bytes > 4u * 1024u * 1024u) {
        std::fclose(fp);
        out_info.media_type = (ext == ".bin") ? "CDROM_CUE" : "CDROM_ISO";
        out_info.physical_style = "JEWEL_CD";
        ExtractIso9660VolumeLabelFromFile(file_path, out_info.volume_label);
        out_info.label_subtitle = HumanReadableMediaTypeBadge(out_info.media_type);
        return true;
    }

    // Read up to 64 KB to inspect FAT12/16 BPB & Root Directory
    const size_t probe_len = static_cast<size_t>(std::min<uint64_t>(out_info.file_size_bytes, 65536u));
    std::vector<uint8_t> header_buf(probe_len, 0);
    std::fseek(fp, 0, SEEK_SET);
    size_t got = std::fread(header_buf.data(), 1, probe_len, fp);
    std::fclose(fp);

    if (got >= 512) {
        ExtractFatVolumeLabelFromBytes(header_buf.data(), got, out_info.volume_label);
    }

    const uint64_t kb = out_info.file_size_bytes / 1024u;
    if (kb <= 400u) {
        out_info.media_type = "FLOPPY_525_360K";
        out_info.physical_style = "CHARCOAL_525";
    } else if (kb <= 800u) {
        out_info.media_type = "FLOPPY_35_720K";
        out_info.physical_style = ResolvePhysicalStyle(out_info.media_type, "", file_path);
    } else if (kb <= 1240u) {
        out_info.media_type = "FLOPPY_525_1200K";
        out_info.physical_style = "CHARCOAL_525";
    } else if (kb <= 1920u) {
        out_info.media_type = "FLOPPY_35_1440K";
        out_info.physical_style = ResolvePhysicalStyle(out_info.media_type, "", file_path);
    } else {
        out_info.media_type = "FLOPPY_35_2880K";
        out_info.physical_style = "BLACK_35";
    }

    out_info.label_subtitle = HumanReadableMediaTypeBadge(out_info.media_type);
    return true;
}

#endif // defined(C_KIOSK)
