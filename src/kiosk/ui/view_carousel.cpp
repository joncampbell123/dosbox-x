#include "config.h"

#if defined(C_KIOSK)

#include "view_carousel.h"
#include "kiosk_ui.h"
#include "view_disk_caddy.h"
#include "../kiosk_main.h"
#include "../kiosk_db.h"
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

ViewCarousel& ViewCarousel::GetInstance() {
    static ViewCarousel instance;
    return instance;
}

ViewCarousel::~ViewCarousel() {
    // Background imports/scans belong to KioskJobWorker, which KioskManager::Shutdown() drains
}


void ViewCarousel::SetSearchFilter(const std::string& filter) {
    m_search_filter = filter;
    std::snprintf(m_search_buf, sizeof(m_search_buf), "%s", filter.c_str());
    m_selected_game_idx = 0;
    m_selected_app_idx = 0;
}

void ViewCarousel::ResetTransientModals() {
    m_show_context_modal = false;
    m_show_caddy_modal = false;
    m_show_delete_modal = false;
    m_show_import_modal = false;
    m_show_file_picker = false;
    m_show_edit_media_modal = false;
    m_show_rename_group_modal = false;
}


bool ViewCarousel::HandleAction(KioskHubTab active_tab, KioskInputAction action) {
    if (m_show_file_picker) {
        if (action == KioskInputAction::ACTION_BACK) {
            m_show_file_picker = false;
            return true;
        }
        return false;
    }
    if (m_show_context_modal || m_show_caddy_modal || m_show_delete_modal || m_show_import_modal || m_show_edit_media_modal || m_show_rename_group_modal) {
        if (action == KioskInputAction::ACTION_BACK) {
            m_show_context_modal = false;
            m_show_caddy_modal = false;
            m_show_delete_modal = false;
            m_show_import_modal = false;
            m_show_edit_media_modal = false;
            m_show_rename_group_modal = false;
            return true;
        }
        return false;
    }

    KioskUI& ui = KioskUI::GetInstance();
    if (active_tab == KioskHubTab::GAMES || active_tab == KioskHubTab::APPLICATIONS) {
        const std::string type = (active_tab == KioskHubTab::GAMES) ? "GAME" : "APPLICATION";
        std::vector<CatalogItemRecord> items = FilterAndSortCatalogItems(ui.GetCachedItems(), type, m_search_filter);
        int& sel = (active_tab == KioskHubTab::GAMES) ? m_selected_game_idx : m_selected_app_idx;
        if (items.empty()) {
            if (action == KioskInputAction::ACTION_CONFIRM) {
                KioskManager::GetInstance().RequestDefaultDosboxLaunch();
                return true;
            }
            return false;
        }
        const int count = static_cast<int>(items.size());
        if (sel >= count) sel = count - 1;
        if (sel < 0) sel = 0;

        if (action == KioskInputAction::NAV_LEFT) {
            sel = (sel - 1 + count) % count;
            return true;
        }
        if (action == KioskInputAction::NAV_RIGHT) {
            sel = (sel + 1) % count;
            return true;
        }
        if (action == KioskInputAction::ACTION_CONFIRM) {
            KioskManager::GetInstance().RequestLaunchItem(items[static_cast<size_t>(sel)].id);
            return true;
        }
        if (action == KioskInputAction::ACTION_FAVORITE) {
            CatalogItemRecord updated = items[static_cast<size_t>(sel)];
            updated.is_favorite = !updated.is_favorite;
            if (KioskDatabase::GetInstance().UpdateCatalogItem(updated)) {
                ui.InvalidateCatalogCache();
                ui.ShowToast(updated.is_favorite ? ("Added '" + updated.title + "' to Favorites")
                                                 : ("Removed '" + updated.title + "' from Favorites"));
            }
            return true;
        }
        if (action == KioskInputAction::ACTION_CADDY_QUEUE) {
            const CatalogItemRecord& focused = items[static_cast<size_t>(sel)];
            m_show_caddy_modal = true;
            m_caddy_modal_is_item = true;
            m_caddy_modal_target_id = focused.id;
            m_caddy_modal_target_name = focused.title;
            m_caddy_modal_bindings = KioskDatabase::GetInstance().GetCaddyBindingsForItem(focused.id);
            return true;
        }
        if (action == KioskInputAction::ACTION_CONTEXT_MENU) {
            const CatalogItemRecord& focused = items[static_cast<size_t>(sel)];
            m_show_context_modal = true;
            m_context_modal_is_item = true;
            m_context_modal_target_id = focused.id;
            m_context_modal_target_name = focused.title;
            return true;
        }
    } else if (active_tab == KioskHubTab::MACHINES) {
        const std::vector<MachineRecord>& machines = ui.GetCachedMachines();
        // Virtual slot 0 = Quick Start Default DOSBox-X; 1..N = custom machines
        const int total = static_cast<int>(machines.size()) + 1;
        if (m_selected_machine_idx >= total) m_selected_machine_idx = total - 1;
        if (m_selected_machine_idx < 0) m_selected_machine_idx = 0;

        if (action == KioskInputAction::NAV_LEFT) {
            m_selected_machine_idx = (m_selected_machine_idx - 1 + total) % total;
            return true;
        }
        if (action == KioskInputAction::NAV_RIGHT) {
            m_selected_machine_idx = (m_selected_machine_idx + 1) % total;
            return true;
        }
        if (action == KioskInputAction::ACTION_CONFIRM) {
            if (m_selected_machine_idx == 0) {
                KioskManager::GetInstance().RequestDefaultDosboxLaunch();
            } else {
                const MachineRecord& mach = machines[static_cast<size_t>(m_selected_machine_idx - 1)];
                KioskManager::GetInstance().RequestLaunchMachine(mach.id);
            }
            return true;
        }
        if (action == KioskInputAction::ACTION_CADDY_QUEUE && m_selected_machine_idx > 0) {
            const MachineRecord& mach = machines[static_cast<size_t>(m_selected_machine_idx - 1)];
            m_show_caddy_modal = true;
            m_caddy_modal_is_item = false;
            m_caddy_modal_target_id = mach.id;
            m_caddy_modal_target_name = mach.display_name;
            m_caddy_modal_bindings = KioskDatabase::GetInstance().GetCaddyBindingsForMachine(mach.id);
            return true;
        }
        if (action == KioskInputAction::ACTION_CONTEXT_MENU && m_selected_machine_idx > 0) {
            const MachineRecord& mach = machines[static_cast<size_t>(m_selected_machine_idx - 1)];
            m_show_context_modal = true;
            m_context_modal_is_item = false;
            m_context_modal_target_id = mach.id;
            m_context_modal_target_name = mach.display_name;
            return true;
        }
    } else if (active_tab == KioskHubTab::MEDIA_POOL) {
        if (action == KioskInputAction::ACTION_VIEW_TOGGLE) {
            m_media_view_mode = (m_media_view_mode == CaddyViewMode::SKEUOMORPHIC)
                                    ? CaddyViewMode::LIST
                                    : CaddyViewMode::SKEUOMORPHIC;
            return true;
        }
    }

    return false;
}

#endif // defined(C_KIOSK)
