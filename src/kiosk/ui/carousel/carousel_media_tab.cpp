#include "config.h"

#if defined(C_KIOSK)

// Media Pool tab plus its edit-media, group-picker and rename-group modals.

#include "../view_carousel.h"
#include "../kiosk_ui.h"
#include "../view_disk_caddy.h"
#include "../../kiosk_db.h"
#include "../../ingest/usb_bridge.h"
#include "../../ingest/media_inspector.h"
#include "carousel_internal.h"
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

using kiosk_carousel::ToLowerCopy;

void ViewCarousel::RenderMediaPoolTab() {
    KioskUI& ui = KioskUI::GetInstance();
    const KioskThemePalette& pal = ui.GetThemePalette();
    const std::vector<MediaPoolRecord>& media = ui.GetCachedMedia();

    // Add media image bar (adapts cleanly to 640x480)
    const float mp_right = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Add Image:");
    ImGui::SameLine();
    const float input_w = (std::min)(340.0f, (std::max)(140.0f, ImGui::GetContentRegionAvail().x - 320.0f));
    ImGui::SetNextItemWidth(input_w);
    ImGui::InputTextWithHint("##AddMediaPath", "Path to .img, .ima, .iso, or .cue file...", m_add_media_path_buf, sizeof(m_add_media_path_buf));
    ImGui::SameLine();
    if (ImGui::Button("Browse & Add...##MediaPoolBrowse")) {
        OpenFilePicker(m_add_media_path_buf, FilePickerTarget::MEDIA_POOL);
    }
    if (ImGui::GetItemRectMax().x + 8.0f + 110.0f <= mp_right) {
        ImGui::SameLine(0.0f, 8.0f);
    }
    if (ImGui::Button("Inspect & Add")) {
        std::string path(m_add_media_path_buf);
        if (!path.empty()) {
            std::string label;
            MediaAddStatus st = AddMediaFileToPool(path, label);
            if (st == MediaAddStatus::ADDED) {
                size_t slash = path.find_last_of("\\/");
                if (slash != std::string::npos) {
                    std::string parent = (slash == 2 && path[1] == ':') ? path.substr(0, 3) : path.substr(0, slash);
                    if (!parent.empty()) m_last_media_picker_dir = parent;
                }
                m_add_media_path_buf[0] = '\0';
                ui.InvalidateCatalogCache();
                ui.ShowToast("Added '" + label + "' to Global Media Pool");
            } else if (st == MediaAddStatus::ALREADY_EXISTS) {
                ui.ShowToast("Media already exists in Global Media Pool");
            } else {
                ui.ShowToast("Could not inspect media file (missing or unsupported): " + path);
            }
        }
    }
    if (ImGui::GetItemRectMax().x + 8.0f + 130.0f <= mp_right) {
        ImGui::SameLine(0.0f, 8.0f);
    }
    if (ImGui::Button(m_media_view_mode == CaddyViewMode::SKEUOMORPHIC ? "View: Visual [V]" : "View: List [V]")) {
        m_media_view_mode = (m_media_view_mode == CaddyViewMode::SKEUOMORPHIC)
                                ? CaddyViewMode::LIST
                                : CaddyViewMode::SKEUOMORPHIC;
    }
    ImGui::SameLine(0.0f, 8.0f);
    if (ImGui::Button("Import GOG / Steam##MediaPool")) {
        m_show_file_picker = false;
        m_show_import_modal = true;
        m_import_item_type = "GAME";
        m_import_status_msg.clear();
    }

    ImGui::Spacing();
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Filter Pool:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(260.0f);
    ImGui::InputTextWithHint("##MediaPoolFilter", "Filter by set/group, label, description...", m_media_search_buf, sizeof(m_media_search_buf));
    if (m_media_search_buf[0] != '\0') {
        ImGui::SameLine();
        if (ImGui::SmallButton("Clear##MediaFilterClear")) {
            m_media_search_buf[0] = '\0';
        }
    }
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, pal.text_muted);
    ImGui::TextUnformatted("Tip: Click any disk card to edit its Set/Group, Label, or Description.");
    ImGui::PopStyleColor();

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    // Removable USB / Optical Drives strip (zero per-frame SQLite; cached by KioskUsbBridge)
    const std::vector<UsbVolumeInfo> usb_volumes = KioskUsbBridge::GetInstance().GetActiveVolumes();
    const std::vector<UsbArchiveCandidate> usb_archives = KioskUsbBridge::GetInstance().GetDiscoveredArchives();
    if (!usb_volumes.empty()) {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.08f, 0.14f, 0.18f, 0.90f));
        const float strip_h = (std::min)(160.0f, 34.0f * static_cast<float>(usb_volumes.size()) + 38.0f);
        ImGui::BeginChild("##UsbVolumesStrip", ImVec2(0.0f, strip_h), true);
        ImGui::TextColored(ImVec4(0.40f, 0.90f, 0.95f, 1.0f), "Removable USB / Optical Drives (%u connected)",
                           static_cast<unsigned int>(usb_volumes.size()));
        ImGui::SameLine();
        if (ImGui::SmallButton("Rescan Drives##UsbRescan")) {
            KioskUsbBridge::GetInstance().RescanNow();
            ui.InvalidateCatalogCache();
        }
        if (!usb_archives.empty()) {
            ImGui::SameLine();
            char imp_lbl[96];
            snprintf(imp_lbl, sizeof(imp_lbl), "Import USB Archive (%u)##UsbImportBtn",
                     static_cast<unsigned int>(usb_archives.size()));
            if (ImGui::SmallButton(imp_lbl)) {
                snprintf(m_import_path_buf, sizeof(m_import_path_buf), "%s", usb_archives[0].file_path.c_str());
                m_show_file_picker = false;
                m_show_import_modal = true;
                m_import_item_type = "GAME";
                m_import_status_msg.clear();
            }
        }
        for (size_t vi = 0; vi < usb_volumes.size(); ++vi) {
            const UsbVolumeInfo& v = usb_volumes[vi];
            ImGui::PushID(static_cast<int>(vi));
            ImGui::Text("  [%s] %s (%s) — %d image(s), %d archive(s)",
                        v.is_optical ? "CD/DVD" : "USB",
                        v.volume_label.c_str(),
                        v.mount_path.c_str(),
                        v.media_count,
                        v.archive_count);
            ImGui::SameLine();
            if (ImGui::SmallButton("Safe Eject##UsbEject")) {
                if (!KioskUsbBridge::GetInstance().SafeUnmountDevice(v.mount_path)) {
                    ui.ShowToast("Disconnected '" + v.volume_label + "' from Kiosk (OS dismount may require manual eject).", 4.0f);
                }
                ui.InvalidateCatalogCache();
            }
            ImGui::PopID();
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
        ImGui::Spacing();
    }

    if (media.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, pal.text_muted);
        ImGui::TextWrapped("Global Media Pool is empty. Click 'Browse & Add...' above to select one or more floppy (.img/.ima) or CD-ROM (.iso/.cue) images and assign them to a named Set/Group.");
        ImGui::PopStyleColor();
        RenderImportArchiveModal();
        RenderEditMediaModal();
        if (m_picker_target == FilePickerTarget::MEDIA_POOL) {
            RenderFilePickerModal();
        }
        return;
    }

    // Filter media and group by media_group ("Ungrouped" sorted last)
    const std::string mq = ToLowerCopy(m_media_search_buf);
    std::map<std::string, std::vector<const MediaPoolRecord*> > grouped;
    std::vector<const MediaPoolRecord*> ungrouped;
    std::vector<const MediaPoolRecord*> filtered_flat;
    for (size_t i = 0; i < media.size(); ++i) {
        const MediaPoolRecord& rec = media[i];
        if (!mq.empty()) {
            const bool match =
                ToLowerCopy(rec.media_group).find(mq) != std::string::npos ||
                ToLowerCopy(rec.label_title).find(mq) != std::string::npos ||
                ToLowerCopy(rec.label_subtitle).find(mq) != std::string::npos ||
                ToLowerCopy(rec.file_path).find(mq) != std::string::npos;
            if (!match) continue;
        }
        filtered_flat.push_back(&rec);
        if (rec.media_group.empty()) {
            ungrouped.push_back(&rec);
        } else {
            grouped[rec.media_group].push_back(&rec);
        }
    }

    ImGui::BeginChild("##MediaPoolScroll", ImVec2(-1.0f, -1.0f), false);
    if (filtered_flat.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, pal.text_muted);
        ImGui::TextUnformatted("No media images match the current filter.");
        ImGui::PopStyleColor();
    } else if (m_media_view_mode == CaddyViewMode::SKEUOMORPHIC) {
        const float avail_w = ImGui::GetContentRegionAvail().x;
        const int cols = (std::max)(1, static_cast<int>(avail_w / 184.0f));

        auto render_group_cards = [&](const std::string& grp_title, const std::string& raw_group_key, const std::vector<const MediaPoolRecord*>& items) {
            if (items.empty()) return;
            char hdr[192];
            std::snprintf(hdr, sizeof(hdr), "%s (%u image%s)###mp_grp_%s",
                          grp_title.c_str(),
                          static_cast<unsigned int>(items.size()),
                          items.size() == 1 ? "" : "s",
                          grp_title.c_str());
            if (ImGui::CollapsingHeader(hdr, ImGuiTreeNodeFlags_DefaultOpen)) {
                char ren_btn[96];
                std::snprintf(ren_btn, sizeof(ren_btn), "Rename / Merge Group...##ren_%s", grp_title.c_str());
                if (ImGui::SmallButton(ren_btn)) {
                    m_rename_group_old_name = raw_group_key;
                    std::snprintf(m_rename_group_new_buf, sizeof(m_rename_group_new_buf), "%s", raw_group_key.c_str());
                    m_show_rename_group_modal = true;
                }
                ImGui::Spacing();
                for (size_t i = 0; i < items.size(); ++i) {
                    if (i % static_cast<size_t>(cols) != 0) {
                        ImGui::SameLine(0.0f, 14.0f);
                    }
                    const MediaPoolRecord& rec = *items[i];
                    DiskCardRenderParams params;
                    params.media = rec;
                    params.target_drive = (rec.media_type == "CDROM_ISO" || rec.media_type == "CDROM_CUE") ? "D" : "A";
                    params.slot_order = static_cast<int>(i) + 1;
                    params.is_mounted_active = false;
                    params.is_selected_focused = false;
                    if (DiskCaddyView::GetInstance().RenderMediaCard(params)) {
                        OpenEditMediaModal(rec);
                    }
                }
                ImGui::Spacing();
            }
        };

        for (std::map<std::string, std::vector<const MediaPoolRecord*> >::const_iterator it = grouped.begin();
             it != grouped.end(); ++it) {
            render_group_cards(it->first, it->first, it->second);
        }
        render_group_cards("Ungrouped", "", ungrouped);
    } else {
        // Bulk-select & assign group toolbar for List view
        if (ImGui::SmallButton("Select All##mp_sel_all")) {
            for (size_t i = 0; i < filtered_flat.size(); ++i) {
                m_media_pool_selected_ids.insert(filtered_flat[i]->id);
            }
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Clear Sel##mp_sel_clr")) {
            m_media_pool_selected_ids.clear();
        }
        if (!m_media_pool_selected_ids.empty()) {
            // Suggest folder name from the first selected media record
            std::string bulk_folder_hint;
            for (size_t i = 0; i < filtered_flat.size(); ++i) {
                if (m_media_pool_selected_ids.find(filtered_flat[i]->id) != m_media_pool_selected_ids.end()) {
                    bulk_folder_hint = DiskCaddyView::DeriveDefaultMediaGroup(filtered_flat[i]->file_path);
                    if (!bulk_folder_hint.empty()) break;
                }
            }
            ImGui::SameLine(0.0f, 12.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, pal.accent);
            ImGui::Text("Selected (%u) -> Group:", static_cast<unsigned int>(m_media_pool_selected_ids.size()));
            ImGui::PopStyleColor();
            ImGui::SameLine();
            ImGui::SetNextItemWidth(160.0f);
            ImGui::InputTextWithHint("##BulkGroupInput", "New or existing group...", m_bulk_group_buf, sizeof(m_bulk_group_buf));
            ImGui::SameLine();
            RenderGroupPickerCombo("##BulkGroupPick", m_bulk_group_buf, sizeof(m_bulk_group_buf), bulk_folder_hint);
            ImGui::SameLine();
            if (ImGui::SmallButton("Assign Group##mp_bulk_apply")) {
                std::vector<std::string> ids(m_media_pool_selected_ids.begin(), m_media_pool_selected_ids.end());
                const std::string target_grp(m_bulk_group_buf);
                if (KioskDatabase::GetInstance().AssignMediaGroupBatch(ids, target_grp)) {
                    ui.InvalidateCatalogCache();
                    char tbuf[160];
                    std::snprintf(tbuf, sizeof(tbuf), "Assigned %u image%s to '%s'",
                                  static_cast<unsigned int>(ids.size()),
                                  ids.size() == 1 ? "" : "s",
                                  target_grp.empty() ? "Ungrouped" : target_grp.c_str());
                    ui.ShowToast(tbuf);
                    m_media_pool_selected_ids.clear();
                }
            }
        }
        ImGui::Spacing();

        if (ImGui::BeginTable("##MediaPoolTable", 6, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY)) {
            ImGui::TableSetupColumn("Sel", ImGuiTableColumnFlags_WidthFixed, 34.0f);
            ImGui::TableSetupColumn("Set / Group", ImGuiTableColumnFlags_WidthFixed, 155.0f);
            ImGui::TableSetupColumn("Label", ImGuiTableColumnFlags_WidthStretch, 0.9f);
            ImGui::TableSetupColumn("Description", ImGuiTableColumnFlags_WidthStretch, 1.1f);
            ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 110.0f);
            ImGui::TableSetupColumn("Actions", ImGuiTableColumnFlags_WidthFixed, 125.0f);
            ImGui::TableHeadersRow();

            for (size_t i = 0; i < filtered_flat.size(); ++i) {
                const MediaPoolRecord& rec = *filtered_flat[i];
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                bool is_checked = (m_media_pool_selected_ids.find(rec.id) != m_media_pool_selected_ids.end());
                char chk_id[48];
                std::snprintf(chk_id, sizeof(chk_id), "##mp_chk_%u", static_cast<unsigned int>(i));
                if (ImGui::Checkbox(chk_id, &is_checked)) {
                    if (is_checked) m_media_pool_selected_ids.insert(rec.id);
                    else m_media_pool_selected_ids.erase(rec.id);
                }

                ImGui::TableSetColumnIndex(1);
                if (rec.media_group.empty()) {
                    ImGui::PushStyleColor(ImGuiCol_Text, pal.text_muted);
                    ImGui::TextUnformatted("Ungrouped");
                    ImGui::PopStyleColor();
                } else {
                    ImGui::PushStyleColor(ImGuiCol_Text, pal.accent);
                    ImGui::TextUnformatted(rec.media_group.c_str());
                    ImGui::PopStyleColor();
                }
                ImGui::TableSetColumnIndex(2);
                ImGui::TextUnformatted(rec.label_title.c_str());
                ImGui::TableSetColumnIndex(3);
                ImGui::TextUnformatted(rec.label_subtitle.c_str());
                ImGui::TableSetColumnIndex(4);
                ImGui::TextUnformatted(MediaInspector::HumanReadableMediaTypeBadge(rec.media_type).c_str());
                ImGui::TableSetColumnIndex(5);
                char edit_id[48];
                std::snprintf(edit_id, sizeof(edit_id), "Edit##mp_ed_%u", static_cast<unsigned int>(i));
                if (ImGui::SmallButton(edit_id)) {
                    OpenEditMediaModal(rec);
                }
                ImGui::SameLine();
                char del_id[48];
                std::snprintf(del_id, sizeof(del_id), "Remove##mp_%u", static_cast<unsigned int>(i));
                if (ImGui::SmallButton(del_id)) {
                    if (KioskDatabase::GetInstance().DeleteMedia(rec.id)) {
                        m_media_pool_selected_ids.erase(rec.id);
                        ui.InvalidateCatalogCache();
                        ui.ShowToast("Removed media from Global Pool");
                    }
                }
            }
            ImGui::EndTable();
        }
    }
    ImGui::EndChild();
    RenderImportArchiveModal();
    RenderEditMediaModal();
    RenderRenameGroupModal();
    if (m_picker_target == FilePickerTarget::MEDIA_POOL) {
        RenderFilePickerModal();
    }
}

void ViewCarousel::OpenEditMediaModal(const MediaPoolRecord& rec) {
    m_edit_media_rec = rec;
    std::snprintf(m_edit_media_group_buf, sizeof(m_edit_media_group_buf), "%s", rec.media_group.c_str());
    std::snprintf(m_edit_media_title_buf, sizeof(m_edit_media_title_buf), "%s", rec.label_title.c_str());
    std::snprintf(m_edit_media_subtitle_buf, sizeof(m_edit_media_subtitle_buf), "%s", rec.label_subtitle.c_str());
    m_edit_media_wp = rec.is_write_protected;
    m_show_edit_media_modal = true;
}

void ViewCarousel::RenderEditMediaModal() {
    static const char* kEditPopupId = "Edit Media Details###KioskEditMediaModal";
    if (m_show_edit_media_modal && !ImGui::IsPopupOpen(kEditPopupId)) {
        ImGui::OpenPopup(kEditPopupId);
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    if (vp) {
        const float mw = (std::min)(520.0f, (std::max)(320.0f, vp->WorkSize.x - 24.0f));
        const float mh = (std::min)(305.0f, (std::max)(240.0f, vp->WorkSize.y - 24.0f));
        ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(mw, mh), ImGuiCond_Always);
    }

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::BeginPopupModal(kEditPopupId, &m_show_edit_media_modal, flags)) {
        if (!m_show_edit_media_modal) {
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }

        KioskUI& ui = KioskUI::GetInstance();
        const KioskThemePalette& pal = ui.GetThemePalette();

        ImGui::PushStyleColor(ImGuiCol_Text, pal.text_muted);
        ImGui::TextWrapped("File: %s", m_edit_media_rec.file_path.c_str());
        ImGui::PopStyleColor();
        ImGui::Separator();
        ImGui::Spacing();

        ImGui::Text("Set / Group Name:");
        const std::string file_folder_hint = DiskCaddyView::DeriveDefaultMediaGroup(m_edit_media_rec.file_path);
        ImGui::SetNextItemWidth((std::max)(160.0f, ImGui::GetContentRegionAvail().x - 118.0f));
        ImGui::InputTextWithHint("##EditMediaGroup", "e.g. MS-DOS 6.22, WordPerfect51...", m_edit_media_group_buf, sizeof(m_edit_media_group_buf));
        ImGui::SameLine();
        RenderGroupPickerCombo("##EditGroupPick", m_edit_media_group_buf, sizeof(m_edit_media_group_buf), file_folder_hint);

        ImGui::Text("Disk Label / Title:");
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##EditMediaTitle", "e.g. Disk 1 - Setup", m_edit_media_title_buf, sizeof(m_edit_media_title_buf));

        ImGui::Text("Description / Subtitle:");
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##EditMediaSubtitle", "e.g. Bootable Installer Disk 1 of 3", m_edit_media_subtitle_buf, sizeof(m_edit_media_subtitle_buf));

        ImGui::Checkbox("Write-Protected (Read-Only)", &m_edit_media_wp);

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        if (ImGui::Button("Save Changes", ImVec2(130.0f, 30.0f))) {
            MediaPoolRecord updated = m_edit_media_rec;
            updated.media_group = m_edit_media_group_buf;
            if (m_edit_media_title_buf[0] != '\0') {
                updated.label_title = m_edit_media_title_buf;
            }
            updated.label_subtitle = m_edit_media_subtitle_buf;
            updated.is_write_protected = m_edit_media_wp;
            if (KioskDatabase::GetInstance().UpdateMedia(updated)) {
                ui.InvalidateCatalogCache();
                ui.ShowToast("Updated '" + DiskCaddyView::FormatMediaDisplayName(updated) + "'");
            }
            m_show_edit_media_modal = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Remove from Pool", ImVec2(145.0f, 30.0f))) {
            if (KioskDatabase::GetInstance().DeleteMedia(m_edit_media_rec.id)) {
                ui.InvalidateCatalogCache();
                ui.ShowToast("Removed '" + m_edit_media_rec.label_title + "' from Media Pool");
            }
            m_show_edit_media_modal = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(95.0f, 30.0f))) {
            m_show_edit_media_modal = false;
            ImGui::CloseCurrentPopup();
        }

        ImGui::EndPopup();
    }
}

void ViewCarousel::RenderGroupPickerCombo(
    const char* combo_id,
    char* target_buf,
    size_t buf_size,
    const std::string& folder_suggestion
) {
    if (!target_buf || buf_size == 0) return;

    KioskUI& ui = KioskUI::GetInstance();
    const std::vector<MediaPoolRecord>& media = ui.GetCachedMedia();
    const std::vector<OSDistributionRecord>& os_dists = ui.GetCachedOSDistributions();

    std::set<std::string> existing_groups;
    for (size_t i = 0; i < media.size(); ++i) {
        if (!media[i].media_group.empty()) {
            existing_groups.insert(media[i].media_group);
        }
    }

    ImGui::SetNextItemWidth(110.0f);
    if (ImGui::BeginCombo(combo_id, "Pick...")) {
        // 1. Containing folder suggestion (e.g. "WordPerfect51")
        if (!folder_suggestion.empty()) {
            ImGui::BeginDisabled();
            ImGui::Selectable("-- Folder Name --", false);
            ImGui::EndDisabled();
            std::string folder_lbl = "Folder: " + folder_suggestion + "##grp_folder";
            if (ImGui::Selectable(folder_lbl.c_str(), std::string(target_buf) == folder_suggestion)) {
                std::snprintf(target_buf, buf_size, "%s", folder_suggestion.c_str());
            }
            ImGui::Separator();
        }

        // 2. Existing groups in Global Media Pool + Ungrouped
        ImGui::BeginDisabled();
        ImGui::Selectable("-- Existing Groups --", false);
        ImGui::EndDisabled();
        for (std::set<std::string>::const_iterator it = existing_groups.begin();
             it != existing_groups.end(); ++it) {
            std::string item_id = *it + "##grp_exist_" + *it;
            if (ImGui::Selectable(item_id.c_str(), std::string(target_buf) == *it)) {
                std::snprintf(target_buf, buf_size, "%s", it->c_str());
            }
        }
        if (ImGui::Selectable("(Ungrouped)##grp_none", target_buf[0] == '\0')) {
            target_buf[0] = '\0';
        }

        // 3. Seeded OS Presets
        if (!os_dists.empty()) {
            ImGui::Separator();
            ImGui::BeginDisabled();
            ImGui::Selectable("-- OS Presets --", false);
            ImGui::EndDisabled();
            for (size_t i = 0; i < os_dists.size(); ++i) {
                const std::string& os_name = os_dists[i].display_name;
                std::string item_id = os_name + "##grp_os_" + os_dists[i].id;
                if (ImGui::Selectable(item_id.c_str(), std::string(target_buf) == os_name)) {
                    std::snprintf(target_buf, buf_size, "%s", os_name.c_str());
                }
            }
        }
        ImGui::EndCombo();
    }
}

void ViewCarousel::RenderRenameGroupModal() {
    static const char* kRenamePopupId = "Rename / Merge Media Group###KioskRenameGroupModal";
    if (m_show_rename_group_modal && !ImGui::IsPopupOpen(kRenamePopupId)) {
        ImGui::OpenPopup(kRenamePopupId);
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    if (vp) {
        const float mw = (std::min)(500.0f, (std::max)(320.0f, vp->WorkSize.x - 24.0f));
        const float mh = (std::min)(215.0f, (std::max)(180.0f, vp->WorkSize.y - 24.0f));
        ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(mw, mh), ImGuiCond_Always);
    }

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::BeginPopupModal(kRenamePopupId, &m_show_rename_group_modal, flags)) {
        if (!m_show_rename_group_modal) {
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }

        KioskUI& ui = KioskUI::GetInstance();
        const KioskThemePalette& pal = ui.GetThemePalette();

        // Derive a folder hint from the first media item in the group being renamed
        std::string folder_hint;
        const std::vector<MediaPoolRecord>& pool = ui.GetCachedMedia();
        for (size_t i = 0; i < pool.size(); ++i) {
            if (pool[i].media_group == m_rename_group_old_name) {
                folder_hint = DiskCaddyView::DeriveDefaultMediaGroup(pool[i].file_path);
                if (!folder_hint.empty()) break;
            }
        }

        ImGui::Text("Current Group: %s",
                    m_rename_group_old_name.empty() ? "Ungrouped" : m_rename_group_old_name.c_str());
        ImGui::PushStyleColor(ImGuiCol_Text, pal.text_muted);
        ImGui::TextWrapped("Enter a new name or pick an existing group to merge all disks into it. Leave blank for Ungrouped.");
        ImGui::PopStyleColor();
        ImGui::Spacing();

        ImGui::Text("New Group Name:");
        ImGui::SetNextItemWidth((std::max)(160.0f, ImGui::GetContentRegionAvail().x - 118.0f));
        ImGui::InputTextWithHint("##RenameGroupNew", "New or existing group name...", m_rename_group_new_buf, sizeof(m_rename_group_new_buf));
        ImGui::SameLine();
        RenderGroupPickerCombo("##RenameGroupPick", m_rename_group_new_buf, sizeof(m_rename_group_new_buf), folder_hint);

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        if (ImGui::Button("Apply to Group", ImVec2(140.0f, 30.0f))) {
            const std::string new_name(m_rename_group_new_buf);
            if (KioskDatabase::GetInstance().RenameMediaGroup(m_rename_group_old_name, new_name)) {
                ui.InvalidateCatalogCache();
                ui.ShowToast("Updated group to '" + (new_name.empty() ? std::string("Ungrouped") : new_name) + "'");
            }
            m_show_rename_group_modal = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(95.0f, 30.0f))) {
            m_show_rename_group_modal = false;
            ImGui::CloseCurrentPopup();
        }

        ImGui::EndPopup();
    }
}

#endif // defined(C_KIOSK)
