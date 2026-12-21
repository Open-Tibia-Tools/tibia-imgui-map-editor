#include "UI/Widgets/EntityListToolbar.h"

#include "UI/Core/Theme.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <imgui.h>

namespace MapEditor::UI {
namespace {

bool renderSquareToggleIconButton(const char *id, const char *icon,
                                  const ImVec2 &size, bool active,
                                  const char *tooltip) {
  int pushed = 0;
  if (active) {
    const ImVec4 accent = ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive);
    ImGui::PushStyleColor(ImGuiCol_Button, accent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SemanticColors::Lighten(accent, 0.08f));
    ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::AccentButtonText(accent));
    pushed = 3;
  }
  ImGui::PushID(id);
  const bool clicked = ImGui::Button(icon, size);
  ImGui::PopID();
  if (pushed > 0) {
    ImGui::PopStyleColor(pushed);
  }
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && tooltip) {
    ImGui::SetTooltip("%s", tooltip);
  }
  return clicked;
}

} // namespace

EntityListToolbarResult renderEntityListToolbar(
    const char *id, EntitySortMode &sortMode, char *searchBuf,
    size_t searchBufSize, const EntityListToolbarConfig &cfg) {
  EntityListToolbarResult result;
  if (!id || !searchBuf || searchBufSize == 0) {
    return result;
  }

  const float h = ImGui::GetFrameHeight();
  const ImVec2 sq(h, h);
  const float gap = 2.0f;

  ImGui::PushID(id);
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, ImGui::GetStyle().ItemSpacing.y));

  if (renderSquareToggleIconButton("sort_az", ICON_FA_ARROW_DOWN_A_Z, sq,
                                   sortMode == EntitySortMode::AlphaAsc,
                                   "Sort A-Z (click again for default order)")) {
    sortMode = (sortMode == EntitySortMode::AlphaAsc)
                   ? EntitySortMode::DefaultAsc
                   : EntitySortMode::AlphaAsc;
    result.sortChanged = true;
  }
  ImGui::SameLine();

  if (renderSquareToggleIconButton("sort_za", ICON_FA_ARROW_UP_Z_A, sq,
                                   sortMode == EntitySortMode::AlphaDesc,
                                   "Sort Z-A (click again for default order)")) {
    sortMode = (sortMode == EntitySortMode::AlphaDesc)
                   ? EntitySortMode::DefaultAsc
                   : EntitySortMode::AlphaDesc;
    result.sortChanged = true;
  }
  ImGui::SameLine();

  if (cfg.showExpandCollapse) {
    if (renderSquareToggleIconButton("expand_all", ICON_FA_ANGLES_DOWN, sq,
                                     false, "Expand all groups")) {
      result.expandAllClicked = true;
    }
    ImGui::SameLine();

    if (renderSquareToggleIconButton("collapse_all", ICON_FA_ANGLES_RIGHT, sq,
                                     false, "Collapse all groups")) {
      result.collapseAllClicked = true;
    }
    ImGui::SameLine();
  }

  const bool hasText = searchBuf[0] != '\0';
  const float clearReserve = hasText ? (h + gap) : 0.0f;
  const float inputW = std::max(40.0f, ImGui::GetContentRegionAvail().x - clearReserve);
  ImGui::SetNextItemWidth(inputW);
  if (ImGui::InputTextWithHint("##search", cfg.searchHint ? cfg.searchHint : "Search...",
                               searchBuf, searchBufSize)) {
    result.searchChanged = true;
  }

  if (hasText) {
    ImGui::SameLine();
    if (renderSquareToggleIconButton("clear_search", ICON_FA_XMARK, sq, false,
                                     "Clear search")) {
      searchBuf[0] = '\0';
      result.searchChanged = true;
    }
  }

  ImGui::PopStyleVar();
  ImGui::PopID();
  return result;
}

} // namespace MapEditor::UI
