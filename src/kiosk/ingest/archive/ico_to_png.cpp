#include "config.h"

#if defined(C_KIOSK)

// ICO -> PNG conversion for harvested game icons.

#include "../archive_importer.h"
#include "../image_crawler.h"
#include "import_util.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

#include <zlib.h>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#include <direct.h>
#else
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

using namespace kiosk_import;

namespace {

uint32_t ReadBe32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

} // anonymous namespace

// A PNG frame is published as-is only when its chunk stream is complete: signature, IHDR first
// (13 bytes, non-zero size), at least one IDAT, every chunk inside the frame with a matching
// CRC, and IEND last. A truncated or corrupt frame is rejected rather than cached as an icon.
bool ArchiveImporter::IsCompletePngStream(const uint8_t* data, size_t size) {
    static const uint8_t kPngSig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    if (!data || size < 8 + 25 + 12 || std::memcmp(data, kPngSig, 8) != 0) return false;
    size_t pos = 8;
    bool first = true;
    bool saw_idat = false;
    while (pos + 12 <= size) {
        const uint32_t len = ReadBe32(data + pos);
        if (len > size - pos - 12) return false;
        const uint8_t* type = data + pos + 4;
        const uint32_t want_crc = ReadBe32(data + pos + 8 + len);
        const uint32_t got_crc = static_cast<uint32_t>(crc32(crc32(0L, Z_NULL, 0), type, static_cast<uInt>(len + 4)));
        if (want_crc != got_crc) return false;
        if (first) {
            if (std::memcmp(type, "IHDR", 4) != 0 || len != 13) return false;
            if (ReadBe32(type + 4) == 0 || ReadBe32(type + 8) == 0) return false;
            first = false;
        } else if (std::memcmp(type, "IDAT", 4) == 0) {
            saw_idat = true;
        } else if (std::memcmp(type, "IEND", 4) == 0) {
            return saw_idat && len == 0;
        }
        pos += 12 + static_cast<size_t>(len);
    }
    return false;
}

bool ArchiveImporter::ExtractIcoToPng(const std::string& ico_path, const std::string& out_png_path) {
    std::vector<uint8_t> data;
    if (!ReadFileToBytes(ico_path, data, 16U * 1024U * 1024U)) return false;
    if (data.size() < 22) return false;

    uint16_t reserved = ReadLe16(data.data());
    uint16_t type = ReadLe16(data.data() + 2);
    uint16_t count = ReadLe16(data.data() + 4);
    if (reserved != 0 || type != 1 || count == 0) return false;
    if (6U + static_cast<size_t>(count) * 16U > data.size()) return false;

    // Pick largest resolution & highest bpp layer
    int best_idx = -1;
    uint64_t best_score = 0;
    for (uint16_t i = 0; i < count; ++i) {
        const uint8_t* ent = data.data() + 6 + i * 16;
        uint32_t w = (ent[0] == 0) ? 256U : ent[0];
        uint32_t h = (ent[1] == 0) ? 256U : ent[1];
        uint16_t bpp = ReadLe16(ent + 6);
        uint32_t sz = ReadLe32(ent + 8);
        uint32_t off = ReadLe32(ent + 12);
        if (sz == 0 || static_cast<uint64_t>(off) + sz > data.size()) continue;
        static const uint8_t kFramePngSig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
        const uint8_t* frame = data.data() + off;
        if (sz >= 8 && std::memcmp(frame, kFramePngSig, 8) == 0 && !IsCompletePngStream(frame, sz)) {
            continue; // Truncated/corrupt PNG frame: fall back to the next-best layer
        }
        uint64_t score = static_cast<uint64_t>(w) * h * 100ULL + bpp;
        if (score > best_score) {
            best_score = score;
            best_idx = static_cast<int>(i);
        }
    }
    if (best_idx < 0) return false;

    const uint8_t* ent = data.data() + 6 + best_idx * 16;
    uint32_t img_sz = ReadLe32(ent + 8);
    uint32_t img_off = ReadLe32(ent + 12);
    const uint8_t* img = data.data() + img_off;

    // Embedded PNG frame (standard for 256x256 Vista+ icons in GOG .ico)
    static const uint8_t kPngSig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    if (img_sz >= 8 && std::memcmp(img, kPngSig, 8) == 0) {
        return WriteBytesToFile(out_png_path, img, img_sz);
    }

    // DIB (BITMAPINFOHEADER) frame
    if (img_sz < 40) return false;
    uint32_t hdr_sz = ReadLe32(img);
    if (hdr_sz < 40 || hdr_sz > img_sz) return false;
    int32_t w = static_cast<int32_t>(ReadLe32(img + 4));
    int32_t h_full = static_cast<int32_t>(ReadLe32(img + 8));
    uint16_t bpp = ReadLe16(img + 14);
    uint32_t comp = ReadLe32(img + 16);
    if (comp != 0 || w <= 0 || w > 512 || h_full <= 0) return false;
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 24 && bpp != 32) return false;
    int h = h_full / 2;
    if (h <= 0 || h > 512) return false;

    uint32_t clr_used = ReadLe32(img + 32);
    uint32_t pal_entries = 0;
    if (bpp <= 8) {
        uint32_t max_pal = 1U << bpp;
        pal_entries = (clr_used > 0 && clr_used <= max_pal) ? clr_used : max_pal;
    }
    size_t pal_bytes = static_cast<size_t>(pal_entries) * 4U;
    if (hdr_sz + pal_bytes > img_sz) return false;

    const uint8_t* palette = img + hdr_sz;
    const uint8_t* xor_bits = palette + pal_bytes;
    size_t xor_stride = ((static_cast<size_t>(w) * bpp + 31U) / 32U) * 4U;
    size_t xor_bytes = xor_stride * static_cast<size_t>(h);
    if (hdr_sz + pal_bytes + xor_bytes > img_sz) return false;

    const uint8_t* and_bits = xor_bits + xor_bytes;
    size_t and_stride = ((static_cast<size_t>(w) + 31U) / 32U) * 4U;
    bool has_and = (hdr_sz + pal_bytes + xor_bytes + and_stride * static_cast<size_t>(h) <= img_sz);

    std::vector<uint8_t> rgba(static_cast<size_t>(w) * static_cast<size_t>(h) * 4U, 0);
    for (int y = 0; y < h; ++y) {
        int src_y = h - 1 - y;
        const uint8_t* xrow = xor_bits + static_cast<size_t>(src_y) * xor_stride;
        const uint8_t* arow = has_and ? (and_bits + static_cast<size_t>(src_y) * and_stride) : nullptr;
        for (int x = 0; x < w; ++x) {
            uint8_t r = 0, g = 0, b = 0, a = 255;
            if (bpp == 32) {
                b = xrow[x * 4 + 0];
                g = xrow[x * 4 + 1];
                r = xrow[x * 4 + 2];
                a = xrow[x * 4 + 3];
            } else if (bpp == 24) {
                b = xrow[x * 3 + 0];
                g = xrow[x * 3 + 1];
                r = xrow[x * 3 + 2];
            } else if (bpp == 8) {
                uint8_t idx = xrow[x];
                if (idx < pal_entries) {
                    b = palette[idx * 4 + 0];
                    g = palette[idx * 4 + 1];
                    r = palette[idx * 4 + 2];
                }
            } else if (bpp == 4) {
                uint8_t byte = xrow[x / 2];
                uint8_t idx = (x & 1) ? (byte & 0x0F) : ((byte >> 4) & 0x0F);
                if (idx < pal_entries) {
                    b = palette[idx * 4 + 0];
                    g = palette[idx * 4 + 1];
                    r = palette[idx * 4 + 2];
                }
            } else if (bpp == 1) {
                uint8_t idx = (xrow[x / 8] >> (7 - (x & 7))) & 1;
                if (idx < pal_entries) {
                    b = palette[idx * 4 + 0];
                    g = palette[idx * 4 + 1];
                    r = palette[idx * 4 + 2];
                }
            }
            if (bpp != 32 && arow) {
                uint8_t mask_bit = (arow[x / 8] >> (7 - (x & 7))) & 1;
                if (mask_bit) a = 0;
            }
            size_t dst = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4U;
            rgba[dst + 0] = r;
            rgba[dst + 1] = g;
            rgba[dst + 2] = b;
            rgba[dst + 3] = a;
        }
    }

    return ImageCrawler::WriteRgbaPng(out_png_path, w, h, rgba);
}

#endif // defined(C_KIOSK)
