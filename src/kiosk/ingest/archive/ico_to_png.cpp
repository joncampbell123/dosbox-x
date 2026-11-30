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
#include <vector>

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

const uint32_t kAdam7Sx[7] = {0, 4, 0, 2, 0, 1, 0};
const uint32_t kAdam7Sy[7] = {0, 0, 4, 0, 2, 0, 1};
const uint32_t kAdam7Dx[7] = {8, 8, 4, 4, 2, 2, 1};
const uint32_t kAdam7Dy[7] = {8, 8, 8, 4, 4, 2, 2};

// Icon frames are at most 256x256 RGBA16 (~513 KiB of filtered data); 4 MiB is generous and
// bounds the work any one frame can cost.
const uint64_t kMaxPngRawBytes = 4ULL * 1024ULL * 1024ULL;

uint32_t PngChannels(uint8_t color) {
    switch (color) {
        case 2: return 3;
        case 4: return 2;
        case 6: return 4;
        default: return 1; // 0 (grey), 3 (palette)
    }
}

bool PngDepthValid(uint8_t depth, uint8_t color) {
    switch (color) {
        case 0: return depth == 1 || depth == 2 || depth == 4 || depth == 8 || depth == 16;
        case 3: return depth == 1 || depth == 2 || depth == 4 || depth == 8;
        case 2: case 4: case 6: return depth == 8 || depth == 16;
        default: return false;
    }
}

// The scanline lengths (filter byte included) the IHDR describes, in stream order: one run per
// Adam7 pass when interlaced. False when the parameters are invalid or exceed kMaxPngRawBytes.
bool PngScanlineLayout(uint32_t width, uint32_t height, uint8_t depth, uint8_t color, uint8_t interlace,
                       std::vector<uint32_t>& out_rows, uint64_t& out_total) {
    out_rows.clear();
    out_total = 0;
    // Icons are far smaller; the cap also keeps every product well inside 64 bits
    if (width == 0 || height == 0 || width > 65535u || height > 65535u || interlace > 1) return false;
    if (!PngDepthValid(depth, color)) return false;
    const uint64_t bits_per_pixel = static_cast<uint64_t>(PngChannels(color)) * depth;
    auto add_pass = [&](uint64_t w, uint64_t h) {
        if (w == 0 || h == 0) return true;
        const uint64_t row = 1 + (w * bits_per_pixel + 7) / 8;
        out_total += row * h;
        if (out_total > kMaxPngRawBytes) return false;
        out_rows.insert(out_rows.end(), static_cast<size_t>(h), static_cast<uint32_t>(row));
        return true;
    };
    if (interlace == 0) return add_pass(width, height);
    for (int p = 0; p < 7; ++p) {
        const uint64_t pw = (width > kAdam7Sx[p]) ? (width - kAdam7Sx[p] + kAdam7Dx[p] - 1) / kAdam7Dx[p] : 0;
        const uint64_t ph = (height > kAdam7Sy[p]) ? (height - kAdam7Sy[p] + kAdam7Dy[p] - 1) / kAdam7Dy[p] : 0;
        if (!add_pass(pw, ph)) return false;
    }
    return out_total > 0;
}

// Inflates the concatenated IDAT data in fixed-size pieces (no image-sized buffer) and checks
// that it decodes to exactly the scanline layout, with a filter type 0..4 on every scanline.
// Bytes after the end of the zlib stream are ignored, as PNG decoders do.
bool PngImageDataValid(const std::vector<uint8_t>& zdata, const std::vector<uint32_t>& rows, uint64_t total) {
    if (zdata.empty()) return false;
    z_stream zs;
    std::memset(&zs, 0, sizeof(zs));
    if (inflateInit(&zs) != Z_OK) return false;
    zs.next_in = const_cast<Bytef*>(zdata.data());
    zs.avail_in = static_cast<uInt>(zdata.size());

    std::vector<uint8_t> buf(64 * 1024); // Heap: job-worker threads may have small stacks (musl)
    uint64_t produced = 0;
    size_t row_idx = 0;
    uint64_t row_left = 0; // Bytes left in the current scanline; 0 = next byte is a filter byte
    bool ok = true;
    bool ended = false;
    while (ok && !ended) {
        zs.next_out = buf.data();
        zs.avail_out = static_cast<uInt>(buf.size());
        const int zr = inflate(&zs, Z_NO_FLUSH);
        const size_t got = buf.size() - zs.avail_out;
        produced += got;
        if (produced > total) {
            ok = false;
            break;
        }
        for (size_t i = 0; i < got; ++i) {
            if (row_left == 0) {
                if (row_idx >= rows.size() || buf[i] > 4) { ok = false; break; }
                row_left = rows[row_idx++];
            }
            --row_left;
        }
        if (zr == Z_STREAM_END) {
            ended = true;
        } else if (zr != Z_OK || (got == 0 && zs.avail_in == 0)) {
            ok = false; // Corrupt data, or input exhausted before the stream ended
        }
    }
    inflateEnd(&zs);
    return ok && ended && produced == total && row_idx == rows.size() && row_left == 0;
}

} // anonymous namespace

// A PNG frame is published only when it would decode:
// - signature, then exactly one IHDR, first, with valid size/depth/colour/interlace;
// - every chunk inside the frame with a matching CRC;
// - PLTE (required for palette images, forbidden for grey) before the image data, with 1..256
//   entries and no more than the bit depth can index;
// - one contiguous run of IDAT chunks whose zlib stream inflates to exactly the size the IHDR
//   implies, with a valid filter byte on every scanline;
// - no critical chunk other than IHDR/PLTE/IDAT/IEND (unknown ancillary chunks are skipped);
// - IEND. Bytes after IEND are not part of the stream (out_stream_size excludes them).
bool ArchiveImporter::IsCompletePngStream(const uint8_t* data, size_t size, size_t* out_stream_size) {
    static const uint8_t kPngSig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    if (out_stream_size) *out_stream_size = 0;
    if (!data || size < 8 + 25 + 12 || std::memcmp(data, kPngSig, 8) != 0) return false;

    size_t pos = 8;
    bool first = true;
    bool saw_plte = false;
    bool idat_open = false;   // Inside the (single) run of IDAT chunks
    bool idat_closed = false; // A non-IDAT chunk followed the run
    uint32_t width = 0, height = 0;
    uint8_t depth = 0, color = 0, interlace = 0;
    std::vector<uint8_t> zdata;
    while (pos + 12 <= size) {
        const uint32_t len = ReadBe32(data + pos);
        if (len > size - pos - 12) return false;
        const uint8_t* type = data + pos + 4;
        const uint8_t* body = type + 4;
        const uint32_t want_crc = ReadBe32(data + pos + 8 + len);
        const uint32_t got_crc = static_cast<uint32_t>(crc32(crc32(0L, Z_NULL, 0), type, static_cast<uInt>(len + 4)));
        if (want_crc != got_crc) return false;
        const bool is_idat = std::memcmp(type, "IDAT", 4) == 0;
        if (first) {
            if (std::memcmp(type, "IHDR", 4) != 0 || len != 13) return false;
            width = ReadBe32(body);
            height = ReadBe32(body + 4);
            depth = body[8];
            color = body[9];
            interlace = body[12];
            if (body[10] != 0 || body[11] != 0) return false; // compression / filter method
            first = false;
        } else if (std::memcmp(type, "IHDR", 4) == 0) {
            return false; // Only one IHDR
        } else if (is_idat) {
            if (idat_closed) return false; // IDAT chunks must be consecutive
            idat_open = true;
            zdata.insert(zdata.end(), body, body + len);
        } else {
            if (idat_open) {
                idat_open = false;
                idat_closed = true;
            }
            if (std::memcmp(type, "PLTE", 4) == 0) {
                const uint32_t entries = len / 3;
                if (saw_plte || idat_closed || color == 0 || color == 4) return false;
                if (len == 0 || len % 3 != 0 || entries > 256) return false;
                if (color == 3 && (depth > 8 || entries > (1u << depth))) return false;
                saw_plte = true;
            } else if (std::memcmp(type, "IEND", 4) == 0) {
                if (len != 0 || !idat_closed || (color == 3 && !saw_plte)) return false;
                std::vector<uint32_t> rows;
                uint64_t total = 0;
                if (!PngScanlineLayout(width, height, depth, color, interlace, rows, total)) return false;
                if (!PngImageDataValid(zdata, rows, total)) return false;
                if (out_stream_size) *out_stream_size = pos + 12;
                return true;
            } else {
                // Chunk types are four ASCII letters. Bit 5 of the first byte clear (uppercase)
                // marks a critical chunk, which a decoder must not skip; unknown ancillary
                // chunks (lowercase first letter) are ignored, as decoders do.
                for (int c = 0; c < 4; ++c) {
                    const uint8_t ch = type[c];
                    if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z'))) return false;
                }
                if ((type[0] & 0x20) == 0) return false; // Unknown critical chunk
            }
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

    // Pick largest resolution & highest bpp layer. PNG frames are validated by offset: the
    // result does not depend on bytes after IEND, so a frame that validated is valid for any
    // declared size covering its stream, and one that failed is retried only with a larger
    // size. At most kMaxPngValidations frames are inflated per ICO, so no directory layout can
    // multiply the work.
    static const int kMaxPngValidations = 16;
    struct PngCheck {
        size_t stream_size = 0;    // > 0: valid PNG of this length through IEND
        uint32_t max_failed = 0;   // Largest declared size that failed validation
    };
    std::map<uint32_t, PngCheck> png_checked;
    int png_validations = 0;
    int best_idx = -1;
    uint64_t best_score = 0;
    size_t best_png_size = 0; // Stream length through IEND when the chosen layer is a PNG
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
        size_t png_size = 0;
        if (sz >= 8 && std::memcmp(frame, kFramePngSig, 8) == 0) {
            PngCheck& chk = png_checked[off];
            if (chk.stream_size > 0) {
                png_size = (sz >= chk.stream_size) ? chk.stream_size : 0;
            } else if (sz > chk.max_failed && png_validations < kMaxPngValidations) {
                ++png_validations;
                size_t stream_size = 0;
                if (IsCompletePngStream(frame, sz, &stream_size)) {
                    chk.stream_size = stream_size;
                    png_size = stream_size;
                } else {
                    chk.max_failed = sz;
                }
            }
            if (png_size == 0) continue; // Truncated/corrupt/unchecked PNG frame: fall back to the next-best layer
        }
        uint64_t score = static_cast<uint64_t>(w) * h * 100ULL + bpp;
        if (score > best_score) {
            best_score = score;
            best_idx = static_cast<int>(i);
            best_png_size = png_size;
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
        // Validated during selection; drop any bytes after IEND
        if (best_png_size == 0) return false;
        return WriteBytesToFile(out_png_path, img, best_png_size);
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
