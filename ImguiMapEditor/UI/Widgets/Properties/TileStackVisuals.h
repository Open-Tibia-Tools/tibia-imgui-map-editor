#pragma once

#include "UI/Core/SlotChrome.h"
#include "UI/Widgets/Properties/TileStackTypes.h"
#include <imgui.h>
#include <span>
#include <string_view>

namespace MapEditor::Domain {
class Item;
class ItemDefinition;
using ItemType = ItemDefinition;
} // namespace MapEditor::Domain

namespace MapEditor::UI::Properties::TileStackVisuals {

inline constexpr float kRowHeight = 38.0f;
inline constexpr float kIconBoxSize = 32.0f;
inline constexpr float kGripColWidth = 18.0f;

[[nodiscard]] const Domain::ItemType *
resolveItemType(const Domain::Item &item,
                const TileStackRenderContext &ctx) noexcept;

[[nodiscard]] std::string_view
formatItemName(const Domain::Item &item, const Domain::ItemType *type,
               std::span<char> fallback_buf);

[[nodiscard]] std::string_view
formatItemBadges(const Domain::Item &item, const Domain::ItemType *type,
                 bool is_ground, std::span<char> out_buf);

[[nodiscard]] ImU32 scaleAlphaU32(ImVec4 color, float alpha_scale) noexcept;

struct RowChromeParams {
  bool is_selected = false;
  bool is_hovered = false;
  bool is_border = false;
  bool is_dragging = false;
};

void drawRowChrome(ImDrawList *dl, ImVec2 row_min, ImVec2 row_max,
                   const RowChromeParams &params,
                   const SlotChromeColors *pre_resolved = nullptr);

void drawRowWellChrome(ImDrawList *dl, ImVec2 icon_min, ImVec2 icon_max,
                       float alpha_scale = 1.0f,
                       const SlotChromeColors *pre_resolved = nullptr);

void drawItemRowIcon(ImDrawList *dl, const Domain::Item &item,
                     const Domain::ItemType *type, ImVec2 icon_min,
                     const TileStackRenderContext &ctx,
                     float alpha_scale = 1.0f, float box_size = kIconBoxSize,
                     bool draw_frame = true);

void drawPressHoldLiftChrome(ImDrawList *dl, ImVec2 row_min, ImVec2 row_max,
                             float hold_t, float pulse);

void drawDragGhostChrome(ImDrawList *dl, ImVec2 row_min, ImVec2 row_max);

struct RowVisualParams {
  bool is_ground = false;
  bool is_border = false;
  bool is_hovered = false;
  bool is_selected = false;
  float lift_y = 0.0f;
  float content_alpha = 1.0f;
};

void drawItemRowContent(ImDrawList *dl, ImVec2 row_min, ImVec2 row_max,
                        const Domain::Item &item, const Domain::ItemType *type,
                        const RowVisualParams &params,
                        const TileStackRenderContext &ctx);

void drawDropInsertionBar(ImDrawList *dl, float bar_y, float min_x, float max_x,
                          float clip_min_y, float clip_max_y);

void drawDragBubbleCard(const Domain::Item &item,
                        const TileStackRenderContext &ctx);

} // namespace MapEditor::UI::Properties::TileStackVisuals
