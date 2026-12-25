#pragma once

#include "Core/TileIndicatorTypes.h"
#include "UI/Helpers/BrushTooltipModel.h"

#include <array>
#include <cstdint>
#include <imgui.h>
#include <string_view>

namespace MapEditor::UI {

/**
 * Specification for a 2-line 32x32 bitmap map-tile indicator matching
 * RME Redux indicator_shader.h (border + inner bevel + 50% translucent wash +
 * two stacked 7-row pixel bitmap text bands with 8-way dark outline).
 */
struct TwoLineTileIndicatorSpec {
  uint8_t r = 255;
  uint8_t g = 204;
  uint8_t b = 0;
  std::array<uint32_t, 7> line1Mask{};
  int line1RowBase = 8;
  std::array<uint32_t, 7> line2Mask{};
  int line2RowBase = 16;
};

// Exact RME Redux TileIndicatorType::MissingGround = 18 visual spec:
// #FFCC00 wash @ 50% alpha with 2-line pixel bitmap "no" / "ground".
inline constexpr TwoLineTileIndicatorSpec kMissingGroundIndicatorSpec{
    .r = 255,
    .g = 204,
    .b = 0,
    .line1Mask = {0x00000000u, 0x00000000u, 0x00023000u, 0x00055000u,
                  0x00055000u, 0x00055000u, 0x00025000u},
    .line1RowBase = 8,
    .line2Mask = {0x04000000u, 0x04000000u, 0x06352660u, 0x05555550u,
                  0x05555150u, 0x05555160u, 0x06562130u},
    .line2RowBase = 16,
};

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

// Draws a 2-line 32x32 bitmap map-tile indicator with zoom-aware LOD tiers:
//   < 8px:   translucent wash square with thin dark outline
//   8-16px:  bordered + beveled translucent wash without text
//   >= 16px: full bordered beveled tile with 2-line white + 8-way dark outline
void drawTwoLineMapTileIndicator(ImDrawList *dl,
                                 const TwoLineTileIndicatorSpec &spec,
                                 ImVec2 minPos, ImVec2 maxPos,
                                 float alpha = 1.0f);

// Draws the RME Redux Missing Ground tile indicator ("no" / "ground" on #FFCC00
// translucent yellow wash). Skips rendering below Redux's 10% zoom cutoff.
void drawMissingGroundTileIndicator(ImDrawList *draw_list, ImVec2 tile_min,
                                    ImVec2 tile_max, float zoom,
                                    float alpha = 1.0f);

} // namespace MapEditor::UI
