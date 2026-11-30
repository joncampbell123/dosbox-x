#include "config.h"

#if defined(C_KIOSK)

// Catalog carousel (games / applications) and machine grid rendering, including procedural box art.

#include "../view_carousel.h"
#include "../kiosk_ui.h"
#include "../view_disk_caddy.h"
#include "../../services/library_service.h"
#include "../../kiosk_main.h"
#include "../../kiosk_db.h"
#include "../../machine/archetypes.h"
#include "../../ingest/media_inspector.h"
#include "logging.h"
#include "imgui.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <sstream>

namespace {

std::string ShortArchetypeTag(const std::string& archetype_id) {
    if (archetype_id == KioskArchetypes::XT_8088)      return "XT 8088";
    if (archetype_id == KioskArchetypes::AT_286)       return "AT 286";
    if (archetype_id == KioskArchetypes::DX_386)       return "386DX";
    if (archetype_id == KioskArchetypes::DX2_486)      return "486DX2";
    if (archetype_id == KioskArchetypes::PENTIUM_3DFX) return "PENTIUM 3DFX";
    return "DOS";
}

std::string FindMachineArchetype(const std::vector<MachineRecord>& machines, const std::string& machine_id) {
    for (size_t i = 0; i < machines.size(); ++i) {
        if (machines[i].id == machine_id) {
            return machines[i].archetype_id;
        }
    }
    return KioskArchetypes::DX_386;
}

ImU32 BoxArtAccentColor(uint32_t hash) {
    static const ImU32 kPalette[6] = {
        IM_COL32(198, 72, 48, 255),   // Classic Sierra / LucasArts terracotta
        IM_COL32(46, 114, 184, 255),  // Cobalt VGA blue
        IM_COL32(52, 148, 92, 255),   // Emerald DOS green
        IM_COL32(168, 118, 36, 255),  // Amber gold
        IM_COL32(134, 68, 168, 255),  // Synth purple
        IM_COL32(46, 142, 152, 255)   // Teal cyan
    };
    return kPalette[hash % 6u];
}

} // anonymous namespace

void ViewCarousel::DrawProceduralBoxArtCard(
    ImDrawList* draw_list,
    float x, float y, float w, float h,
    const CatalogItemRecord& item,
    const std::string& archetype_id,
    bool is_focused
) {
    const KioskThemePalette& pal = KioskUI::GetInstance().GetThemePalette();
    const uint32_t hash = MediaInspector::ComputeStringCrc32(item.id.empty() ? item.title : item.id);
    const ImU32 cover_accent = BoxArtAccentColor(hash);
    const ImU32 border_col = is_focused
                                 ? ImGui::ColorConvertFloat4ToU32(pal.accent)
                                 : IM_COL32(78, 82, 92, 220);

    // Drop shadow
    draw_list->AddRectFilled(
        ImVec2(x + 5.0f, y + 6.0f),
        ImVec2(x + w + 5.0f, y + h + 6.0f),
        IM_COL32(0, 0, 0, is_focused ? 150 : 90),
        8.0f
    );

    // Outer retro big-box body
    draw_list->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), IM_COL32(28, 30, 36, 255), 8.0f);

    // Top colored cover header band
    const float banner_h = h * 0.42f;
    draw_list->AddRectFilled(
        ImVec2(x + 2.0f, y + 2.0f),
        ImVec2(x + w - 2.0f, y + banner_h),
        cover_accent,
        6.0f,
        ImDrawFlags_RoundCornersTop
    );

    // Subtle geometric scan stripe on cover art
    for (float sy = y + 12.0f; sy < y + banner_h - 6.0f; sy += 8.0f) {
        draw_list->AddLine(
            ImVec2(x + 6.0f, sy),
            ImVec2(x + w - 6.0f, sy),
            IM_COL32(255, 255, 255, 22),
            1.0f
        );
    }

    // Archetype badge pill in top-left
    const std::string tag = ShortArchetypeTag(archetype_id);
    const ImVec2 tag_sz = ImGui::CalcTextSize(tag.c_str());
    draw_list->AddRectFilled(
        ImVec2(x + 10.0f, y + 10.0f),
        ImVec2(x + 10.0f + tag_sz.x + 12.0f, y + 10.0f + tag_sz.y + 6.0f),
        IM_COL32(12, 14, 18, 210),
        4.0f
    );
    draw_list->AddText(ImVec2(x + 16.0f, y + 13.0f), IM_COL32(240, 240, 240, 255), tag.c_str());

    // Favorite badge in top-right
    if (item.is_favorite) {
        const char* fav = "* FAV";
        const ImVec2 fsz = ImGui::CalcTextSize(fav);
        draw_list->AddRectFilled(
            ImVec2(x + w - fsz.x - 18.0f, y + 10.0f),
            ImVec2(x + w - 8.0f, y + 10.0f + fsz.y + 6.0f),
            IM_COL32(215, 162, 24, 235),
            4.0f
        );
        draw_list->AddText(ImVec2(x + w - fsz.x - 13.0f, y + 13.0f), IM_COL32(18, 16, 12, 255), fav);
    }

    // Title & metadata inside lower half (clipped to card width)
    draw_list->PushClipRect(ImVec2(x + 10.0f, y + banner_h + 6.0f), ImVec2(x + w - 10.0f, y + h - 8.0f), true);
    draw_list->AddText(ImVec2(x + 12.0f, y + banner_h + 10.0f), IM_COL32(245, 245, 245, 255), item.title.c_str());

    std::string meta = !item.developer.empty() ? item.developer : item.guest_executable;
    if (item.release_year > 0) {
        char ybuf[16];
        std::snprintf(ybuf, sizeof(ybuf), " (%d)", item.release_year);
        meta += ybuf;
    }
    draw_list->AddText(ImVec2(x + 12.0f, y + banner_h + 34.0f), IM_COL32(170, 176, 186, 255), meta.c_str());

    char plays_buf[48];
    std::snprintf(plays_buf, sizeof(plays_buf), "Plays: %d", item.play_count);
    draw_list->AddText(ImVec2(x + 12.0f, y + h - 26.0f), IM_COL32(140, 148, 160, 255), plays_buf);
    draw_list->PopClipRect();

    // Border highlight
    draw_list->AddRect(
        ImVec2(x, y),
        ImVec2(x + w, y + h),
        border_col,
        8.0f,
        0,
        is_focused ? 3.0f : 1.5f
    );
}

void ViewCarousel::DrawProceduralMachineCase(
    ImDrawList* draw_list,
    float x, float y, float w, float h,
    const MachineRecord& machine,
    bool is_focused
) {
    const KioskThemePalette& pal = KioskUI::GetInstance().GetThemePalette();
    const ImU32 border_col = is_focused
                                 ? ImGui::ColorConvertFloat4ToU32(pal.accent)
                                 : IM_COL32(78, 82, 92, 220);

    // Card background
    draw_list->AddRectFilled(ImVec2(x + 4.0f, y + 5.0f), ImVec2(x + w + 4.0f, y + h + 5.0f), IM_COL32(0, 0, 0, 120), 8.0f);
    draw_list->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), IM_COL32(28, 30, 36, 255), 8.0f);

    // Case illustration zone
    const float cx = x + w * 0.5f;
    const float art_top = y + 16.0f;
    const ImU32 beige_case = IM_COL32(214, 206, 186, 255);
    const ImU32 beige_dark = IM_COL32(174, 166, 148, 255);
    const ImU32 drive_slot = IM_COL32(42, 44, 48, 255);

    const bool is_tower = (machine.archetype_id == KioskArchetypes::DX2_486 ||
                           machine.archetype_id == KioskArchetypes::PENTIUM_3DFX);

    if (!is_tower) {
        // Classic horizontal desktop chassis (XT / AT / 386DX)
        const float bw = w - 42.0f;
        const float bh = 68.0f;
        const float bx = cx - bw * 0.5f;
        const float by = art_top + 22.0f;
        draw_list->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bw, by + bh), beige_case, 4.0f);
        draw_list->AddRect(ImVec2(bx, by), ImVec2(bx + bw, by + bh), beige_dark, 4.0f, 0, 2.0f);

        // Drive bays on right
        draw_list->AddRectFilled(ImVec2(bx + bw - 68.0f, by + 12.0f), ImVec2(bx + bw - 12.0f, by + 26.0f), drive_slot, 2.0f);
        draw_list->AddRectFilled(ImVec2(bx + bw - 68.0f, by + 34.0f), ImVec2(bx + bw - 12.0f, by + 48.0f), drive_slot, 2.0f);

        if (machine.archetype_id == KioskArchetypes::XT_8088) {
            // Iconic red IBM XT paddle switch
            draw_list->AddRectFilled(ImVec2(bx + 12.0f, by + 14.0f), ImVec2(bx + 26.0f, by + 32.0f), IM_COL32(204, 48, 42, 255), 2.0f);
        } else if (machine.archetype_id == KioskArchetypes::AT_286) {
            // Keylock + green power LED
            draw_list->AddCircleFilled(ImVec2(bx + 20.0f, by + 24.0f), 6.0f, IM_COL32(110, 110, 115, 255));
            draw_list->AddCircleFilled(ImVec2(bx + 36.0f, by + 24.0f), 3.5f, IM_COL32(64, 220, 96, 255));
        } else {
            // 386DX green "33" MHz 7-segment display
            draw_list->AddRectFilled(ImVec2(bx + 12.0f, by + 16.0f), ImVec2(bx + 44.0f, by + 36.0f), IM_COL32(16, 24, 18, 255), 2.0f);
            draw_list->AddText(ImVec2(bx + 19.0f, by + 19.0f), IM_COL32(60, 245, 95, 255), "33");
        }
    } else {
        // Mid/ATX Tower chassis (486DX2 / Pentium 3dfx)
        const float tw = 74.0f;
        const float th = 104.0f;
        const float tx = cx - tw * 0.5f;
        const float ty = art_top + 2.0f;
        const ImU32 tower_col = (machine.archetype_id == KioskArchetypes::PENTIUM_3DFX)
                                    ? IM_COL32(224, 222, 214, 255)
                                    : beige_case;
        draw_list->AddRectFilled(ImVec2(tx, ty), ImVec2(tx + tw, ty + th), tower_col, 6.0f);
        draw_list->AddRect(ImVec2(tx, ty), ImVec2(tx + tw, ty + th), beige_dark, 6.0f, 0, 2.0f);

        // 5.25" optical bay + 3.5" floppy bay
        draw_list->AddRectFilled(ImVec2(tx + 10.0f, ty + 12.0f), ImVec2(tx + tw - 10.0f, ty + 24.0f), drive_slot, 2.0f);
        draw_list->AddRectFilled(ImVec2(tx + 16.0f, ty + 30.0f), ImVec2(tx + tw - 16.0f, ty + 39.0f), drive_slot, 2.0f);

        if (machine.archetype_id == KioskArchetypes::DX2_486) {
            draw_list->AddRectFilled(ImVec2(tx + 18.0f, ty + 48.0f), ImVec2(tx + 56.0f, ty + 66.0f), IM_COL32(18, 24, 18, 255), 2.0f);
            draw_list->AddText(ImVec2(tx + 28.0f, ty + 50.0f), IM_COL32(255, 176, 40, 255), "66");
        } else {
            // 3dfx Voodoo badge
            draw_list->AddRectFilled(ImVec2(tx + 14.0f, ty + 50.0f), ImVec2(tx + tw - 14.0f, ty + 68.0f), IM_COL32(36, 78, 164, 255), 3.0f);
            draw_list->AddText(ImVec2(tx + 22.0f, ty + 52.0f), IM_COL32(255, 220, 80, 255), "3dfx");
        }

        // Power button + LED
        draw_list->AddCircleFilled(ImVec2(tx + 22.0f, ty + th - 16.0f), 5.0f, IM_COL32(120, 124, 130, 255));
        draw_list->AddCircleFilled(ImVec2(tx + 38.0f, ty + th - 16.0f), 3.0f, IM_COL32(64, 220, 96, 255));
    }

    // Machine text block
    const float text_y = y + 128.0f;
    draw_list->PushClipRect(ImVec2(x + 10.0f, text_y), ImVec2(x + w - 10.0f, y + h - 8.0f), true);
    draw_list->AddText(ImVec2(x + 12.0f, text_y), IM_COL32(245, 245, 245, 255), machine.display_name.c_str());

    const std::string arch_tag = ShortArchetypeTag(machine.archetype_id);
    draw_list->AddText(ImVec2(x + 12.0f, text_y + 22.0f), ImGui::ColorConvertFloat4ToU32(pal.accent), arch_tag.c_str());

    const char* mode_str = (machine.boot_mode == BootMode::REAL_HDD_BOOT) ? "Real HDD Boot" : "Integrated DOS";
    draw_list->AddText(ImVec2(x + 12.0f, text_y + 42.0f), IM_COL32(165, 172, 182, 255), mode_str);
    draw_list->PopClipRect();

    draw_list->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), border_col, 8.0f, 0, is_focused ? 3.0f : 1.5f);
}

void ViewCarousel::RenderCatalogCarousel(const std::string& item_type, int& selected_idx, float& scroll_offset) {
    KioskUI& ui = KioskUI::GetInstance();
    const KioskThemePalette& pal = ui.GetThemePalette();
    const std::vector<MachineRecord>& machines = ui.GetCachedMachines();
    std::vector<CatalogItemRecord> items = FilterAndSortCatalogItems(ui.GetCachedItems(), item_type, m_search_filter);

    // Search & filter bar
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Filter:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(260.0f);
    if (ImGui::InputTextWithHint("##CarouselSearch", "Search titles or developers...", m_search_buf, sizeof(m_search_buf))) {
        m_search_filter = m_search_buf;
        selected_idx = 0;
    }
    if (!m_search_filter.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("Clear##ClearSearch")) {
            SetSearchFilter("");
        }
    }
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, pal.text_muted);
    ImGui::Text("(%u %s)",
                static_cast<unsigned int>(items.size()),
                (item_type == "GAME") ? "games" : "applications");
    ImGui::PopStyleColor();
    ImGui::SameLine();
    if (ImGui::Button("Import GOG / Steam")) {
        m_show_import_modal = true;
        m_import_item_type = item_type.empty() ? "GAME" : item_type;
        m_import_status_msg.clear();
    }

    ImGui::Spacing();

    if (items.empty()) {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, pal.card_bg);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 8.0f);
        if (ImGui::BeginChild("##CarouselEmptyState", ImVec2(-1.0f, 260.0f), true)) {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, pal.accent);
            ImGui::SetWindowFontScale(1.25f);
            ImGui::TextUnformatted(item_type == "GAME"
                                       ? "No Games in Your Kiosk Library Yet"
                                       : "No Applications in Your Kiosk Library Yet");
            ImGui::SetWindowFontScale(1.0f);
            ImGui::PopStyleColor();
            ImGui::Spacing();
            ImGui::TextWrapped(
                "Create a retro machine with the New Machine Wizard, mount disk images from the Media Pool, "
                "or boot Default DOSBox-X right away. Once software is scanned or imported, it will appear here "
                "in the Big-Picture cover-flow carousel."
            );
            ImGui::Spacing();
            ImGui::Spacing();
            if (ImGui::Button("Boot Default DOSBox-X", ImVec2(210.0f, 36.0f))) {
                KioskManager::GetInstance().RequestDefaultDosboxLaunch();
            }
            ImGui::SameLine();
            if (ImGui::Button("Open New Machine Wizard", ImVec2(210.0f, 36.0f))) {
                ui.SetActiveTab(KioskHubTab::NEW_MACHINE);
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
        return;
    }

    const int count = static_cast<int>(items.size());
    if (selected_idx >= count) selected_idx = count - 1;
    if (selected_idx < 0) selected_idx = 0;

    // Smoothly interpolate horizontal cover-flow scroll toward selected card
    const float card_w = 200.0f;
    const float card_h = 232.0f;
    const float spacing = 22.0f;
    const float step_w = card_w + spacing;
    const float target_scroll = static_cast<float>(selected_idx) * step_w;
    scroll_offset += (target_scroll - scroll_offset) * 0.22f;
    if (std::fabs(target_scroll - scroll_offset) < 0.5f) {
        scroll_offset = target_scroll;
    }

    // Cover-flow strip area
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float strip_h = 266.0f;
    ImGui::BeginChild("##CoverFlowStrip", ImVec2(avail.x, strip_h), false, ImGuiWindowFlags_NoScrollbar);
    {
        ImDrawList* draw_list = ImGui::GetWindowDrawList();
        const ImVec2 win_pos = ImGui::GetWindowPos();
        const float center_x = win_pos.x + avail.x * 0.5f;
        const float base_y = win_pos.y + 20.0f;

        for (int i = 0; i < count; ++i) {
            const bool is_focused = (i == selected_idx);
            const float rel_x = static_cast<float>(i) * step_w - scroll_offset;
            const float draw_x = center_x + rel_x - card_w * 0.5f;
            const float draw_y = is_focused ? (base_y - 10.0f) : (base_y + 6.0f);

            if (draw_x + card_w < win_pos.x - 40.0f || draw_x > win_pos.x + avail.x + 40.0f) {
                continue;
            }

            const CatalogItemRecord& item = items[static_cast<size_t>(i)];
            const std::string arch_id = FindMachineArchetype(machines, item.machine_id);
            DrawProceduralBoxArtCard(draw_list, draw_x, draw_y, card_w, card_h, item, arch_id, is_focused);

            // Invisible hit button for mouse selection / double-click launch
            ImGui::SetCursorScreenPos(ImVec2(draw_x, draw_y));
            char btn_id[64];
            std::snprintf(btn_id, sizeof(btn_id), "##card_%s_%d", item_type.c_str(), i);
            if (ImGui::InvisibleButton(btn_id, ImVec2(card_w, card_h))) {
                if (selected_idx == i) {
                    KioskManager::GetInstance().RequestLaunchItem(item.id);
                } else {
                    selected_idx = i;
                }
            }
        }
    }
    ImGui::EndChild();

    ImGui::Spacing();

    // Focused Item Detail & Action Panel
    const CatalogItemRecord& focused = items[static_cast<size_t>(selected_idx)];
    const std::string focused_arch = FindMachineArchetype(machines, focused.machine_id);

    ImGui::PushStyleColor(ImGuiCol_ChildBg, pal.card_bg);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 8.0f);
    if (ImGui::BeginChild("##FocusedItemDetail", ImVec2(-1.0f, 148.0f), true)) {
        ImGui::PushStyleColor(ImGuiCol_Text, pal.accent);
        ImGui::SetWindowFontScale(1.25f);
        ImGui::TextUnformatted(focused.title.c_str());
        ImGui::SetWindowFontScale(1.0f);
        ImGui::PopStyleColor();

        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, pal.text_muted);
        ImGui::Text("  [%s]  %s",
                    ShortArchetypeTag(focused_arch).c_str(),
                    LaunchMechanismToString(focused.launch_mechanism));
        ImGui::PopStyleColor();

        ImGui::Text("Executable: %s%s%s   |   Plays: %d",
                    focused.guest_working_dir.c_str(),
                    focused.guest_working_dir.empty() ? "" : "\\",
                    focused.guest_executable.c_str(),
                    focused.play_count);

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        const float detail_right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
        auto wrap_if_needed = [&](float next_w) {
            if (ImGui::GetItemRectMax().x + 8.0f + next_w <= detail_right) {
                ImGui::SameLine(0.0f, 8.0f);
            }
        };

        if (ImGui::Button("Launch Now [Enter/A]", ImVec2(175.0f, 34.0f))) {
            KioskManager::GetInstance().RequestLaunchItem(focused.id);
        }
        wrap_if_needed(130.0f);
        if (ImGui::Button(focused.is_favorite ? "Unfavorite [F]" : "Favorite [F]", ImVec2(130.0f, 34.0f))) {
            CatalogItemRecord updated = focused;
            updated.is_favorite = !updated.is_favorite;
            if (KioskDatabase::GetInstance().UpdateCatalogItem(updated)) {
                ui.InvalidateCatalogCache();
                ui.ShowToast(updated.is_favorite ? "Added to Favorites" : "Removed from Favorites");
            }
        }
        wrap_if_needed(145.0f);
        if (ImGui::Button("Session Caddy [C]", ImVec2(145.0f, 34.0f))) {
            m_show_caddy_modal = true;
            m_caddy_modal_is_item = true;
            m_caddy_modal_target_id = focused.id;
            m_caddy_modal_target_name = focused.title;
            m_caddy_modal_bindings = KioskDatabase::GetInstance().GetCaddyBindingsForItem(focused.id);
        }
        wrap_if_needed(155.0f);
        if (ImGui::Button("Set as Default Boot", ImVec2(155.0f, 34.0f))) {
            KioskConfigRecord cfg = ui.GetCachedConfig();
            cfg.default_boot_action = "SPECIFIC_ITEM";
            cfg.default_target_uuid = focused.id;
            if (KioskDatabase::GetInstance().UpdateConfig(cfg)) {
                KioskManager::GetInstance().ReloadConfig();
                ui.InvalidateCatalogCache();
                ui.ShowToast("Set '" + focused.title + "' as default auto-boot target");
            }
        }
        wrap_if_needed(90.0f);
        if (ImGui::Button("Remove", ImVec2(90.0f, 34.0f))) {
            m_show_delete_modal = true;
            m_delete_modal_is_item = true;
            m_delete_modal_target_id = focused.id;
            m_delete_modal_target_name = focused.title;
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    RenderContextActionsModal();
    RenderCaddyManagerModal();
    RenderDeleteConfirmModal();
}

void ViewCarousel::RenderGamesTab() {
    RenderCatalogCarousel("GAME", m_selected_game_idx, m_game_scroll_offset);
    RenderImportArchiveModal();
}

void ViewCarousel::RenderApplicationsTab() {
    RenderCatalogCarousel("APPLICATION", m_selected_app_idx, m_app_scroll_offset);
    RenderImportArchiveModal();
}

void ViewCarousel::RenderMachinesTab() {
    KioskUI& ui = KioskUI::GetInstance();
    const KioskThemePalette& pal = ui.GetThemePalette();
    const std::vector<MachineRecord>& machines = ui.GetCachedMachines();

    const int total = static_cast<int>(machines.size()) + 1; // index 0 = Quick Start Default DOSBox-X
    if (m_selected_machine_idx >= total) m_selected_machine_idx = total - 1;
    if (m_selected_machine_idx < 0) m_selected_machine_idx = 0;

    ImGui::PushStyleColor(ImGuiCol_Text, pal.text_muted);
    ImGui::Text("Select a retro computer to boot cleanly to its DOS prompt or Windows desktop (%u custom machines).",
                static_cast<unsigned int>(machines.size()));
    ImGui::PopStyleColor();
    ImGui::SameLine();
    if (ImGui::SmallButton("+ New Machine Wizard")) {
        ui.SetActiveTab(KioskHubTab::NEW_MACHINE);
    }

    ImGui::Spacing();

    const float card_w = 210.0f;
    const float card_h = 204.0f;
    const float spacing = 22.0f;
    const float step_w = card_w + spacing;
    const float target_scroll = static_cast<float>(m_selected_machine_idx) * step_w;
    m_machine_scroll_offset += (target_scroll - m_machine_scroll_offset) * 0.22f;
    if (std::fabs(target_scroll - m_machine_scroll_offset) < 0.5f) {
        m_machine_scroll_offset = target_scroll;
    }

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    ImGui::BeginChild("##MachinesStrip", ImVec2(avail.x, 240.0f), false, ImGuiWindowFlags_NoScrollbar);
    {
        ImDrawList* draw_list = ImGui::GetWindowDrawList();
        const ImVec2 win_pos = ImGui::GetWindowPos();
        const float center_x = win_pos.x + avail.x * 0.5f;
        const float base_y = win_pos.y + 18.0f;

        MachineRecord default_mach;
        default_mach.id = "default";
        default_mach.display_name = "Default DOSBox-X";
        default_mach.archetype_id = KioskArchetypes::DX_386;
        default_mach.boot_mode = BootMode::INTEGRATED_DOS;

        for (int i = 0; i < total; ++i) {
            const bool is_focused = (i == m_selected_machine_idx);
            const float rel_x = static_cast<float>(i) * step_w - m_machine_scroll_offset;
            const float draw_x = center_x + rel_x - card_w * 0.5f;
            const float draw_y = is_focused ? (base_y - 8.0f) : (base_y + 6.0f);

            if (draw_x + card_w < win_pos.x - 40.0f || draw_x > win_pos.x + avail.x + 40.0f) {
                continue;
            }

            const MachineRecord& mach = (i == 0) ? default_mach : machines[static_cast<size_t>(i - 1)];
            DrawProceduralMachineCase(draw_list, draw_x, draw_y, card_w, card_h, mach, is_focused);

            ImGui::SetCursorScreenPos(ImVec2(draw_x, draw_y));
            char btn_id[48];
            std::snprintf(btn_id, sizeof(btn_id), "##mach_card_%d", i);
            if (ImGui::InvisibleButton(btn_id, ImVec2(card_w, card_h))) {
                if (m_selected_machine_idx == i) {
                    if (i == 0) {
                        KioskManager::GetInstance().RequestDefaultDosboxLaunch();
                    } else {
                        KioskManager::GetInstance().RequestLaunchMachine(mach.id);
                    }
                } else {
                    m_selected_machine_idx = i;
                }
            }
        }
    }
    ImGui::EndChild();

    ImGui::Spacing();

    // Detail panel for selected machine
    ImGui::PushStyleColor(ImGuiCol_ChildBg, pal.card_bg);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 8.0f);
    if (ImGui::BeginChild("##MachineDetailPanel", ImVec2(-1.0f, 152.0f), true)) {
        if (m_selected_machine_idx == 0) {
            ImGui::PushStyleColor(ImGuiCol_Text, pal.accent);
            ImGui::SetWindowFontScale(1.22f);
            ImGui::Text("Quick Start: Default DOSBox-X Shell");
            ImGui::SetWindowFontScale(1.0f);
            ImGui::PopStyleColor();
            ImGui::TextWrapped("Boots standard DOSBox-X integrated DOS immediately with zero setup required.");
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();
            if (ImGui::Button("Boot Default DOSBox-X [Enter/A]", ImVec2(230.0f, 34.0f))) {
                KioskManager::GetInstance().RequestDefaultDosboxLaunch();
            }
            ImGui::SameLine();
            if (ImGui::Button("+ Create Custom Machine", ImVec2(200.0f, 34.0f))) {
                ui.SetActiveTab(KioskHubTab::NEW_MACHINE);
            }
        } else {
            const MachineRecord& mach = machines[static_cast<size_t>(m_selected_machine_idx - 1)];
            const ArchetypeProfile* prof = ArchetypeManager::GetInstance().GetArchetype(mach.archetype_id);

            ImGui::PushStyleColor(ImGuiCol_Text, pal.accent);
            ImGui::SetWindowFontScale(1.22f);
            ImGui::TextUnformatted(mach.display_name.c_str());
            ImGui::SetWindowFontScale(1.0f);
            ImGui::PopStyleColor();

            if (prof) {
                ImGui::Text("Hardware: %s   |   RAM: %d MB   |   OS: %s",
                            prof->display_name.c_str(),
                            prof->mem_size_mb,
                            mach.os_id.empty() ? "Integrated DOS" : mach.os_id.c_str());
            }
            if (!mach.primary_hdd_path.empty()) {
                ImGui::PushStyleColor(ImGuiCol_Text, pal.text_muted);
                ImGui::Text("Primary Storage: %s %s",
                            mach.primary_hdd_path.c_str(),
                            mach.primary_hdd_chs.empty() ? "" : ("(CHS " + mach.primary_hdd_chs + ")").c_str());
                ImGui::PopStyleColor();
            }

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();

            const float mach_right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
            auto wrap_mach = [&](float next_w) {
                if (ImGui::GetItemRectMax().x + 8.0f + next_w <= mach_right) {
                    ImGui::SameLine(0.0f, 8.0f);
                }
            };

            if (ImGui::Button("Boot Machine [Enter/A]", ImVec2(175.0f, 34.0f))) {
                KioskManager::GetInstance().RequestLaunchMachine(mach.id);
            }
            if (!mach.primary_hdd_path.empty()) {
                wrap_mach(135.0f);
                const bool scan_busy = KioskLibraryService::GetInstance().IsScanInFlight();
                if (scan_busy) ImGui::BeginDisabled();
                if (ImGui::Button(ScanButtonLabel(mach.id, "Scan Software###ScanSoftware").c_str(), ImVec2(135.0f, 34.0f))) {
                    StartMachineScanWithToast(mach.id, mach.display_name);
                }
                if (scan_busy) ImGui::EndDisabled();
            }
            wrap_mach(145.0f);
            if (ImGui::Button("Session Caddy [C]", ImVec2(145.0f, 34.0f))) {
                m_show_caddy_modal = true;
                m_caddy_modal_is_item = false;
                m_caddy_modal_target_id = mach.id;
                m_caddy_modal_target_name = mach.display_name;
                m_caddy_modal_bindings = KioskDatabase::GetInstance().GetCaddyBindingsForMachine(mach.id);
            }
            wrap_mach(155.0f);
            if (ImGui::Button("Set as Default Boot", ImVec2(155.0f, 34.0f))) {
                KioskConfigRecord cfg = ui.GetCachedConfig();
                cfg.default_boot_action = "SPECIFIC_MACHINE";
                cfg.default_target_uuid = mach.id;
                if (KioskDatabase::GetInstance().UpdateConfig(cfg)) {
                    KioskManager::GetInstance().ReloadConfig();
                    ui.InvalidateCatalogCache();
                    ui.ShowToast("Set '" + mach.display_name + "' as default auto-boot machine");
                }
            }
            wrap_mach(90.0f);
            if (ImGui::Button("Delete", ImVec2(90.0f, 34.0f))) {
                m_show_delete_modal = true;
                m_delete_modal_is_item = false;
                m_delete_modal_target_id = mach.id;
                m_delete_modal_target_name = mach.display_name;
            }
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    RenderContextActionsModal();
    RenderCaddyManagerModal();
    RenderDeleteConfirmModal();
}

#endif // defined(C_KIOSK)
