#pragma once

#include "Core/TileIndicatorTypes.h"
#include "UI/Helpers/BrushTooltipModel.h"

#include <cstdint>
#include <imgui.h>
#include <string_view>

namespace MapEditor::UI {

// Maps a TooltipHeaderBadge to its unified Core::TileIndicatorType.
[[nodiscard]] Core::TileIndicatorType
tooltipBadgeToIndicator(TooltipHeaderBadge badge) noexcept;

// Maps a Core::TileIndicatorType to its TooltipHeaderBadge equivalent.
[[nodiscard]] TooltipHeaderBadge
indicatorToTooltipBadge(Core::TileIndicatorType type) noexcept;

// Draws a crisp RME Redux "kitchen tile" bevel indicator badge inside
// [minPos, maxPos]. Uses full label when wide enough, else shortLabel,
// with 8-way dark outline for legibility across all 16 themes.
void drawTileIndicator(ImDrawList *dl, Core::TileIndicatorType type,
                       ImVec2 minPos, ImVec2 maxPos, float alpha = 1.0f,
                       float fontSize = 0.0f);

// Draws a custom RGB "kitchen tile" bevel indicator badge (e.g. dynamic zone
// colors) with 8-way dark outline matching Redux DrawNanoVGCustomIndicatorBadge.
void drawCustomTileIndicator(ImDrawList *dl, ImVec2 minPos, ImVec2 maxPos,
                             uint8_t r, uint8_t g, uint8_t b,
                             std::string_view fullLabel,
                             std::string_view shortLabel = "",
                             float alpha = 1.0f, float fontSize = 0.0f);

// Draws a 1:1 map-preview replica of evaluateTileIndicator() from
// shaders/tile_batch.frag & sprite_batch.frag: non-overlapping outer dark
// border, 1-cell bevel, 50% translucent wash (never fills an opaque dark box
// behind the wash), and zoom-scaled 32x32 bitmap typography with 8-way outline.
void drawMapTileIndicator(ImDrawList *dl, Core::TileIndicatorType type,
                          ImVec2 minPos, ImVec2 maxPos, float alpha = 1.0f);

} // namespace MapEditor::UI
