#include "config.h"

#if defined(C_KIOSK)

// In-kiosk Dear ImGui file/folder picker (no OS dialogs).

#include "../view_carousel.h"
#include "../kiosk_ui.h"
#include "../view_disk_caddy.h"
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

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <direct.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

using kiosk_carousel::ToLowerCopy;

namespace {

#if defined(_WIN32)
std::wstring PickerUtf8ToWide(const std::string& s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return std::wstring();
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &w[0], n);
    return w;
}

std::string PickerWideToUtf8(const std::wstring& w) {
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return std::string();
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), &s[0], n, nullptr, nullptr);
    return s;
}
#endif

bool PickerIsDirectory(const std::string& path) {
    if (path.empty()) return false;
#if defined(_WIN32)
    DWORD attr = GetFileAttributesW(PickerUtf8ToWide(path).c_str());
    return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) != 0);
#else
    struct stat st;
    return (stat(path.c_str(), &st) == 0) && S_ISDIR(st.st_mode);
#endif
}

std::string PickerGetCwd() {
#if defined(_WIN32)
    wchar_t buf[1024];
    DWORD n = GetCurrentDirectoryW(1024, buf);
    if (n > 0 && n < 1024) return PickerWideToUtf8(std::wstring(buf, n));
    return "C:\\";
#else
    char buf[1024];
    if (getcwd(buf, sizeof(buf)) != nullptr) return std::string(buf);
    return "/";
#endif
}

std::string PickerGetHomeDir() {
#if defined(_WIN32)
    const wchar_t* up = _wgetenv(L"USERPROFILE"); // Wide: the narrow value is in the ANSI code page
    if (up && *up) {
        const std::string utf8 = PickerWideToUtf8(up);
        if (!utf8.empty()) return utf8;
    }
    return PickerGetCwd();
#else
    const char* home = std::getenv("HOME");
    if (home && *home) return std::string(home);
    return "/";
#endif
}

std::string PickerNormalizeDir(const std::string& p) {
    if (p.empty()) return "";
    std::string out = p;
#if defined(_WIN32)
    for (size_t i = 0; i < out.size(); ++i) {
        if (out[i] == '/') out[i] = '\\';
    }
    while (out.size() > 3 && out.back() == '\\') out.pop_back();
    if (out.size() == 2 && out[1] == ':') out.push_back('\\');
#else
    for (size_t i = 0; i < out.size(); ++i) {
        if (out[i] == '\\') out[i] = '/';
    }
    while (out.size() > 1 && out.back() == '/') out.pop_back();
#endif
    return out;
}

std::string PickerParentDir(const std::string& p) {
    std::string np = PickerNormalizeDir(p);
    if (np.empty()) return "";
#if defined(_WIN32)
    // At drive root like "C:\", go up to Drive List ("")
    if (np.size() <= 3 && np.size() >= 2 && np[1] == ':') return "";
    size_t pos = np.find_last_of('\\');
    if (pos == std::string::npos) return "";
    if (pos == 2 && np[1] == ':') return np.substr(0, 3);
    return np.substr(0, pos);
#else
    if (np == "/") return "/";
    size_t pos = np.find_last_of('/');
    if (pos == std::string::npos || pos == 0) return "/";
    return np.substr(0, pos);
#endif
}

std::string PickerJoin(const std::string& dir, const std::string& name) {
    if (dir.empty()) return name;
#if defined(_WIN32)
    if (dir.back() == '\\' || dir.back() == '/') return dir + name;
    return dir + "\\" + name;
#else
    if (dir.back() == '/') return dir + name;
    return dir + "/" + name;
#endif
}


std::string PickerFormatSize(uint64_t bytes) {
    char buf[32];
    if (bytes >= 1024ULL * 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else if (bytes >= 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%.1f KB", static_cast<double>(bytes) / 1024.0);
    } else {
        std::snprintf(buf, sizeof(buf), "%u B", static_cast<unsigned int>(bytes));
    }
    return std::string(buf);
}

std::string NormalizePathKey(const std::string& p) {
    std::string out = PickerNormalizeDir(p);
#if defined(_WIN32)
    out = ToLowerCopy(out);
#endif
    return out;
}


} // anonymous namespace

void ViewCarousel::OpenFilePicker(const std::string& initial_dir, FilePickerTarget target) {
    m_picker_target = target;
    m_picker_filter_ext = true;
    m_picker_multi_selected.clear();
    m_picker_status_msg.clear();

    std::string start_dir;
    if (!initial_dir.empty()) {
        std::string norm = PickerNormalizeDir(initial_dir);
        if (PickerIsDirectory(norm)) {
            start_dir = norm;
        } else if (norm.find_last_of("\\/") != std::string::npos) {
            std::string parent = PickerParentDir(norm);
            if (!parent.empty() && PickerIsDirectory(parent)) {
                start_dir = parent;
            }
        }
    }
    if (start_dir.empty()) {
        const std::string& remembered = (target == FilePickerTarget::MEDIA_POOL)
                                            ? m_last_media_picker_dir
                                            : m_last_import_picker_dir;
        if (!remembered.empty() && PickerIsDirectory(remembered)) {
            start_dir = remembered;
        }
    }
    if (start_dir.empty()) {
        start_dir = PickerGetCwd();
    }
    m_picker_current_dir = start_dir;
    m_picker_selected_idx = -1;
    RefreshFilePickerEntries();
    m_show_file_picker = true;
}

void ViewCarousel::RefreshFilePickerEntries() {
    m_picker_entries.clear();
    m_picker_selected_idx = -1;
    m_picker_multi_selected.clear();

    if (!m_picker_current_dir.empty()) {
        if (m_picker_target == FilePickerTarget::MEDIA_POOL) {
            m_last_media_picker_dir = m_picker_current_dir;
            std::string derived = DiskCaddyView::DeriveDefaultMediaGroup(PickerJoin(m_picker_current_dir, "disk.img"));
            std::snprintf(m_picker_group_buf, sizeof(m_picker_group_buf), "%s", derived.c_str());
        } else {
            m_last_import_picker_dir = m_picker_current_dir;
        }
    } else if (m_picker_target == FilePickerTarget::MEDIA_POOL) {
        m_picker_group_buf[0] = '\0';
    }

#if defined(_WIN32)
    if (m_picker_current_dir.empty()) {
        // Drive root listing (C:\, D:\, ...)
        DWORD mask = GetLogicalDrives();
        for (int i = 0; i < 26; ++i) {
            if (mask & (1U << i)) {
                std::string drv;
                drv.push_back(static_cast<char>('A' + i));
                drv += ":\\";
                FilePickerEntry e;
                e.name = drv;
                e.full_path = drv;
                e.is_dir = true;
                m_picker_entries.push_back(e);
            }
        }
        return;
    }

    std::wstring pattern = PickerUtf8ToWide(PickerJoin(m_picker_current_dir, "*"));
    WIN32_FIND_DATAW ffd;
    HANDLE h = FindFirstFileW(pattern.c_str(), &ffd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            std::string name = PickerWideToUtf8(ffd.cFileName);
            if (name == "." || name == "..") continue;
            bool is_dir = ((ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0);
            if (!is_dir && m_picker_filter_ext && !MatchesFilePickerFilter(name, m_picker_target)) {
                continue;
            }
            FilePickerEntry e;
            e.name = name;
            e.full_path = PickerJoin(m_picker_current_dir, name);
            e.is_dir = is_dir;
            ULARGE_INTEGER sz;
            sz.LowPart = ffd.nFileSizeLow;
            sz.HighPart = ffd.nFileSizeHigh;
            e.size_bytes = is_dir ? 0ULL : sz.QuadPart;
            m_picker_entries.push_back(e);
        } while (FindNextFileW(h, &ffd));
        FindClose(h);
    }
#else
    if (m_picker_current_dir.empty()) {
        m_picker_current_dir = "/";
    }
    DIR* d = opendir(m_picker_current_dir.c_str());
    if (d) {
        struct dirent* ent = nullptr;
        while ((ent = readdir(d)) != nullptr) {
            std::string name(ent->d_name);
            if (name == "." || name == "..") continue;
            std::string full = PickerJoin(m_picker_current_dir, name);
            struct stat st;
            bool is_dir = false;
            uint64_t sz = 0;
            if (stat(full.c_str(), &st) == 0) {
                is_dir = S_ISDIR(st.st_mode);
                sz = is_dir ? 0ULL : static_cast<uint64_t>(st.st_size);
            }
            if (!is_dir && m_picker_filter_ext && !MatchesFilePickerFilter(name, m_picker_target)) {
                continue;
            }
            FilePickerEntry e;
            e.name = name;
            e.full_path = full;
            e.is_dir = is_dir;
            e.size_bytes = sz;
            m_picker_entries.push_back(e);
        }
        closedir(d);
    }
#endif

    std::sort(m_picker_entries.begin(), m_picker_entries.end(),
              [](const FilePickerEntry& a, const FilePickerEntry& b) {
                  if (a.is_dir != b.is_dir) return a.is_dir;
                  return ToLowerCopy(a.name) < ToLowerCopy(b.name);
              });
}

void ViewCarousel::RenderFilePickerModal() {
    const bool is_media_mode = (m_picker_target == FilePickerTarget::MEDIA_POOL);
    const char* popup_id = is_media_mode
                               ? "Add Disk Images to Media Pool###KioskFilePickerModal"
                               : "Select Archive or Folder###KioskFilePickerModal";
    if (m_show_file_picker && !ImGui::IsPopupOpen(popup_id)) {
        ImGui::OpenPopup(popup_id);
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    if (vp) {
        const float mw = (std::min)(680.0f, (std::max)(380.0f, vp->WorkSize.x - 24.0f));
        const float mh = (std::min)(470.0f, (std::max)(310.0f, vp->WorkSize.y - 24.0f));
        ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(mw, mh), ImGuiCond_Always);
    }

    auto apply_picked_path = [&](const std::string& picked, bool is_folder) {
        if (picked.size() >= sizeof(m_import_path_buf)) {
            m_import_status_msg = is_folder
                                      ? "Selected folder path exceeds maximum supported length."
                                      : "Selected path exceeds maximum supported length.";
        } else {
            std::snprintf(m_import_path_buf, sizeof(m_import_path_buf), "%s", picked.c_str());
            m_import_status_msg.clear();
        }
    };

    auto add_media_batch = [&](const std::vector<std::string>& paths) {
        if (paths.empty()) return;
        int already = 0;
        int failed = 0;
        const std::string grp(m_picker_group_buf);
        const int added = AddMultipleMediaFilesToPool(paths, already, failed, grp);
        char msg[192];
        if (added > 0 && already == 0 && failed == 0) {
            std::snprintf(msg, sizeof(msg), "Added %d disk image%s to Media Pool.",
                          added, added == 1 ? "" : "s");
        } else if (added > 0) {
            std::snprintf(msg, sizeof(msg), "Added %d image%s (%d already in pool, %d unsupported).",
                          added, added == 1 ? "" : "s", already, failed);
        } else if (already > 0 && failed == 0) {
            std::snprintf(msg, sizeof(msg), "%d selected image%s already in Media Pool.",
                          already, already == 1 ? "" : "s");
        } else {
            std::snprintf(msg, sizeof(msg), "Could not add selected file%s (unsupported or unreadable).",
                          paths.size() == 1 ? "" : "s");
        }
        m_picker_status_msg = msg;
        KioskUI::GetInstance().ShowToast(msg);
        m_picker_multi_selected.clear();
    };

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::BeginPopupModal(popup_id, &m_show_file_picker, flags)) {
        if (!m_show_file_picker) {
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }

        KioskUI& ui = KioskUI::GetInstance();
        const KioskThemePalette& pal = ui.GetThemePalette();

        // Build lookup set of paths already in Global Media Pool (zero SQLite queries — uses cache)
        std::set<std::string> existing_pool_paths;
        if (is_media_mode) {
            const std::vector<MediaPoolRecord>& pool = ui.GetCachedMedia();
            for (size_t i = 0; i < pool.size(); ++i) {
                existing_pool_paths.insert(NormalizePathKey(pool[i].file_path));
            }
        }

        // Top navigation bar
        if (ImGui::Button("Up (..)")) {
            m_picker_current_dir = PickerParentDir(m_picker_current_dir);
            RefreshFilePickerEntries();
        }
        ImGui::SameLine();
#if defined(_WIN32)
        if (ImGui::Button("Drives")) {
            m_picker_current_dir.clear();
            RefreshFilePickerEntries();
        }
#else
        if (ImGui::Button("/")) {
            m_picker_current_dir = "/";
            RefreshFilePickerEntries();
        }
#endif
        ImGui::SameLine();
        if (ImGui::Button("Home")) {
            m_picker_current_dir = PickerGetHomeDir();
            RefreshFilePickerEntries();
        }
        ImGui::SameLine();
        if (ImGui::Button("App Dir")) {
            m_picker_current_dir = PickerGetCwd();
            RefreshFilePickerEntries();
        }
        ImGui::SameLine();
        const char* filter_label = is_media_mode ? "Disk images only" : ".exe / .zip only";
        if (ImGui::Checkbox(filter_label, &m_picker_filter_ext)) {
            RefreshFilePickerEntries();
        }

        ImGui::PushStyleColor(ImGuiCol_Text, pal.accent);
        ImGui::TextWrapped("Location: %s", m_picker_current_dir.empty() ? "(Drives)" : m_picker_current_dir.c_str());
        ImGui::PopStyleColor();
        if (is_media_mode) {
            const std::string cur_folder_hint =
                m_picker_current_dir.empty()
                    ? ""
                    : DiskCaddyView::DeriveDefaultMediaGroup(PickerJoin(m_picker_current_dir, "disk.img"));
            ImGui::AlignTextToFramePadding();
            ImGui::Text("Set / Group:");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(220.0f);
            ImGui::InputTextWithHint("##PickerMediaGroup", "e.g. MS-DOS 6.22, WordPerfect51...", m_picker_group_buf, sizeof(m_picker_group_buf));
            ImGui::SameLine();
            RenderGroupPickerCombo("##PickerGroupPick", m_picker_group_buf, sizeof(m_picker_group_buf), cur_folder_hint);
        }
        ImGui::Separator();

        // Count addable (not-yet-in-pool) files in the current directory for media mode
        std::vector<std::string> addable_files_in_dir;
        if (is_media_mode) {
            for (size_t i = 0; i < m_picker_entries.size(); ++i) {
                if (!m_picker_entries[i].is_dir &&
                    existing_pool_paths.find(NormalizePathKey(m_picker_entries[i].full_path)) == existing_pool_paths.end()) {
                    addable_files_in_dir.push_back(m_picker_entries[i].full_path);
                }
            }
        }

        // Scrollable directory / file listing
        const float footer_reserve = m_picker_status_msg.empty() ? 48.0f : 72.0f;
        const float list_h = (std::max)(120.0f, ImGui::GetContentRegionAvail().y - footer_reserve);
        const int col_count = is_media_mode ? 4 : 3;
        if (ImGui::BeginTable("##KioskFilePickerTable", col_count,
                              ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH,
                              ImVec2(-1.0f, list_h))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            if (is_media_mode) {
                ImGui::TableSetupColumn("Sel", ImGuiTableColumnFlags_WidthFixed, 34.0f);
            }
            ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 64.0f);
            ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, 84.0f);
            ImGui::TableHeadersRow();

            int navigate_idx = -1;
            int pick_file_idx = -1;

            for (size_t i = 0; i < m_picker_entries.size(); ++i) {
                const FilePickerEntry& entry = m_picker_entries[i];
                const bool in_pool = is_media_mode && !entry.is_dir &&
                                     (existing_pool_paths.find(NormalizePathKey(entry.full_path)) != existing_pool_paths.end());
                ImGui::TableNextRow();
                int col = 0;

                if (is_media_mode) {
                    ImGui::TableSetColumnIndex(col++);
                    if (!entry.is_dir) {
                        const bool checked = (m_picker_multi_selected.find(entry.full_path) != m_picker_multi_selected.end());
                        ImGui::PushStyleColor(ImGuiCol_Text, checked ? pal.accent : pal.text_muted);
                        ImGui::TextUnformatted(checked ? "[x]" : "[ ]");
                        ImGui::PopStyleColor();
                    }
                }

                ImGui::TableSetColumnIndex(col++);

                const char* badge = "[FILE]";
                if (entry.is_dir) {
                    badge = "[DIR]";
                } else {
                    std::string low = ToLowerCopy(entry.name);
                    if (low.size() >= 4) {
                        std::string ext = low.substr(low.size() - 4);
                        if (ext == ".zip")      badge = "[ZIP]";
                        else if (ext == ".exe") badge = "[EXE]";
                        else if (ext == ".iso") badge = "[ISO]";
                        else if (ext == ".cue") badge = "[CUE]";
                        else if (ext == ".bin") badge = "[BIN]";
                        else if (ext == ".img") badge = "[IMG]";
                        else if (ext == ".ima") badge = "[IMA]";
                        else if (ext == ".vfd") badge = "[VFD]";
                        else if (ext == ".flp") badge = "[FLP]";
                    }
                }

                const bool is_sel = is_media_mode
                                        ? ((!entry.is_dir && m_picker_multi_selected.find(entry.full_path) != m_picker_multi_selected.end()) ||
                                           (entry.is_dir && static_cast<int>(i) == m_picker_selected_idx))
                                        : (static_cast<int>(i) == m_picker_selected_idx);
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::Selectable(badge, is_sel, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)) {
                    m_picker_selected_idx = static_cast<int>(i);
                    if (ImGui::IsMouseDoubleClicked(0)) {
                        if (entry.is_dir) {
                            navigate_idx = static_cast<int>(i);
                        } else {
                            pick_file_idx = static_cast<int>(i);
                        }
                    } else if (is_media_mode && !entry.is_dir) {
                        if (m_picker_multi_selected.find(entry.full_path) != m_picker_multi_selected.end()) {
                            m_picker_multi_selected.erase(entry.full_path);
                        } else {
                            m_picker_multi_selected.insert(entry.full_path);
                        }
                    }
                }
                ImGui::PopID();

                ImGui::TableSetColumnIndex(col++);
                if (in_pool) {
                    ImGui::PushStyleColor(ImGuiCol_Text, pal.text_muted);
                    ImGui::Text("%s  [IN POOL]", entry.name.c_str());
                    ImGui::PopStyleColor();
                } else {
                    ImGui::TextUnformatted(entry.name.c_str());
                }

                ImGui::TableSetColumnIndex(col++);
                if (!entry.is_dir) {
                    std::string sz_str = PickerFormatSize(entry.size_bytes);
                    ImGui::TextUnformatted(sz_str.c_str());
                } else {
                    ImGui::TextUnformatted("--");
                }
            }
            ImGui::EndTable();

            if (navigate_idx >= 0) {
                m_picker_current_dir = m_picker_entries[static_cast<size_t>(navigate_idx)].full_path;
                RefreshFilePickerEntries();
            } else if (pick_file_idx >= 0) {
                const std::string picked = m_picker_entries[static_cast<size_t>(pick_file_idx)].full_path;
                if (is_media_mode) {
                    std::vector<std::string> single(1, picked);
                    add_media_batch(single);
                } else {
                    apply_picked_path(picked, false);
                    m_show_file_picker = false;
                    ImGui::CloseCurrentPopup();
                }
            }
        }

        if (!m_picker_status_msg.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, pal.accent);
            ImGui::TextUnformatted(m_picker_status_msg.c_str());
            ImGui::PopStyleColor();
        }

        ImGui::Separator();
        ImGui::Spacing();

        const bool has_sel = (m_picker_selected_idx >= 0 &&
                              m_picker_selected_idx < static_cast<int>(m_picker_entries.size()));
        const bool sel_is_dir = has_sel && m_picker_entries[static_cast<size_t>(m_picker_selected_idx)].is_dir;

        if (is_media_mode) {
            if (sel_is_dir && m_picker_multi_selected.empty()) {
                if (ImGui::Button("Open Folder", ImVec2(120.0f, 30.0f))) {
                    m_picker_current_dir = m_picker_entries[static_cast<size_t>(m_picker_selected_idx)].full_path;
                    RefreshFilePickerEntries();
                }
            } else {
                const int sel_count = static_cast<int>(m_picker_multi_selected.size());
                char add_btn[48];
                if (sel_count > 0) {
                    std::snprintf(add_btn, sizeof(add_btn), "Add Selected (%d)", sel_count);
                } else {
                    std::snprintf(add_btn, sizeof(add_btn), "Add Selected");
                }
                if (sel_count == 0) ImGui::BeginDisabled();
                if (ImGui::Button(add_btn, ImVec2(145.0f, 30.0f))) {
                    std::vector<std::string> batch(m_picker_multi_selected.begin(), m_picker_multi_selected.end());
                    add_media_batch(batch);
                }
                if (sel_count == 0) ImGui::EndDisabled();
            }

            ImGui::SameLine();
            const bool can_select_all = !addable_files_in_dir.empty();
            if (!can_select_all && m_picker_multi_selected.empty()) ImGui::BeginDisabled();
            if (m_picker_multi_selected.size() == addable_files_in_dir.size() && !m_picker_multi_selected.empty()) {
                if (ImGui::Button("Clear Sel", ImVec2(95.0f, 30.0f))) {
                    m_picker_multi_selected.clear();
                }
            } else {
                if (ImGui::Button("Select All", ImVec2(95.0f, 30.0f))) {
                    m_picker_multi_selected.clear();
                    for (size_t i = 0; i < addable_files_in_dir.size(); ++i) {
                        m_picker_multi_selected.insert(addable_files_in_dir[i]);
                    }
                }
            }
            if (!can_select_all && m_picker_multi_selected.empty()) ImGui::EndDisabled();

            ImGui::SameLine();
            char add_all_btn[64];
            std::snprintf(add_all_btn, sizeof(add_all_btn), "Add All in Folder (%u)",
                          static_cast<unsigned int>(addable_files_in_dir.size()));
            if (addable_files_in_dir.empty()) ImGui::BeginDisabled();
            if (ImGui::Button(add_all_btn, ImVec2(180.0f, 30.0f))) {
                add_media_batch(addable_files_in_dir);
            }
            if (addable_files_in_dir.empty()) ImGui::EndDisabled();

            ImGui::SameLine();
            if (ImGui::Button("Done", ImVec2(85.0f, 30.0f))) {
                m_show_file_picker = false;
                ImGui::CloseCurrentPopup();
            }
        } else {
            if (!has_sel) ImGui::BeginDisabled();
            if (ImGui::Button(sel_is_dir ? "Open Folder" : "Select File", ImVec2(120.0f, 30.0f))) {
                const FilePickerEntry& chosen = m_picker_entries[static_cast<size_t>(m_picker_selected_idx)];
                if (chosen.is_dir) {
                    m_picker_current_dir = chosen.full_path;
                    RefreshFilePickerEntries();
                } else {
                    apply_picked_path(chosen.full_path, false);
                    m_show_file_picker = false;
                    ImGui::CloseCurrentPopup();
                }
            }
            if (!has_sel) ImGui::EndDisabled();

            ImGui::SameLine();
            const bool can_use_folder = !m_picker_current_dir.empty();
            if (!can_use_folder) ImGui::BeginDisabled();
            if (ImGui::Button("Use This Folder", ImVec2(135.0f, 30.0f))) {
                apply_picked_path(m_picker_current_dir, true);
                m_show_file_picker = false;
                ImGui::CloseCurrentPopup();
            }
            if (!can_use_folder) ImGui::EndDisabled();

            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(95.0f, 30.0f))) {
                m_show_file_picker = false;
                ImGui::CloseCurrentPopup();
            }
        }

        ImGui::EndPopup();
    }
}

#endif // defined(C_KIOSK)
