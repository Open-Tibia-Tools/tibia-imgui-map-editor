#include "RecentMapsPanel.h"
#include "UI/Core/Theme.h"
#include "UI/Dialogs/Startup/StartupUiHelpers.h"
#include "UI/Utils/UIUtils.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include "Utils/StringCopy.h"
#include <IconsFontAwesome6.h>
#include <algorithm>
#include <format>
#include <imgui.h>

namespace MapEditor {
namespace UI {

namespace SC = SemanticColors;

bool RecentMapsPanel::matchesFilter(const RecentMapEntry &entry,
                                    std::string_view query) {
  if (query.empty()) {
    return true;
  }
  return MapEditor::Utils::containsInsensitive(entry.filename, query) ||
         MapEditor::Utils::containsInsensitive(
             MapEditor::Utils::fromUtf8Path(entry.path), query);
}

std::vector<size_t>
RecentMapsPanel::filterIndices(const std::vector<RecentMapEntry> &entries,
                               std::string_view query) {
  std::vector<size_t> indices;
  indices.reserve(entries.size());
  for (size_t i = 0; i < entries.size(); ++i) {
    if (matchesFilter(entries[i], query)) {
      indices.push_back(i);
    }
  }
  return indices;
}

size_t
RecentMapsPanel::countMissing(const std::vector<RecentMapEntry> &entries) {
  return static_cast<size_t>(std::count_if(
      entries.begin(), entries.end(),
      [](const RecentMapEntry &e) { return !e.exists; }));
}

std::string
RecentMapsPanel::formatParentSubtitle(const RecentMapEntry &entry) {
  std::filesystem::path parent = entry.path.parent_path();
  std::string folder =
      parent.empty() ? std::string("-") : MapEditor::Utils::fromUtf8Path(parent);
  if (folder.size() > 34) {
    const std::string tail = MapEditor::Utils::fromUtf8Path(parent.filename());
    if (!tail.empty()) {
      folder = ".../" + tail;
    } else {
      const size_t safe_start =
          MapEditor::Utils::utf8NextCharBoundary(folder, folder.size() - 31u);
      folder = "..." + folder.substr(safe_start);
    }
  }
  return std::format("{} | {}", folder,
                     entry.exists ? entry.last_modified : std::string("Missing"));
}

void RecentMapsPanel::render(const std::vector<RecentMapEntry> &entries) {
  const ImGuiStyle &style = ImGui::GetStyle();
  const auto filtered = filterIndices(entries, filter_buf_.data());
  const bool has_filter = (filter_buf_[0] != '\0');
  const bool has_missing = (countMissing(entries) > 0);

  const std::string count_str =
      has_filter ? std::format("{} / {}", filtered.size(), entries.size())
                 : std::format("{}", entries.size());
  renderStartupCardHeader("Recent Maps", count_str);

  const float filter_row_h = ImGui::GetFrameHeight() + style.ItemSpacing.y + 4.0f;
  ImGui::BeginChild("##RecentMapsList", ImVec2(0, -filter_row_h), false);

  const bool list_focused =
      ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) &&
      !ImGui::IsAnyItemActive();

  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,
                      ImVec2(style.ItemSpacing.x, 4.0f));
  for (size_t fi = 0; fi < filtered.size(); ++fi) {
    const size_t idx = filtered[fi];
    const auto &entry = entries[idx];
    ImGui::PushID(static_cast<int>(idx));

    const bool is_selected = (selected_index_ == static_cast<int>(idx));
    const std::string subtitle = formatParentSubtitle(entry);
    const std::string tooltip =
        MapEditor::Utils::fromUtf8Path(entry.path) +
        (entry.exists ? "\nDouble-click to open"
                      : "\n(File not found on disk)");

    StartupListCardSpec spec;
    spec.id = "##MapEntry";
    spec.icon = ICON_FA_FILE;
    spec.icon_color = entry.exists ? SC::InfoText() : SC::WarningText();
    spec.primary_text = entry.filename;
    spec.secondary_text = subtitle;
    spec.secondary_color =
        entry.exists ? SC::MutedText() : SC::WarningText();
    if (!entry.exists) {
      spec.badge_text = "Missing";
      spec.badge_bg_color = SC::WARNING;
    }
    spec.tooltip_text = tooltip;
    spec.selected = is_selected;
    spec.muted = !entry.exists;
    spec.allow_double_click = true;

    const auto card_res = renderStartupListCard(spec);
    if (card_res.clicked) {
      selected_index_ = static_cast<int>(idx);
      if (on_selection_) {
        on_selection_(static_cast<int>(idx), entry);
      }
      if (card_res.double_clicked && entry.exists && load_enabled_ &&
          on_double_click_) {
        on_double_click_(static_cast<int>(idx), entry);
      }
    }

    if (ImGui::BeginPopupContextItem("##RecentItemCtx")) {
      if (!is_selected) {
        selected_index_ = static_cast<int>(idx);
        if (on_selection_) {
          on_selection_(static_cast<int>(idx), entry);
        }
      }
      const bool can_load_entry = entry.exists && load_enabled_;
      if (ImGui::MenuItem("Load Map", nullptr, false, can_load_entry)) {
        if (on_double_click_) {
          on_double_click_(static_cast<int>(idx), entry);
        }
      }
      Utils::SetActionTooltip(
          can_load_entry, "Open this map in the editor",
          !entry.exists ? "Map file was not found on disk"
                        : "Select or configure a ready client profile first");
      if (ImGui::MenuItem("Open Containing Folder")) {
        if (on_open_folder_) {
          on_open_folder_(entry.path);
        }
      }
      if (ImGui::MenuItem("Remove from Recent Maps")) {
        if (on_remove_) {
          on_remove_(entry.path);
        }
      }
      if (has_missing) {
        ImGui::Separator();
        if (ImGui::MenuItem("Clear Missing Maps")) {
          if (on_clear_missing_) {
            on_clear_missing_();
          }
        }
      }
      ImGui::EndPopup();
    }

    ImGui::PopID();
  }
  ImGui::PopStyleVar();

  if (has_missing &&
      ImGui::BeginPopupContextWindow("##RecentWindowCtx",
                                     ImGuiPopupFlags_NoOpenOverItems |
                                         ImGuiPopupFlags_MouseButtonRight)) {
    if (ImGui::MenuItem("Clear Missing Maps") && on_clear_missing_) {
      on_clear_missing_();
    }
    ImGui::EndPopup();
  }

  if (entries.empty()) {
    ImGui::Spacing();
    ImGui::TextColored(SC::MutedText(), "No recent maps");
  } else if (filtered.empty()) {
    ImGui::Spacing();
    ImGui::TextColored(SC::MutedText(), "No matching recent maps");
  }

  if (list_focused && selected_index_ >= 0 &&
      selected_index_ < static_cast<int>(entries.size()) &&
      (ImGui::IsKeyPressed(ImGuiKey_Delete) ||
       ImGui::IsKeyPressed(ImGuiKey_Backspace))) {
    if (on_remove_) {
      on_remove_(entries[static_cast<size_t>(selected_index_)].path);
    }
  }

  ImGui::EndChild();

  ImGui::Spacing();
  const float clear_btn_size = ImGui::GetFrameHeight();
  const float input_w =
      has_filter
          ? std::max(40.0f, ImGui::GetContentRegionAvail().x - clear_btn_size -
                                style.ItemInnerSpacing.x)
          : -1.0f;
  ImGui::SetNextItemWidth(input_w);
  ImGui::InputTextWithHint("##RecentFilter",
                           ICON_FA_MAGNIFYING_GLASS " Filter recent maps...",
                           filter_buf_.data(), filter_buf_.size());
  if (ImGui::IsItemFocused() && ImGui::IsKeyPressed(ImGuiKey_Escape) &&
      filter_buf_[0] != '\0') {
    filter_buf_[0] = '\0';
  }
  if (has_filter) {
    ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
    if (ImGui::Button(ICON_FA_XMARK "##ClearRecentFilter",
                      ImVec2(clear_btn_size, clear_btn_size))) {
      filter_buf_[0] = '\0';
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("Clear filter (Esc)");
    }
  }
}

} // namespace UI
} // namespace MapEditor
