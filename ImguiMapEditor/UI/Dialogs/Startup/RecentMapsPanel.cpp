#include "RecentMapsPanel.h"
#include "UI/Core/Theme.h"
#include <IconsFontAwesome6.h>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <format>
#include <imgui.h>

namespace MapEditor {
namespace UI {

namespace SC = SemanticColors;

namespace {

std::string toLowerCopy(std::string_view s) {
  std::string out(s);
  for (char &c : out) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return out;
}

} // namespace

void RecentMapsPanel::setFilterText(std::string_view text) {
  const size_t n = std::min(text.size(), sizeof(filter_buf_) - 1);
  if (n > 0) {
    std::memcpy(filter_buf_, text.data(), n);
  }
  filter_buf_[n] = '\0';
}

bool RecentMapsPanel::matchesFilter(const RecentMapEntry &entry,
                                    std::string_view query) {
  if (query.empty()) {
    return true;
  }
  const std::string q = toLowerCopy(query);
  return toLowerCopy(entry.filename).find(q) != std::string::npos ||
         toLowerCopy(entry.path.string()).find(q) != std::string::npos;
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
  std::string folder = parent.empty() ? std::string("-") : parent.string();
  if (folder.size() > 34) {
    const std::string tail = parent.filename().string();
    folder = tail.empty() ? folder.substr(folder.size() - 31) : (".../" + tail);
  }
  return std::format("{} | {}", folder,
                     entry.exists ? entry.last_modified : std::string("Missing"));
}

void RecentMapsPanel::render(const std::vector<RecentMapEntry> &entries) {
  const auto filtered = filterIndices(entries, filter_buf_);
  const bool has_filter = (filter_buf_[0] != '\0');
  const bool has_missing = (countMissing(entries) > 0);

  // Panel header with count label
  ImGui::TextColored(SC::TextPrimary(), "Recent Maps");
  std::string count_str = has_filter
      ? std::format("{} / {}", filtered.size(), entries.size())
      : std::format("{}", entries.size());
  float count_w = ImGui::CalcTextSize(count_str.c_str()).x;
  ImGui::SameLine(std::max(0.0f, ImGui::GetContentRegionAvail().x - count_w +
                                     ImGui::GetCursorPosX()));
  ImGui::TextColored(SC::TextDim(), "%s", count_str.c_str());

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();

  const float filter_h = ImGui::GetFrameHeightWithSpacing() + 4.0f;
  ImGui::BeginChild("##RecentMapsList", ImVec2(0, -filter_h), false);

  bool list_focused =
      ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) &&
      !ImGui::IsAnyItemActive();

  for (size_t fi = 0; fi < filtered.size(); ++fi) {
    const size_t idx = filtered[fi];
    const auto &entry = entries[idx];
    ImGui::PushID(static_cast<int>(idx));

    const bool is_selected = (selected_index_ == static_cast<int>(idx));
    const float item_height = 60.0f;

    if (is_selected) {
      ImGui::PushStyleColor(ImGuiCol_Header,
                            ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive));
      ImGui::PushStyleColor(ImGuiCol_HeaderHovered,
                            ImGui::GetStyleColorVec4(ImGuiCol_HeaderHovered));
    } else {
      ImGui::PushStyleColor(ImGuiCol_Header,
                            ImGui::GetStyleColorVec4(ImGuiCol_Header));
      ImGui::PushStyleColor(ImGuiCol_HeaderHovered,
                            ImGui::GetStyleColorVec4(ImGuiCol_HeaderHovered));
    }

    if (!entry.exists) {
      ImGui::PushStyleVar(ImGuiStyleVar_Alpha, SC::DISABLED_ALPHA);
    }

    const ImVec2 item_size(ImGui::GetContentRegionAvail().x, item_height);
    if (ImGui::Selectable("##MapEntry", is_selected,
                          ImGuiSelectableFlags_AllowDoubleClick, item_size)) {
      selected_index_ = static_cast<int>(idx);
      if (on_selection_) {
        on_selection_(static_cast<int>(idx), entry);
      }
      if (ImGui::IsMouseDoubleClicked(0) && entry.exists && load_enabled_ &&
          on_double_click_) {
        on_double_click_(static_cast<int>(idx), entry);
      }
    }

    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip("%s%s", entry.path.string().c_str(),
                        entry.exists ? "" : "\n(File not found on disk)");
    }

    if (!entry.exists) {
      ImGui::PopStyleVar();
    }

    if (ImGui::BeginPopupContextItem("##RecentItemCtx")) {
      if (!is_selected) {
        selected_index_ = static_cast<int>(idx);
        if (on_selection_) {
          on_selection_(static_cast<int>(idx), entry);
        }
      }
      if (ImGui::MenuItem("Load Map", nullptr, false,
                          entry.exists && load_enabled_)) {
        if (on_double_click_) {
          on_double_click_(static_cast<int>(idx), entry);
        }
      }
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

    // Draw content over the selectable
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - item_height);
    if (!entry.exists) {
      ImGui::PushStyleVar(ImGuiStyleVar_Alpha, SC::DISABLED_ALPHA);
    }
    ImGui::Indent(8.0f);

    ImGui::BeginGroup();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 12.0f);
    ImGui::PushStyleColor(ImGuiCol_Text, entry.exists ? SC::INFO : SC::WARNING);
    ImGui::Text(ICON_FA_MAP);
    ImGui::PopStyleColor();
    ImGui::EndGroup();

    ImGui::SameLine();

    ImGui::BeginGroup();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4.0f);
    ImGui::TextColored(SC::TextPrimary(), "%s", entry.filename.c_str());
    if (!entry.exists) {
      ImGui::SameLine();
      ImGui::TextColored(SC::WARNING, "[Missing]");
    }
    const std::string subtitle = formatParentSubtitle(entry);
    ImGui::TextColored(SC::TextDim(), "%s", subtitle.c_str());
    ImGui::EndGroup();

    ImGui::Unindent(8.0f);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + item_height - 44);

    if (!entry.exists) {
      ImGui::PopStyleVar();
    }
    ImGui::PopStyleColor(2);
    ImGui::PopID();
    ImGui::Spacing();
  }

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
    ImGui::TextColored(SC::TextDim(), "No recent maps");
  } else if (filtered.empty()) {
    ImGui::Spacing();
    ImGui::TextColored(SC::TextDim(), "No matching recent maps");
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

  ImGui::SetNextItemWidth(-1);
  ImGui::InputTextWithHint("##RecentFilter",
                           ICON_FA_MAGNIFYING_GLASS " Filter recent maps...",
                           filter_buf_, sizeof(filter_buf_));
  if (ImGui::IsItemFocused() && ImGui::IsKeyPressed(ImGuiKey_Escape) &&
      filter_buf_[0] != '\0') {
    filter_buf_[0] = '\0';
  }
}

} // namespace UI
} // namespace MapEditor
