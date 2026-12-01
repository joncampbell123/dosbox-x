#include "config.h"

#if defined(C_KIOSK)

// Pure catalog / media-pool data helpers (filtering, drive compatibility, slot order, add-to-pool).

#include "../view_carousel.h"
#include "../kiosk_ui.h"
#include "../view_disk_caddy.h"
#include "../../kiosk_db.h"
#include "../../ingest/media_inspector.h"
#include "../../ingest/usb_bridge.h"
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

namespace {

std::string GenerateSimpleMediaUuid(const std::string& seed) {
    const uint32_t h1 = MediaInspector::ComputeStringCrc32(seed);
    const uint32_t h2 = MediaInspector::ComputeStringCrc32(seed + "_media_pool");
    char buf[40];
    std::snprintf(buf, sizeof(buf), "med-%08x-%04x-4%03x-8%03x-%08x",
                  h1,
                  (h2 >> 16) & 0xFFFFu,
                  (h2 >> 4) & 0x0FFFu,
                  (h1 ^ h2) & 0x0FFFu,
                  h1 ^ (h2 << 1));
    return std::string(buf);
}

bool PickerMatchesImportExt(const std::string& filename) {
    std::string low = ToLowerCopy(filename);
    if (low.size() >= 4) {
        std::string ext = low.substr(low.size() - 4);
        if (ext == ".exe" || ext == ".zip") return true;
    }
    return false;
}

bool PickerMatchesMediaExt(const std::string& filename) {
    std::string low = ToLowerCopy(filename);
    if (low.size() >= 4) {
        std::string ext = low.substr(low.size() - 4);
        if (ext == ".img" || ext == ".ima" || ext == ".iso" ||
            ext == ".cue" || ext == ".bin" || ext == ".vfd" || ext == ".flp") {
            return true;
        }
    }
    return false;
}

} // anonymous namespace

std::vector<CatalogItemRecord> ViewCarousel::FilterAndSortCatalogItems(
    const std::vector<CatalogItemRecord>& all_items,
    const std::string& item_type,
    const std::string& search_filter
) {
    const std::string q = ToLowerCopy(search_filter);
    std::vector<CatalogItemRecord> filtered;
    for (size_t i = 0; i < all_items.size(); ++i) {
        const CatalogItemRecord& item = all_items[i];
        if (!item_type.empty() && item.item_type != item_type) {
            continue;
        }
        if (!q.empty()) {
            const std::string title_low = ToLowerCopy(item.title);
            const std::string dev_low = ToLowerCopy(item.developer);
            if (title_low.find(q) == std::string::npos &&
                dev_low.find(q) == std::string::npos) {
                continue;
            }
        }
        filtered.push_back(item);
    }

    std::sort(filtered.begin(), filtered.end(),
              [](const CatalogItemRecord& a, const CatalogItemRecord& b) {
                  if (a.is_favorite != b.is_favorite) {
                      return a.is_favorite && !b.is_favorite;
                  }
                  if (a.last_launched_at != b.last_launched_at) {
                      return a.last_launched_at > b.last_launched_at;
                  }
                  return ToLowerCopy(a.title) < ToLowerCopy(b.title);
              });
    return filtered;
}

bool ViewCarousel::IsMediaCompatibleWithDrive(const std::string& media_type, const std::string& target_drive) {
    if (target_drive == "A" || target_drive == "B") {
        return media_type.find("FLOPPY_") == 0;
    }
    if (target_drive == "D" || target_drive == "E") {
        return (media_type == "CDROM_ISO" || media_type == "CDROM_CUE");
    }
    return false;
}

int ViewCarousel::ComputeNextSlotOrder(const std::vector<CaddyBindingRecord>& bindings, const std::string& target_drive) {
    int max_slot = 0;
    for (size_t i = 0; i < bindings.size(); ++i) {
        if (bindings[i].target_drive == target_drive && bindings[i].slot_order > max_slot) {
            max_slot = bindings[i].slot_order;
        }
    }
    return max_slot + 1;
}

ViewCarousel::MediaAddStatus ViewCarousel::AddMediaFileToPool(
    const std::string& file_path,
    std::string& out_label,
    const std::string& media_group
) {
    out_label.clear();
    if (file_path.empty()) return MediaAddStatus::INVALID_OR_MISSING;

    InspectedMediaInfo info;
    if (!MediaInspector::InspectMediaFile(KioskUsbBridge::GetInstance(), file_path, info)) {
        return MediaAddStatus::INVALID_OR_MISSING;
    }

    MediaPoolRecord rec;
    rec.id = GenerateSimpleMediaUuid(file_path);
    rec.file_path = file_path;
    rec.media_type = info.media_type;
    rec.physical_style = info.physical_style;
    rec.volume_label = info.volume_label;
    rec.label_title = info.label_title.empty() ? file_path : info.label_title;
    rec.label_subtitle = info.label_subtitle;
    rec.media_group = !media_group.empty() ? media_group : DiskCaddyView::DeriveDefaultMediaGroup(file_path);
    rec.has_redbook_audio = info.has_redbook_audio;
    out_label = DiskCaddyView::FormatMediaDisplayName(rec);

    if (!KioskDatabase::GetInstance().InsertMedia(rec)) {
        return MediaAddStatus::ALREADY_EXISTS;
    }
    return MediaAddStatus::ADDED;
}

int ViewCarousel::AddMultipleMediaFilesToPool(
    const std::vector<std::string>& paths,
    int& out_already_exists,
    int& out_failed,
    const std::string& media_group
) {
    out_already_exists = 0;
    out_failed = 0;
    int added = 0;
    for (size_t i = 0; i < paths.size(); ++i) {
        std::string label;
        MediaAddStatus st = AddMediaFileToPool(paths[i], label, media_group);
        if (st == MediaAddStatus::ADDED) {
            ++added;
        } else if (st == MediaAddStatus::ALREADY_EXISTS) {
            ++out_already_exists;
        } else {
            ++out_failed;
        }
    }
    if (added > 0) {
        KioskUI::GetInstance().InvalidateCatalogCache();
    }
    return added;
}

bool ViewCarousel::MatchesFilePickerFilter(const std::string& filename, FilePickerTarget target) {
    if (target == FilePickerTarget::MEDIA_POOL) {
        return PickerMatchesMediaExt(filename);
    }
    return PickerMatchesImportExt(filename);
}

#endif // defined(C_KIOSK)
