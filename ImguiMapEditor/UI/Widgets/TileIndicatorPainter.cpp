#include "UI/Widgets/TileIndicatorPainter.h"

#include "UI/Core/Typography.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>

namespace MapEditor::UI {
namespace {

[[nodiscard]] ImU32 scaleChannelColor(uint8_t r, uint8_t g, uint8_t b,
                                      float mul, float add, uint8_t a) noexcept {
  auto ch = [mul, add](uint8_t c) noexcept -> int {
    return std::clamp(static_cast<int>(std::lround(static_cast<float>(c) * mul + add)),
                      0, 255);
  };
  return IM_COL32(ch(r), ch(g), ch(b), a);
}

void drawIndicatorBevel1px(ImDrawList *dl, float x0, float y0, float x1, float y1,
                  ImU32 topLeftCol, ImU32 bottomRightCol) {
  if (x1 <= x0 + 1.0f || y1 <= y0 + 1.0f) {
    return;
  }
  dl->AddRectFilled({x0, y0}, {x1, y0 + 1.0f}, topLeftCol, 0.0f);
  dl->AddRectFilled({x0, y0 + 1.0f}, {x0 + 1.0f, y1}, topLeftCol, 0.0f);
  dl->AddRectFilled({x0 + 1.0f, y1 - 1.0f}, {x1, y1}, bottomRightCol, 0.0f);
  dl->AddRectFilled({x1 - 1.0f, y0 + 1.0f}, {x1, y1 - 1.0f}, bottomRightCol, 0.0f);
}

void drawIndicatorBadgeImpl(ImDrawList *dl, uint8_t r, uint8_t g, uint8_t b,
                            std::string_view fullSv, std::string_view shortSv,
                            ImVec2 minPos, ImVec2 maxPos, float alpha) {
  if (!dl) {
    return;
  }
  const float x0 = std::floor(minPos.x);
  const float y0 = std::floor(minPos.y);
  const float x1 = std::floor(maxPos.x);
  const float y1 = std::floor(maxPos.y);
  const float w = x1 - x0;
  const float h = y1 - y0;
  if (w <= 4.0f || h <= 4.0f) {
    return;
  }

  const float clampedAlpha = std::clamp(alpha, 0.0f, 1.0f);
  const uint8_t outerA =
      static_cast<uint8_t>(std::lround(255.0f * clampedAlpha));
  const uint8_t fillA =
      static_cast<uint8_t>(std::lround(128.0f * clampedAlpha));
  const uint8_t hiA = static_cast<uint8_t>(std::lround(220.0f * clampedAlpha));
  const uint8_t shA = static_cast<uint8_t>(std::lround(180.0f * clampedAlpha));

  const ImU32 outerCol = IM_COL32(13, 13, 18, outerA);
  const ImU32 fillCol = IM_COL32(r, g, b, fillA);
  const ImU32 hiCol = scaleChannelColor(r, g, b, 0.35f, 255.0f * 0.65f, hiA);
  const ImU32 shCol = scaleChannelColor(r, g, b, 0.30f, 0.0f, shA);

  // Dark neutral slot base (matches Redux DrawNanoVGIndicatorBadge) so UI
  // indicator badges remain vivid and uniform across light and dark themes.
  dl->AddRectFilled({x0, y0}, {x1, y1}, outerCol, 0.0f);
  dl->AddRectFilled({x0 + 1.0f, y0 + 1.0f}, {x1 - 1.0f, y1 - 1.0f}, fillCol,
                    0.0f);
  drawIndicatorBevel1px(dl, x0 + 1.0f, y0 + 1.0f, x1 - 1.0f, y1 - 1.0f, hiCol, shCol);

  if (ImGui::GetCurrentContext() == nullptr) {
    return;
  }

  const Typography::Role badgeRole =
      (w >= 80.0f) ? Typography::Role::Title
                   : ((w >= 44.0f) ? Typography::Role::Body
                                   : Typography::Role::Small);
  Typography::ScopedFont badgeFont(badgeRole);
  const ImVec2 fullSz =
      ImGui::CalcTextSize(fullSv.data(), fullSv.data() + fullSv.size());
  const bool useShort =
      !shortSv.empty() && (w < 26.0f || fullSz.x > w - 3.0f);
  const std::string_view text = useShort ? shortSv : fullSv;
  if (text.empty()) {
    return;
  }

  const ImVec2 textSz =
      useShort ? ImGui::CalcTextSize(text.data(), text.data() + text.size())
               : fullSz;
  const float tx = std::floor(x0 + (w - textSz.x) * 0.5f);
  const float ty = std::floor(y0 + (h - textSz.y) * 0.5f);

  dl->PushClipRect({x0 + 1.0f, y0 + 1.0f}, {x1 - 1.0f, y1 - 1.0f}, true);
  const ImU32 shadowCol = IM_COL32(10, 10, 15, outerA);
  const ImU32 textCol = IM_COL32(255, 255, 255, outerA);
  struct ShadowOffset {
    float dx;
    float dy;
  };
  static constexpr std::array<ShadowOffset, 8> kOffsets = {{
      {-1.0f, -1.0f}, {0.0f, -1.0f}, {1.0f, -1.0f}, {-1.0f, 0.0f},
      {1.0f, 0.0f},   {-1.0f, 1.0f}, {0.0f, 1.0f},  {1.0f, 1.0f},
  }};
  for (const auto &off : kOffsets) {
    dl->AddText({tx + off.dx, ty + off.dy}, shadowCol, text.data(),
                text.data() + text.size());
  }
  dl->AddText({tx, ty}, textCol, text.data(), text.data() + text.size());
  dl->PopClipRect();
}

struct MapTileChromeGeometry {
  float x0 = 0.0f;
  float y0 = 0.0f;
  float x1 = 0.0f;
  float y1 = 0.0f;
  float w = 0.0f;
  float h = 0.0f;
  float inner_x0 = 0.0f;
  float inner_y0 = 0.0f;
  float inner_x1 = 0.0f;
  float inner_y1 = 0.0f;
  ImU32 zBlack = 0;
  ImU32 zWhite = 0;
  ImU32 zWash = 0;
};

[[nodiscard]] MapTileChromeGeometry
computeMapTileChromeGeometry(uint8_t r, uint8_t g, uint8_t b, ImVec2 minPos,
                             ImVec2 maxPos, float alpha) noexcept {
  MapTileChromeGeometry geom{};
  geom.x0 = std::round(minPos.x);
  geom.y0 = std::round(minPos.y);
  geom.x1 = std::round(maxPos.x);
  geom.y1 = std::round(maxPos.y);
  geom.w = geom.x1 - geom.x0;
  geom.h = geom.y1 - geom.y0;

  const float clampedAlpha = std::clamp(alpha, 0.0f, 1.0f);
  const uint8_t blackA =
      static_cast<uint8_t>(std::lround(250.0f * clampedAlpha));
  const uint8_t washA =
      static_cast<uint8_t>(std::lround(128.0f * clampedAlpha));
  const uint8_t textA =
      static_cast<uint8_t>(std::lround(255.0f * clampedAlpha));

  geom.zBlack = IM_COL32(13, 13, 18, blackA);
  geom.zWash = IM_COL32(r, g, b, washA);
  geom.zWhite = IM_COL32(255, 255, 255, textA);

  const float border_x = std::max(1.0f, std::round(geom.w / 32.0f));
  const float border_y = std::max(1.0f, std::round(geom.h / 32.0f));
  geom.inner_x0 = geom.x0 + border_x * 2.0f;
  geom.inner_y0 = geom.y0 + border_y * 2.0f;
  geom.inner_x1 = geom.x1 - border_x * 2.0f;
  geom.inner_y1 = geom.y1 - border_y * 2.0f;
  return geom;
}

void drawMapTileBevelAndWash(ImDrawList *dl, const MapTileChromeGeometry &geom,
                             uint8_t r, uint8_t g, uint8_t b, float alpha) {
  const float clampedAlpha = std::clamp(alpha, 0.0f, 1.0f);
  const uint8_t hiA = static_cast<uint8_t>(std::lround(217.0f * clampedAlpha));
  const uint8_t shA = static_cast<uint8_t>(std::lround(191.0f * clampedAlpha));

  const ImU32 bevelTopLeft =
      scaleChannelColor(r, g, b, 0.35f, 255.0f * 0.65f, hiA);
  const ImU32 bevelBotRight =
      scaleChannelColor(r, g, b, 0.70f, 255.0f * 0.30f, shA);

  const float bx = std::max(1.0f, std::round(geom.w / 32.0f));
  const float by = std::max(1.0f, std::round(geom.h / 32.0f));

  // Layer 1: Outer 1-cell border (4 non-overlapping strips; NEVER fills interior).
  dl->AddRectFilled({geom.x0, geom.y0}, {geom.x1, geom.y0 + by}, geom.zBlack,
                    0.0f);
  dl->AddRectFilled({geom.x0, geom.y1 - by}, {geom.x1, geom.y1}, geom.zBlack,
                    0.0f);
  dl->AddRectFilled({geom.x0, geom.y0 + by}, {geom.x0 + bx, geom.y1 - by},
                    geom.zBlack, 0.0f);
  dl->AddRectFilled({geom.x1 - bx, geom.y0 + by}, {geom.x1, geom.y1 - by},
                    geom.zBlack, 0.0f);

  // Layer 2: Inner 1-cell bevel (top/left highlight + bottom/right softer bevel).
  const float bx2 = bx * 2.0f;
  const float by2 = by * 2.0f;
  if (geom.w > bx2 * 2.0f && geom.h > by2 * 2.0f) {
    dl->AddRectFilled({geom.x0 + bx, geom.y0 + by},
                      {geom.x1 - bx, geom.y0 + by2}, bevelTopLeft, 0.0f);
    dl->AddRectFilled({geom.x0 + bx, geom.y0 + by2},
                      {geom.x0 + bx2, geom.y1 - by}, bevelTopLeft, 0.0f);
    dl->AddRectFilled({geom.x0 + bx2, geom.y1 - by2},
                      {geom.x1 - bx, geom.y1 - by}, bevelBotRight, 0.0f);
    dl->AddRectFilled({geom.x1 - bx2, geom.y0 + by2},
                      {geom.x1 - bx, geom.y1 - by2}, bevelBotRight, 0.0f);

    // Layer 3: Interior 50% translucent wash so underlying map tiles stay visible.
    dl->AddRectFilled({geom.inner_x0, geom.inner_y0},
                      {geom.inner_x1, geom.inner_y1}, geom.zWash, 0.0f);
  } else {
    dl->AddRectFilled({geom.x0 + bx, geom.y0 + by},
                      {geom.x1 - bx, geom.y1 - by}, geom.zWash, 0.0f);
  }
}

void emitIndicatorBitRuns(ImDrawList *dl, const MapTileChromeGeometry &geom,
                          int ly, uint32_t bits, ImU32 color) {
  auto px = [&geom](int cell) noexcept -> float {
    return std::round(geom.x0 + (geom.w * static_cast<float>(cell)) / 32.0f);
  };
  auto py = [&geom](int cell) noexcept -> float {
    return std::round(geom.y0 + (geom.h * static_cast<float>(cell)) / 32.0f);
  };

  const float ry0 = std::clamp(py(ly), geom.inner_y0, geom.inner_y1);
  const float ry1 =
      std::clamp(std::max(ry0 + 1.0f, py(ly + 1)), geom.inner_y0, geom.inner_y1);
  if (ry1 <= ry0) {
    return;
  }

  int lx = 2;
  while (lx <= 29) {
    if (((bits >> lx) & 1u) == 0u) {
      ++lx;
      continue;
    }
    const int runStart = lx;
    while (lx <= 29 && ((bits >> lx) & 1u) != 0u) {
      ++lx;
    }
    const float rx0 = std::clamp(px(runStart), geom.inner_x0, geom.inner_x1);
    const float rx1 =
        std::clamp(std::max(rx0 + 1.0f, px(lx)), geom.inner_x0, geom.inner_x1);
    if (rx1 > rx0) {
      dl->AddRectFilled({rx0, ry0}, {rx1, ry1}, color, 0.0f);
    }
  }
}

void accumulateBandBits(const std::array<uint32_t, 7> &mask, int rowBase,
                        int ly, uint32_t &textBits,
                        uint32_t &dilatedBits) noexcept {
  const int row = ly - rowBase;
  if (row >= 0 && row < 7) {
    textBits |= mask[static_cast<size_t>(row)];
  }
  for (int dy = -1; dy <= 1; ++dy) {
    const int r = row + dy;
    if (r >= 0 && r < 7) {
      const uint32_t m = mask[static_cast<size_t>(r)];
      dilatedBits |= m | (m << 1) | (m >> 1);
    }
  }
}

} // namespace

Core::TileIndicatorType
tooltipBadgeToIndicator(TooltipHeaderBadge badge) noexcept {
  using T = Core::TileIndicatorType;
  switch (badge) {
  case TooltipHeaderBadge::Spawn:
    return T::Spawn;
  case TooltipHeaderBadge::NpcSpawn:
    return T::NpcSpawn;
  case TooltipHeaderBadge::House:
    return T::House;
  case TooltipHeaderBadge::GuildHall:
    return T::GuildHall;
  case TooltipHeaderBadge::HouseExit:
    return T::HouseEntry;
  case TooltipHeaderBadge::TownTemple:
    return T::TownTemple;
  case TooltipHeaderBadge::Waypoint:
    return T::Waypoint;
  case TooltipHeaderBadge::TechInvisibleStair:
    return T::TechInvisibleStair;
  case TooltipHeaderBadge::TechInvisibleWalkable:
    return T::TechInvisibleWalkable;
  case TooltipHeaderBadge::TechInvisibleWall:
    return T::TechInvisibleWall;
  case TooltipHeaderBadge::TechPrimalLight:
    return T::TechPrimalLight;
  case TooltipHeaderBadge::ZonePZ:
    return T::ZonePZ;
  case TooltipHeaderBadge::ZoneNoPvP:
    return T::ZoneNoPvP;
  case TooltipHeaderBadge::ZoneNoLogout:
    return T::ZoneNoLogout;
  case TooltipHeaderBadge::ZonePvP:
    return T::ZonePvP;
  case TooltipHeaderBadge::OptionalBorder:
    return T::OptionalBorder;
  case TooltipHeaderBadge::Eraser:
    return T::Eraser;
  case TooltipHeaderBadge::DoorNormal:
    return T::DoorNormal;
  case TooltipHeaderBadge::DoorNormalAlt:
    return T::DoorNormalAlt;
  case TooltipHeaderBadge::DoorLocked:
    return T::DoorLocked;
  case TooltipHeaderBadge::DoorQuest:
    return T::DoorQuest;
  case TooltipHeaderBadge::DoorMagic:
    return T::DoorMagic;
  case TooltipHeaderBadge::DoorArchway:
    return T::DoorArchway;
  case TooltipHeaderBadge::DoorWindow:
    return T::DoorWindow;
  case TooltipHeaderBadge::DoorHatchWindow:
    return T::DoorHatchWindow;
  case TooltipHeaderBadge::None:
  default:
    return T::None;
  }
}

TooltipHeaderBadge
indicatorToTooltipBadge(Core::TileIndicatorType type) noexcept {
  using T = Core::TileIndicatorType;
  using B = TooltipHeaderBadge;
  switch (type) {
  case T::Spawn:
    return B::Spawn;
  case T::NpcSpawn:
    return B::NpcSpawn;
  case T::House:
    return B::House;
  case T::GuildHall:
    return B::GuildHall;
  case T::HouseEntry:
    return B::HouseExit;
  case T::TownTemple:
    return B::TownTemple;
  case T::Waypoint:
    return B::Waypoint;
  case T::TechInvisibleStair:
    return B::TechInvisibleStair;
  case T::TechInvisibleWalkable:
    return B::TechInvisibleWalkable;
  case T::TechInvisibleWall:
    return B::TechInvisibleWall;
  case T::TechPrimalLight:
    return B::TechPrimalLight;
  case T::ZonePZ:
    return B::ZonePZ;
  case T::ZoneNoPvP:
    return B::ZoneNoPvP;
  case T::ZoneNoLogout:
    return B::ZoneNoLogout;
  case T::ZonePvP:
    return B::ZonePvP;
  case T::OptionalBorder:
    return B::OptionalBorder;
  case T::Eraser:
    return B::Eraser;
  case T::DoorNormal:
    return B::DoorNormal;
  case T::DoorNormalAlt:
    return B::DoorNormalAlt;
  case T::DoorLocked:
    return B::DoorLocked;
  case T::DoorQuest:
    return B::DoorQuest;
  case T::DoorMagic:
    return B::DoorMagic;
  case T::DoorArchway:
    return B::DoorArchway;
  case T::DoorWindow:
    return B::DoorWindow;
  case T::DoorHatchWindow:
    return B::DoorHatchWindow;
  default:
    return B::None;
  }
}

void drawTileIndicator(ImDrawList *dl, Core::TileIndicatorType type,
                       ImVec2 minPos, ImVec2 maxPos, float alpha) {
  if (!dl || type == Core::TileIndicatorType::None) {
    return;
  }
  const auto visual = Core::getTileIndicatorVisual(type);
  drawIndicatorBadgeImpl(dl, visual.r, visual.g, visual.b, visual.fullLabel,
                         visual.shortLabel, minPos, maxPos, alpha);
}

void drawCustomTileIndicator(ImDrawList *dl, ImVec2 minPos, ImVec2 maxPos,
                             uint8_t r, uint8_t g, uint8_t b,
                             std::string_view fullLabel,
                             std::string_view shortLabel, float alpha) {
  drawIndicatorBadgeImpl(dl, r, g, b, fullLabel, shortLabel, minPos, maxPos,
                         alpha);
}

void drawMapTileIndicator(ImDrawList *dl, Core::TileIndicatorType type,
                          ImVec2 minPos, ImVec2 maxPos, float alpha) {
  if (!dl || !Core::isGpuTileIndicator(type)) {
    return;
  }
  const auto visual = Core::getTileIndicatorVisual(type);
  const MapTileChromeGeometry geom = computeMapTileChromeGeometry(
      visual.r, visual.g, visual.b, minPos, maxPos, alpha);
  if (geom.w < 4.0f || geom.h < 4.0f) {
    return;
  }

  drawMapTileBevelAndWash(dl, geom, visual.r, visual.g, visual.b, alpha);

  // Layer 4: Zoom-scaled 32x32 bitmap text + 8-way black outline (ly = 11..19).
  const auto mask = Core::getTileIndicatorBitmapMask(type);
  constexpr uint32_t kInnerMask = 0x3FFFFFFCu; // bits 2..29
  for (int ly = 11; ly <= 19; ++ly) {
    uint32_t textBits = 0u;
    uint32_t dilated = 0u;
    accumulateBandBits(mask, 12, ly, textBits, dilated);
    textBits &= kInnerMask;
    const uint32_t outlineBits = (dilated & ~textBits) & kInnerMask;
    if (outlineBits != 0u) {
      emitIndicatorBitRuns(dl, geom, ly, outlineBits, geom.zBlack);
    }
    if (textBits != 0u) {
      emitIndicatorBitRuns(dl, geom, ly, textBits, geom.zWhite);
    }
  }
}

void drawTwoLineMapTileIndicator(ImDrawList *dl,
                                 const TwoLineTileIndicatorSpec &spec,
                                 ImVec2 minPos, ImVec2 maxPos, float alpha) {
  if (!dl) {
    return;
  }
  const MapTileChromeGeometry geom = computeMapTileChromeGeometry(
      spec.r, spec.g, spec.b, minPos, maxPos, alpha);
  const float tile_px = std::min(geom.w, geom.h);
  if (tile_px < 2.0f) {
    return;
  }

  // Zoom LOD Tier 1 (< 8px): translucent wash square + thin 1px dark outline.
  if (tile_px < 8.0f) {
    dl->AddRectFilled({geom.x0, geom.y0}, {geom.x1, geom.y1}, geom.zWash, 0.0f);
    dl->AddRect({geom.x0, geom.y0}, {geom.x1, geom.y1}, geom.zBlack, 0.0f, 0,
                1.0f);
    return;
  }

  // Zoom LOD Tier 2 (8..16px): bordered + beveled wash without sub-pixel text.
  drawMapTileBevelAndWash(dl, geom, spec.r, spec.g, spec.b, alpha);
  if (tile_px < 16.0f) {
    return;
  }

  // Zoom LOD Tier 3 (>= 16px): full 2-line pixel bitmap text + 8-way outline.
  constexpr uint32_t kInnerMask = 0x3FFFFFFCu; // bits 2..29
  const int min_ly =
      std::max(2, std::min(spec.line1RowBase, spec.line2RowBase) - 1);
  const int max_ly =
      std::min(29, std::max(spec.line1RowBase, spec.line2RowBase) + 7);
  for (int ly = min_ly; ly <= max_ly; ++ly) {
    uint32_t textBits = 0u;
    uint32_t dilated = 0u;
    accumulateBandBits(spec.line1Mask, spec.line1RowBase, ly, textBits,
                       dilated);
    accumulateBandBits(spec.line2Mask, spec.line2RowBase, ly, textBits,
                       dilated);
    textBits &= kInnerMask;
    const uint32_t outlineBits = (dilated & ~textBits) & kInnerMask;
    if (outlineBits != 0u) {
      emitIndicatorBitRuns(dl, geom, ly, outlineBits, geom.zBlack);
    }
    if (textBits != 0u) {
      emitIndicatorBitRuns(dl, geom, ly, textBits, geom.zWhite);
    }
  }
}

void drawMissingGroundTileIndicator(ImDrawList *draw_list, ImVec2 tile_min,
                                    ImVec2 tile_max, float zoom, float alpha) {
  constexpr float kMinMissingGroundZoom = 0.1f; // Redux kZoomLODCutoff = 10%
  if (!draw_list || zoom < kMinMissingGroundZoom) {
    return;
  }
  drawTwoLineMapTileIndicator(draw_list, kMissingGroundIndicatorSpec, tile_min,
                              tile_max, alpha);
}

} // namespace MapEditor::UI
