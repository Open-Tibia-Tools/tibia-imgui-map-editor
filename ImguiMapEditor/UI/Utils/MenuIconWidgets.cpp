#include "UI/Utils/MenuIconWidgets.h"

#include "UI/Utils/ImGuiTexture.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Widgets/TileIndicatorPainter.h"
#include <algorithm>
#include <cmath>
#include <imgui_internal.h>

namespace MapEditor::UI::Utils {

namespace {

[[nodiscard]] float computeMenuIconSize() noexcept {
  const float textH = ImGui::GetTextLineHeight();
  const float spacingHalf =
      std::max(2.0f, ImGui::GetStyle().ItemSpacing.y * 0.5f);
  const float maxFit = std::max(12.0f, std::floor(textH + spacingHalf));
  return std::min(std::max(16.0f, std::floor(textH)), maxFit);
}

void reserveIconColumn(ImGuiWindow *window, float iconSize) noexcept {
  if (!window) {
    return;
  }
  const auto minColW = static_cast<ImU16>(std::ceil(iconSize));
  if (window->DC.MenuColumns.Widths[0] < minColW) {
    window->DC.MenuColumns.Widths[0] = minColW;
    window->DC.MenuColumns.CalcNextTotalWidth(false);
  }
}

void drawCustomMenuIcon(ImGuiWindow *window, ImDrawList *dl,
                        const MenuVisualIcon &icon, ImVec2 itemMin,
                        ImVec2 itemMax, float iconSize, bool enabled) {
  if (!window || !dl || !icon.hasCustomVisual()) {
    return;
  }
  const ImGuiContext &g = *GImGui;
  if ((g.LastItemData.StatusFlags & ImGuiItemStatusFlags_Visible) == 0) {
    return;
  }

  const ImGuiMenuColumns &cols = window->DC.MenuColumns;
  const float colW =
      (cols.OffsetLabel > cols.Spacing)
          ? static_cast<float>(cols.OffsetLabel - cols.Spacing)
          : iconSize;
  const float iconX = std::floor(itemMin.x + static_cast<float>(cols.OffsetIcon) +
                                 (colW - iconSize) * 0.5f);
  const float iconY = std::floor((itemMin.y + itemMax.y - iconSize) * 0.5f);
  const ImVec2 iconMin(iconX, iconY);
  const ImVec2 iconMax(iconX + iconSize, iconY + iconSize);
  const float alpha = enabled ? 1.0f : ImGui::GetStyle().DisabledAlpha;

  if (icon.indicator != Core::TileIndicatorType::None) {
    drawTileIndicator(dl, icon.indicator, iconMin, iconMax, alpha);
    return;
  }

  if (icon.texture.isValid()) {
    const FittedRect fit =
        FitSpriteInSlot(iconMin, iconMax, std::max(1.0f, icon.texWidth),
                        std::max(1.0f, icon.texHeight));
    const ImU32 tint =
        IM_COL32(255, 255, 255, static_cast<int>(std::lround(255.0f * alpha)));
    UI::addImageNearest(dl, icon.texture, ImVec2(fit.min_x, fit.min_y),
                        ImVec2(fit.max_x, fit.max_y), ImVec2(icon.u0, icon.v0),
                        ImVec2(icon.u1, icon.v1), tint);
  }
}

} // namespace

bool menuItemWithIcon(const char *label, const MenuVisualIcon &icon,
                      const char *shortcut, bool selected, bool enabled) {
  ImGuiWindow *window = ImGui::GetCurrentWindow();
  if (!window || window->SkipItems) {
    return false;
  }

  const float iconSize = computeMenuIconSize();
  reserveIconColumn(window, iconSize);

  const bool useCustom = icon.hasCustomVisual();
  const bool pressed = ImGui::MenuItemEx(
      label, useCustom ? nullptr : icon.faGlyph, shortcut, selected, enabled);
  if (useCustom) {
    drawCustomMenuIcon(window, window->DrawList, icon, ImGui::GetItemRectMin(),
                       ImGui::GetItemRectMax(), iconSize, enabled);
  }
  return pressed;
}

ClickableSubmenuResult beginClickableMenuWithIcon(const char *label,
                                                  const MenuVisualIcon &icon,
                                                  ImGuiID &pressedHeaderId,
                                                  bool enabled) {
  ImGuiWindow *parentWindow = ImGui::GetCurrentWindow();
  if (!parentWindow || parentWindow->SkipItems) {
    return {};
  }

  const float iconSize = computeMenuIconSize();
  reserveIconColumn(parentWindow, iconSize);
  ImDrawList *parentDl = parentWindow->DrawList;

  const bool useCustom = icon.hasCustomVisual();
  const bool menuOpen = ImGui::BeginMenuEx(
      label, useCustom ? nullptr : icon.faGlyph, enabled);
  if (useCustom) {
    drawCustomMenuIcon(parentWindow, parentDl, icon, ImGui::GetItemRectMin(),
                       ImGui::GetItemRectMax(), iconSize, enabled);
  }

  const ImGuiID headerId = ImGui::GetItemID();
  const bool headerHovered =
      enabled &&
      ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup);
  if (headerHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    pressedHeaderId = headerId;
  }

  bool headerClicked = false;
  if (pressedHeaderId == headerId &&
      ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
    pressedHeaderId = 0;
    headerClicked = enabled && headerHovered;
  }

  return {.menuOpen = menuOpen, .headerClicked = headerClicked};
}

} // namespace MapEditor::UI::Utils
