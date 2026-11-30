#include "config.h"

#if defined(C_KIOSK)

#include "view_disk_caddy.h"
#include "../ingest/media_inspector.h"
#include "imgui.h"
#include <cstdio>
#include <cstring>
#include <cctype>
#include <cmath>
#include <algorithm>
#include <fstream>
#include <sstream>

namespace {

std::string ExtractFilenameStem(const std::string& path) {
    size_t slash = path.find_last_of("/\\");
    std::string fname = (slash == std::string::npos) ? path : path.substr(slash + 1);
    size_t dot = fname.find_last_of('.');
    if (dot != std::string::npos && dot > 0) {
        return fname.substr(0, dot);
    }
    return fname;
}

std::string TruncateWithEllipsis(const std::string& text, size_t max_chars) {
    if (text.size() <= max_chars || max_chars < 4) {
        return text;
    }
    return text.substr(0, max_chars - 2) + "..";
}

} // anonymous namespace

DiskCaddyView& DiskCaddyView::GetInstance() {
    static DiskCaddyView instance;
    return instance;
}

float DiskCaddyView::ComputeStickerAngleJitterDeg(const std::string& seed_id_or_path) {
    if (seed_id_or_path.empty()) {
        return 0.0f;
    }
    uint32_t hash = MediaInspector::ComputeStringCrc32(seed_id_or_path);
    float normalized = static_cast<float>(hash & 0xFFFFu) / 65535.0f; // [0.0, 1.0]
    float angle = -0.8f + (normalized * 1.6f);
    if (angle < -0.8f) angle = -0.8f;
    if (angle > 0.8f) angle = 0.8f;
    return angle;
}

std::string DiskCaddyView::DeriveDefaultMediaGroup(const std::string& file_path) {
    if (file_path.empty()) return "";
    size_t last_sep = file_path.find_last_of("/\\");
    if (last_sep == std::string::npos || last_sep == 0) return "";
    std::string parent = file_path.substr(0, last_sep);
    while (parent.size() > 1 && (parent.back() == '/' || parent.back() == '\\')) {
        parent.pop_back();
    }
    // Skip bare drive root like "C:"
    if (parent.size() <= 2 && parent.size() >= 2 && parent[1] == ':') return "";

    size_t prev_sep = parent.find_last_of("/\\");
    std::string folder = (prev_sep == std::string::npos) ? parent : parent.substr(prev_sep + 1);
    if (folder.empty()) return "";

    // Ignore generic host/staging directory names so standalone images stay cleanly Ungrouped
    std::string low = folder;
    for (size_t i = 0; i < low.size(); ++i) {
        low[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(low[i])));
    }
    if (low == "media_pool" || low == "downloads" || low == "desktop" ||
        low == "temp" || low == "tmp" || low == "documents") {
        return "";
    }
    return folder;
}

std::string DiskCaddyView::FormatMediaDisplayName(const MediaPoolRecord& media) {
    const std::string title = !media.label_title.empty()
                                  ? media.label_title
                                  : (!media.volume_label.empty()
                                         ? media.volume_label
                                         : ExtractFilenameStem(media.file_path));
    if (!media.media_group.empty()) {
        return "[" + media.media_group + "] " + title;
    }
    return title;
}

void DiskCaddyView::DrawStickerTypography(
    ImDrawList* draw_list,
    float lx,
    float ly,
    float lw,
    float lh,
    const DiskCardRenderParams& params,
    uint32_t seed_hash
) {
    if (!draw_list) return;

    // Era-colored top stripe on paper sticker
    ImU32 stripe_col = IM_COL32(180, 68, 42, 255); // Warm rust-red
    if (params.media.media_type == "FLOPPY_35_1440K" || params.media.media_type == "FLOPPY_35_2880K") {
        stripe_col = IM_COL32(42, 108, 178, 255); // High-density blue stripe
    } else if (params.media.media_type == "CDROM_ISO" || params.media.media_type == "CDROM_CUE") {
        stripe_col = IM_COL32(36, 138, 130, 255); // Teal CD booklet stripe
    } else if ((seed_hash & 1u) != 0u) {
        stripe_col = IM_COL32(204, 132, 34, 255); // Amber stripe
    }

    const float stripe_h = std::max(10.0f, lh * 0.20f);
    draw_list->AddRectFilled(ImVec2(lx, ly), ImVec2(lx + lw, ly + stripe_h), stripe_col, 3.0f);

    // Header badge text inside stripe: Media Group (if set) or Target Drive & Slot
    std::string stripe_text;
    if (!params.media.media_group.empty()) {
        stripe_text = TruncateWithEllipsis(params.media.media_group, 18);
    } else {
        char header_buf[48];
        std::snprintf(header_buf, sizeof(header_buf), "%s: DISK #%d",
                      params.target_drive.empty() ? "A" : params.target_drive.c_str(),
                      params.slot_order);
        stripe_text = header_buf;
    }
    draw_list->AddText(ImVec2(lx + 5.0f, ly + 1.0f), IM_COL32(255, 250, 240, 255), stripe_text.c_str());

    // Optional ruled lines for DOT_MATRIX / HANDWRITTEN styles
    if (params.media.label_font_style != "PRINTED_OEM") {
        const ImU32 rule_col = IM_COL32(205, 198, 180, 180);
        for (float ry = ly + stripe_h + 15.0f; ry < ly + lh - 4.0f; ry += 14.0f) {
            draw_list->AddLine(ImVec2(lx + 4.0f, ry), ImVec2(lx + lw - 4.0f, ry), rule_col, 1.0f);
        }
    }

    // Primary Title (Line 1)
    std::string title = params.media.label_title;
    if (title.empty()) {
        title = !params.media.volume_label.empty()
                    ? params.media.volume_label
                    : ExtractFilenameStem(params.media.file_path);
    }
    title = TruncateWithEllipsis(title, 18);

    ImU32 ink_col = IM_COL32(28, 30, 36, 255);
    if (params.media.label_font_style == "HANDWRITTEN") {
        ink_col = IM_COL32(24, 48, 128, 255); // Ballpoint blue ink
    }
    draw_list->AddText(ImVec2(lx + 5.0f, ly + stripe_h + 3.0f), ink_col, title.c_str());

    // Subtitle / Geometry (Line 2)
    std::string subtitle = params.media.label_subtitle;
    if (subtitle.empty()) {
        subtitle = MediaInspector::HumanReadableMediaTypeBadge(params.media.media_type);
    }
    subtitle = TruncateWithEllipsis(subtitle, 20);
    draw_list->AddText(ImVec2(lx + 5.0f, ly + stripe_h + 17.0f), IM_COL32(82, 84, 90, 255), subtitle.c_str());

    // Volume Label (Line 3, if present)
    if (!params.media.volume_label.empty() && lh >= 52.0f) {
        std::string vol = "VOL: " + TruncateWithEllipsis(params.media.volume_label, 14);
        draw_list->AddText(ImVec2(lx + 5.0f, ly + stripe_h + 31.0f), IM_COL32(65, 92, 65, 255), vol.c_str());
    }
}

void DiskCaddyView::DrawFloppy525(
    ImDrawList* draw_list,
    float x,
    float y,
    float w,
    float h,
    const DiskCardRenderParams& params,
    uint32_t seed_hash
) {
    // Layer 1: Flexible 5.25" Charcoal outer jacket with subtle border
    const ImU32 jacket_col = IM_COL32(38, 40, 44, 255);
    const ImU32 jacket_border = IM_COL32(72, 76, 82, 255);
    draw_list->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), jacket_col, 4.0f);
    draw_list->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), jacket_border, 4.0f, 0, 1.5f);

    // Layer 2: Hardware details
    // Right-edge write-protect notch
    const float notch_y = y + h * 0.24f;
    const float notch_h = 12.0f;
    const float notch_w = 7.0f;
    if (params.media.is_write_protected) {
        // Metallic silver write-protect adhesive tab covering the notch
        draw_list->AddRectFilled(
            ImVec2(x + w - notch_w - 2.0f, notch_y - 1.0f),
            ImVec2(x + w, notch_y + notch_h + 1.0f),
            IM_COL32(198, 204, 212, 255),
            1.0f
        );
    } else {
        // Open dark cutout notch on right edge
        draw_list->AddRectFilled(
            ImVec2(x + w - notch_w, notch_y),
            ImVec2(x + w + 1.0f, notch_y + notch_h),
            IM_COL32(14, 15, 18, 255),
            0.0f
        );
    }

    // Center drive spindle hub ring & inner dark cutout
    const float cx = x + w * 0.50f;
    const float cy = y + h * 0.54f;
    const float hub_r = std::min(w, h) * 0.16f;
    draw_list->AddCircleFilled(ImVec2(cx, cy), hub_r + 3.5f, IM_COL32(55, 58, 64, 255), 28);
    draw_list->AddCircleFilled(ImVec2(cx, cy), hub_r, IM_COL32(18, 19, 22, 255), 28);
    draw_list->AddCircle(ImVec2(cx, cy), hub_r, IM_COL32(88, 92, 98, 255), 28, 1.2f);

    // Small index timing hole to the lower-right of the spindle hub
    draw_list->AddCircleFilled(
        ImVec2(cx + hub_r + 10.0f, cy + hub_r * 0.65f),
        3.5f,
        IM_COL32(18, 19, 22, 255),
        12
    );

    // Bottom vertical oval read/write head access slot exposing brown magnetic oxide media
    const float slot_w = w * 0.13f;
    const float slot_top = cy + hub_r + 7.0f;
    const float slot_bot = y + h - 8.0f;
    if (slot_bot > slot_top) {
        draw_list->AddRectFilled(
            ImVec2(cx - slot_w * 0.5f, slot_top),
            ImVec2(cx + slot_w * 0.5f, slot_bot),
            IM_COL32(62, 41, 31, 255),
            slot_w * 0.5f
        );
        draw_list->AddRect(
            ImVec2(cx - slot_w * 0.5f, slot_top),
            ImVec2(cx + slot_w * 0.5f, slot_bot),
            IM_COL32(25, 25, 28, 255),
            slot_w * 0.5f
        );
    }

    // Layer 3 & 4: Top-left aged cream paper sticker with deterministic jitter offset
    const float jitter = ComputeStickerAngleJitterDeg(
        params.media.id.empty() ? params.media.file_path : params.media.id
    );
    const float lx = x + 10.0f;
    const float ly = y + 8.0f + jitter * 1.2f;
    const float lw = w - 24.0f;
    const float lh = std::min(56.0f, h * 0.31f);

    draw_list->AddRectFilled(ImVec2(lx, ly), ImVec2(lx + lw, ly + lh), IM_COL32(244, 239, 224, 255), 3.0f);
    draw_list->AddRect(ImVec2(lx, ly), ImVec2(lx + lw, ly + lh), IM_COL32(168, 160, 142, 255), 3.0f);

    DrawStickerTypography(draw_list, lx, ly, lw, lh, params, seed_hash);
}

void DiskCaddyView::DrawFloppy35(
    ImDrawList* draw_list,
    float x,
    float y,
    float w,
    float h,
    const DiskCardRenderParams& params,
    uint32_t seed_hash
) {
    // Layer 1: Hard plastic 3.5" shell (Beige, Cobalt Blue, or Matte Black)
    const std::string style = MediaInspector::ResolvePhysicalStyle(
        params.media.media_type,
        params.media.physical_style,
        params.media.id.empty() ? params.media.file_path : params.media.id
    );

    ImU32 shell_col = IM_COL32(216, 210, 193, 255);   // BEIGE_35
    ImU32 shell_border = IM_COL32(158, 152, 136, 255);
    ImU32 recess_col = IM_COL32(194, 188, 172, 255);
    if (style == "BLUE_35") {
        shell_col = IM_COL32(38, 86, 158, 255);       // BLUE_35
        shell_border = IM_COL32(72, 124, 198, 255);
        recess_col = IM_COL32(28, 68, 128, 255);
    } else if (style == "BLACK_35") {
        shell_col = IM_COL32(36, 39, 44, 255);        // BLACK_35
        shell_border = IM_COL32(82, 86, 94, 255);
        recess_col = IM_COL32(26, 28, 32, 255);
    }

    draw_list->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), shell_col, 5.0f);
    draw_list->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), shell_border, 5.0f, 0, 1.5f);

    // Chamfered top-right insertion notch visual accent
    draw_list->AddTriangleFilled(
        ImVec2(x + w - 12.0f, y),
        ImVec2(x + w, y),
        ImVec2(x + w, y + 12.0f),
        IM_COL32(18, 20, 24, 220)
    );

    // Layer 2: Top recessed area & brushed-metal sliding shutter
    const float shutter_recess_x = x + w * 0.22f;
    const float shutter_recess_w = w * 0.56f;
    const float shutter_h = h * 0.30f;
    draw_list->AddRectFilled(
        ImVec2(shutter_recess_x, y + 2.0f),
        ImVec2(shutter_recess_x + shutter_recess_w, y + shutter_h),
        recess_col,
        2.0f
    );

    const float metal_x = x + w * 0.26f;
    const float metal_w = w * 0.42f;
    draw_list->AddRectFilled(
        ImVec2(metal_x, y + 1.0f),
        ImVec2(metal_x + metal_w, y + shutter_h - 1.0f),
        IM_COL32(186, 194, 204, 255),
        2.0f
    );
    draw_list->AddRect(
        ImVec2(metal_x, y + 1.0f),
        ImVec2(metal_x + metal_w, y + shutter_h - 1.0f),
        IM_COL32(118, 124, 134, 255),
        2.0f
    );

    // Rectangular window cutout inside the metal shutter
    const float win_x = metal_x + metal_w * 0.58f;
    const float win_w = metal_w * 0.26f;
    draw_list->AddRectFilled(
        ImVec2(win_x, y + 7.0f),
        ImVec2(win_x + win_w, y + shutter_h - 6.0f),
        shell_col,
        1.0f
    );

    // Bottom-left write-protect tab indicator window
    const float wp_x = x + 7.0f;
    const float wp_y = y + h - 16.0f;
    if (params.media.is_write_protected) {
        // Open hole (write-protected) with red indicator outline
        draw_list->AddRectFilled(ImVec2(wp_x, wp_y), ImVec2(wp_x + 9.0f, wp_y + 9.0f), IM_COL32(16, 16, 20, 255), 1.0f);
        draw_list->AddRect(ImVec2(wp_x, wp_y), ImVec2(wp_x + 9.0f, wp_y + 9.0f), IM_COL32(220, 80, 70, 255), 1.0f);
    } else {
        // Closed plastic slider (writable)
        draw_list->AddRectFilled(ImVec2(wp_x, wp_y), ImVec2(wp_x + 9.0f, wp_y + 9.0f), IM_COL32(50, 54, 60, 255), 1.0f);
    }

    // HD hole on bottom-right for 1.44MB / 2.88MB floppies
    if (params.media.media_type == "FLOPPY_35_1440K" || params.media.media_type == "FLOPPY_35_2880K") {
        draw_list->AddRectFilled(
            ImVec2(x + w - 16.0f, wp_y),
            ImVec2(x + w - 7.0f, wp_y + 9.0f),
            IM_COL32(24, 26, 30, 255),
            1.0f
        );
    }

    // Layer 3 & 4: Bottom recessed paper sticker decal
    const float jitter = ComputeStickerAngleJitterDeg(
        params.media.id.empty() ? params.media.file_path : params.media.id
    );
    const float lx = x + 16.0f;
    const float ly = y + shutter_h + 8.0f + jitter * 1.2f;
    const float lw = w - 32.0f;
    const float lh = h - shutter_h - 24.0f;

    draw_list->AddRectFilled(ImVec2(lx, ly), ImVec2(lx + lw, ly + lh), IM_COL32(246, 241, 226, 255), 3.0f);
    draw_list->AddRect(ImVec2(lx, ly), ImVec2(lx + lw, ly + lh), IM_COL32(160, 154, 138, 255), 3.0f);

    DrawStickerTypography(draw_list, lx, ly, lw, lh, params, seed_hash);
}

void DiskCaddyView::DrawCdJewelCase(
    ImDrawList* draw_list,
    float x,
    float y,
    float w,
    float h,
    const DiskCardRenderParams& params,
    uint32_t seed_hash
) {
    const std::string style = MediaInspector::ResolvePhysicalStyle(
        params.media.media_type,
        params.media.physical_style,
        params.media.id.empty() ? params.media.file_path : params.media.id
    );

    // Layer 1: Jewel Case Outer Frame + Ribbed Left Spine
    const float spine_w = std::max(14.0f, w * 0.11f);
    draw_list->AddRectFilled(ImVec2(x, y), ImVec2(x + spine_w, y + h), IM_COL32(34, 36, 40, 255), 2.0f);
    for (float ry = y + 4.0f; ry < y + h - 4.0f; ry += 5.0f) {
        draw_list->AddLine(ImVec2(x + 2.0f, ry), ImVec2(x + spine_w - 2.0f, ry), IM_COL32(62, 66, 72, 255), 1.0f);
    }

    // Clear polycarbonate tray body
    draw_list->AddRectFilled(ImVec2(x + spine_w, y), ImVec2(x + w, y + h), IM_COL32(28, 34, 42, 245), 3.0f);
    draw_list->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), IM_COL32(196, 212, 228, 200), 3.0f, 0, 1.5f);

    // Layer 2: Optical Disc inside the jewel case
    const float disc_cx = x + spine_w + (w - spine_w) * 0.50f;
    const float disc_cy = y + h * 0.36f;
    const float disc_r = std::min((w - spine_w) * 0.38f, h * 0.28f);

    const ImU32 disc_base = (style == "GOLD_CD")
                                ? IM_COL32(214, 178, 86, 255)
                                : IM_COL32(192, 206, 218, 255);
    const ImU32 disc_sheen = (style == "GOLD_CD")
                                 ? IM_COL32(245, 218, 128, 255)
                                 : IM_COL32(130, 210, 232, 255);

    draw_list->AddCircleFilled(ImVec2(disc_cx, disc_cy), disc_r, disc_base, 36);
    draw_list->AddCircle(ImVec2(disc_cx, disc_cy), disc_r * 0.72f, disc_sheen, 32, 2.0f);
    draw_list->AddCircle(ImVec2(disc_cx, disc_cy), disc_r, IM_COL32(240, 248, 255, 220), 36, 1.2f);

    // Center clamping ring & spindle hole
    draw_list->AddCircleFilled(ImVec2(disc_cx, disc_cy), disc_r * 0.28f, IM_COL32(72, 82, 94, 255), 20);
    draw_list->AddCircleFilled(ImVec2(disc_cx, disc_cy), disc_r * 0.15f, IM_COL32(24, 28, 34, 255), 16);

    // Diagonal polycarbonate specular highlight line
    draw_list->AddLine(
        ImVec2(x + spine_w + 6.0f, y + 6.0f),
        ImVec2(x + w - 10.0f, y + h * 0.45f),
        IM_COL32(255, 255, 255, 45),
        2.0f
    );

    // Layer 3 & 4: Booklet label card at bottom of jewel case
    const float lx = x + spine_w + 6.0f;
    const float ly = y + h * 0.56f;
    const float lw = (w - spine_w) - 12.0f;
    const float lh = h * 0.40f;

    draw_list->AddRectFilled(ImVec2(lx, ly), ImVec2(lx + lw, ly + lh), IM_COL32(244, 242, 234, 255), 3.0f);
    draw_list->AddRect(ImVec2(lx, ly), ImVec2(lx + lw, ly + lh), IM_COL32(140, 150, 160, 255), 3.0f);

    DrawStickerTypography(draw_list, lx, ly, lw, lh, params, seed_hash);

    // Redbook Audio badge on top-right of jewel case if has_redbook_audio
    if (params.media.has_redbook_audio) {
        const float bx = x + w - 54.0f;
        const float by = y + 6.0f;
        draw_list->AddRectFilled(ImVec2(bx, by), ImVec2(bx + 48.0f, by + 18.0f), IM_COL32(212, 154, 28, 240), 3.0f);
        draw_list->AddText(ImVec2(bx + 5.0f, by + 2.0f), IM_COL32(18, 18, 22, 255), "AUDIO");
    }
}

bool DiskCaddyView::RenderMediaCard(const DiskCardRenderParams& params) {
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    if (!draw_list) {
        return false;
    }

    const ImVec2 cursor = ImGui::GetCursorScreenPos();
    const float w = params.card_width;
    const float h = params.card_height;

    std::string btn_id = "##MediaCard_" + params.target_drive + "_" +
                         std::to_string(params.slot_order) + "_" +
                         (params.media.id.empty() ? params.media.file_path : params.media.id);
    const bool clicked = ImGui::InvisibleButton(btn_id.c_str(), ImVec2(w, h));
    const bool hovered = ImGui::IsItemHovered();
    const bool focused = ImGui::IsItemFocused() || params.is_selected_focused;

    // Subtle lift when hovered or focused
    const float lift_y = (hovered || focused) ? -3.0f : 0.0f;
    const float x = cursor.x;
    const float y = cursor.y + lift_y;

    // Drop shadow
    draw_list->AddRectFilled(
        ImVec2(x + 3.0f, y + 4.0f),
        ImVec2(x + w + 3.0f, y + h + 4.0f),
        IM_COL32(0, 0, 0, 120),
        6.0f
    );

    const uint32_t seed_hash = MediaInspector::ComputeStringCrc32(
        params.media.id.empty() ? params.media.file_path : params.media.id
    );

    if (params.media.media_type == "FLOPPY_525_360K" || params.media.media_type == "FLOPPY_525_1200K") {
        DrawFloppy525(draw_list, x, y, w, h, params, seed_hash);
    } else if (params.media.media_type == "CDROM_ISO" || params.media.media_type == "CDROM_CUE") {
        DrawCdJewelCase(draw_list, x, y, w, h, params, seed_hash);
    } else {
        DrawFloppy35(draw_list, x, y, w, h, params, seed_hash);
    }

    // Active / Mounted glow border & badge
    if (params.is_mounted_active) {
        draw_list->AddRect(
            ImVec2(x - 2.0f, y - 2.0f),
            ImVec2(x + w + 2.0f, y + h + 2.0f),
            IM_COL32(72, 228, 118, 255),
            6.0f,
            0,
            2.5f
        );
        std::string badge = "IN DRIVE " + params.target_drive + ":";
        draw_list->AddRectFilled(
            ImVec2(x + 6.0f, y + 6.0f),
            ImVec2(x + 88.0f, y + 23.0f),
            IM_COL32(28, 148, 64, 240),
            3.0f
        );
        draw_list->AddText(ImVec2(x + 11.0f, y + 7.0f), IM_COL32(245, 255, 245, 255), badge.c_str());
    } else if (hovered || focused) {
        draw_list->AddRect(
            ImVec2(x - 2.0f, y - 2.0f),
            ImVec2(x + w + 2.0f, y + h + 2.0f),
            IM_COL32(250, 188, 52, 255),
            6.0f,
            0,
            2.0f
        );
    }

    return clicked;
}

#endif // defined(C_KIOSK)
