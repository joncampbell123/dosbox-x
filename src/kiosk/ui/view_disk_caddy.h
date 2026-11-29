#ifndef DOSBOX_KIOSK_VIEW_DISK_CADDY_H
#define DOSBOX_KIOSK_VIEW_DISK_CADDY_H

#include "../kiosk_types.h"
#include "../ingest/media_inspector.h"
#include <string>
#include <vector>
#include <cstdint>

struct ImDrawList;

struct DiskCardRenderParams {
    MediaPoolRecord media;
    std::string target_drive = "A";                 // "A", "B", "D", "E"
    int slot_order = 1;
    bool is_mounted_active = false;                 // True if currently inserted in target_drive
    bool is_selected_focused = false;               // True if highlighted by keyboard/gamepad cursor
    float card_width = 168.0f;
    float card_height = 188.0f;
};

class DiskCaddyView {
public:
    static DiskCaddyView& GetInstance();

    // 1. Visual Variety Helpers (media inspection and CRC32 live in MediaInspector)
    // Deterministic sticker rotation jitter in degrees within [-0.8f, +0.8f]
    static float ComputeStickerAngleJitterDeg(const std::string& seed_id_or_path);

    // 2. Media Pool Display Helpers
    static std::string DeriveDefaultMediaGroup(const std::string& file_path);
    static std::string FormatMediaDisplayName(const MediaPoolRecord& media);

    // 3. ImGui Procedural Skeuomorphic Card Renderer
    // Returns true if the card was clicked/activated by the user in the current frame.
    bool RenderMediaCard(const DiskCardRenderParams& params);

private:
    DiskCaddyView() = default;

    void DrawFloppy525(ImDrawList* draw_list, float x, float y, float w, float h, const DiskCardRenderParams& params, uint32_t seed_hash);
    void DrawFloppy35(ImDrawList* draw_list, float x, float y, float w, float h, const DiskCardRenderParams& params, uint32_t seed_hash);
    void DrawCdJewelCase(ImDrawList* draw_list, float x, float y, float w, float h, const DiskCardRenderParams& params, uint32_t seed_hash);
    void DrawStickerTypography(ImDrawList* draw_list, float lx, float ly, float lw, float lh, const DiskCardRenderParams& params, uint32_t seed_hash);
};

#endif // DOSBOX_KIOSK_VIEW_DISK_CADDY_H
