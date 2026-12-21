#include "UI/Widgets/TileIndicatorPainter.h"

#include "UI/Core/Typography.h"

#include <algorithm>
#include <cmath>
#include <string_view>

namespace MapEditor::UI {
namespace {

class ScopedBadgeFont {
  bool pushed_ = false;

public:
  explicit ScopedBadgeFont(float sizePx) noexcept {
    if (ImGui::GetCurrentContext() != nullptr && ImGui::GetFont() != nullptr &&
        sizePx > 0.0f) {
      ImGui::PushFont(nullptr, sizePx);
      pushed_ = true;
    }
  }
  ~ScopedBadgeFont() noexcept {
    if (pushed_ && ImGui::GetCurrentContext() != nullptr) {
      ImGui::PopFont();
    }
  }
  ScopedBadgeFont(const ScopedBadgeFont &) = delete;
  ScopedBadgeFont &operator=(const ScopedBadgeFont &) = delete;
};

[[nodiscard]] ImU32 scaleChannelColor(uint8_t r, uint8_t g, uint8_t b,
                                      float mul, float add, uint8_t a) noexcept {
  auto ch = [mul, add](uint8_t c) noexcept -> int {
    return std::clamp(static_cast<int>(std::lround(static_cast<float>(c) * mul + add)),
                      0, 255);
  };
  return IM_COL32(ch(r), ch(g), ch(b), a);
}

void drawBevel1px(ImDrawList *dl, float x0, float y0, float x1, float y1,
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
                            ImVec2 minPos, ImVec2 maxPos, float alpha,
                            float fontSize) {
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
  drawBevel1px(dl, x0 + 1.0f, y0 + 1.0f, x1 - 1.0f, y1 - 1.0f, hiCol, shCol);

  if (ImGui::GetCurrentContext() == nullptr) {
    return;
  }

  float chosenFontSize = fontSize;
  if (chosenFontSize <= 0.0f) {
    if (w >= 80.0f) {
      chosenFontSize = Typography::getSize(Typography::Role::Title);
    } else if (w >= 44.0f) {
      chosenFontSize = Typography::getSize(Typography::Role::Body);
    } else if (w >= 26.0f) {
      chosenFontSize = std::clamp(
          w * 0.30f, 8.0f, Typography::getSize(Typography::Role::Small));
    } else {
      chosenFontSize = Typography::getSize(Typography::Role::Small);
    }
  }
  ScopedBadgeFont badgeFont(chosenFontSize);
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
  static constexpr float kOffsets[8][2] = {
      {-1.0f, -1.0f}, {0.0f, -1.0f}, {1.0f, -1.0f}, {-1.0f, 0.0f},
      {1.0f, 0.0f},   {-1.0f, 1.0f}, {0.0f, 1.0f},  {1.0f, 1.0f},
  };
  for (const auto &off : kOffsets) {
    dl->AddText({tx + off[0], ty + off[1]}, shadowCol, text.data(),
                text.data() + text.size());
  }
  dl->AddText({tx, ty}, textCol, text.data(), text.data() + text.size());
  dl->PopClipRect();
}

} // namespace

Core::TileIndicatorType
tooltipBadgeToIndicator(TooltipHeaderBadge badge) noexcept {
  using T = Core::TileIndicatorType;
  switch (badge) {
  case TooltipHeaderBadge::Spawn:
    return T::Spawn;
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
  default:
    return B::None;
  }
}

void drawTileIndicator(ImDrawList *dl, Core::TileIndicatorType type,
                       ImVec2 minPos, ImVec2 maxPos, float alpha,
                       float fontSize) {
  if (!dl || type == Core::TileIndicatorType::None) {
    return;
  }
  const auto visual = Core::getTileIndicatorVisual(type);
  drawIndicatorBadgeImpl(dl, visual.r, visual.g, visual.b, visual.fullLabel,
                         visual.shortLabel, minPos, maxPos, alpha, fontSize);
}

void drawCustomTileIndicator(ImDrawList *dl, ImVec2 minPos, ImVec2 maxPos,
                             uint8_t r, uint8_t g, uint8_t b,
                             std::string_view fullLabel,
                             std::string_view shortLabel, float alpha,
                             float fontSize) {
  drawIndicatorBadgeImpl(dl, r, g, b, fullLabel, shortLabel, minPos, maxPos,
                         alpha, fontSize);
}

void drawMapTileIndicator(ImDrawList *dl, Core::TileIndicatorType type,
                          ImVec2 minPos, ImVec2 maxPos, float alpha) {
  if (!dl || !Core::isGpuTileIndicator(type)) {
    return;
  }
  const float x0 = std::round(minPos.x);
  const float y0 = std::round(minPos.y);
  const float x1 = std::round(maxPos.x);
  const float y1 = std::round(maxPos.y);
  const float w = x1 - x0;
  const float h = y1 - y0;
  if (w < 4.0f || h < 4.0f) {
    return;
  }

  auto px = [x0, w](int cell) noexcept -> float {
    return std::round(x0 + (w * static_cast<float>(cell)) / 32.0f);
  };
  auto py = [y0, h](int cell) noexcept -> float {
    return std::round(y0 + (h * static_cast<float>(cell)) / 32.0f);
  };

  const float clampedAlpha = std::clamp(alpha, 0.0f, 1.0f);
  const auto visual = Core::getTileIndicatorVisual(type);

  const uint8_t blackA = static_cast<uint8_t>(std::lround(250.0f * clampedAlpha));
  const uint8_t hiA = static_cast<uint8_t>(std::lround(217.0f * clampedAlpha));
  const uint8_t shA = static_cast<uint8_t>(std::lround(191.0f * clampedAlpha));
  const uint8_t washA = static_cast<uint8_t>(std::lround(128.0f * clampedAlpha));
  const uint8_t textA = static_cast<uint8_t>(std::lround(255.0f * clampedAlpha));

  const ImU32 zBlack = IM_COL32(13, 13, 18, blackA);
  const ImU32 bevelTopLeft = scaleChannelColor(visual.r, visual.g, visual.b,
                                               0.35f, 255.0f * 0.65f, hiA);
  const ImU32 bevelBotRight = scaleChannelColor(visual.r, visual.g, visual.b,
                                                0.70f, 255.0f * 0.30f, shA);
  const ImU32 zWash = IM_COL32(visual.r, visual.g, visual.b, washA);
  const ImU32 zWhite = IM_COL32(255, 255, 255, textA);

  // Layer 1: Outer 1-cell border (4 non-overlapping strips; NEVER fills interior).
  dl->AddRectFilled({px(0), py(0)}, {px(32), py(1)}, zBlack, 0.0f);
  dl->AddRectFilled({px(0), py(31)}, {px(32), py(32)}, zBlack, 0.0f);
  dl->AddRectFilled({px(0), py(1)}, {px(1), py(31)}, zBlack, 0.0f);
  dl->AddRectFilled({px(31), py(1)}, {px(32), py(31)}, zBlack, 0.0f);

  // Layer 2: Inner 1-cell bevel (matches evaluateTileIndicator lines 90-93).
  dl->AddRectFilled({px(1), py(1)}, {px(31), py(2)}, bevelTopLeft, 0.0f);
  dl->AddRectFilled({px(1), py(2)}, {px(2), py(31)}, bevelTopLeft, 0.0f);
  dl->AddRectFilled({px(2), py(30)}, {px(31), py(31)}, bevelBotRight, 0.0f);
  dl->AddRectFilled({px(30), py(2)}, {px(31), py(30)}, bevelBotRight, 0.0f);

  // Layer 3: Interior 50% translucent wash so underlying map tiles stay visible.
  dl->AddRectFilled({px(2), py(2)}, {px(30), py(30)}, zWash, 0.0f);

  // Layer 4: Zoom-scaled 32x32 bitmap text + 8-way black outline (ly = 11..19).
  const auto mask = Core::getTileIndicatorBitmapMask(type);
  constexpr uint32_t kInnerMask = 0x3FFFFFFCu; // bits 2..29
  auto emitBitRuns = [&](int ly, uint32_t bits, ImU32 color) {
    const float ry0 = py(ly);
    const float ry1 = py(ly + 1);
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
      dl->AddRectFilled({px(runStart), ry0}, {px(lx), ry1}, color, 0.0f);
    }
  };

  for (int ly = 11; ly <= 19; ++ly) {
    const int row = ly - 12;
    const uint32_t textBits =
        (row >= 0 && row < 7) ? (mask[row] & kInnerMask) : 0u;
    uint32_t dilated = 0u;
    for (int dy = -1; dy <= 1; ++dy) {
      const int r = row + dy;
      if (r >= 0 && r < 7) {
        const uint32_t m = mask[r];
        dilated |= m | (m << 1) | (m >> 1);
      }
    }
    const uint32_t outlineBits = (dilated & ~textBits) & kInnerMask;
    if (outlineBits != 0u) {
      emitBitRuns(ly, outlineBits, zBlack);
    }
    if (textBits != 0u) {
      emitBitRuns(ly, textBits, zWhite);
    }
  }
}

void drawIndicatorBadgeImpl(ImDrawList *dl, uint8_t r, uint8_t g, uint8_t b,
                            std::string_view fullSv, std::string_view shortSv,
                            ImVec2 minPos, ImVec2 maxPos, float alpha,
                            float fontSize) {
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
  drawBevel1px(dl, x0 + 1.0f, y0 + 1.0f, x1 - 1.0f, y1 - 1.0f, hiCol, shCol);

  if (ImGui::GetCurrentContext() == nullptr) {
    return;
  }

  float chosenFontSize = fontSize;
  if (chosenFontSize <= 0.0f) {
    if (w >= 80.0f) {
      chosenFontSize = Typography::getSize(Typography::Role::Title);
    } else if (w >= 44.0f) {
      chosenFontSize = Typography::getSize(Typography::Role::Body);
    } else if (w >= 26.0f) {
      chosenFontSize = std::clamp(
          w * 0.30f, 8.0f, Typography::getSize(Typography::Role::Small));
    } else {
      chosenFontSize = Typography::getSize(Typography::Role::Small);
    }
  }
  ScopedBadgeFont badgeFont(chosenFontSize);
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
  static constexpr float kOffsets[8][2] = {
      {-1.0f, -1.0f}, {0.0f, -1.0f}, {1.0f, -1.0f}, {-1.0f, 0.0f},
      {1.0f, 0.0f},   {-1.0f, 1.0f}, {0.0f, 1.0f},  {1.0f, 1.0f},
  };
  for (const auto &off : kOffsets) {
    dl->AddText({tx + off[0], ty + off[1]}, shadowCol, text.data(),
                text.data() + text.size());
  }
  dl->AddText({tx, ty}, textCol, text.data(), text.data() + text.size());
  dl->PopClipRect();
}

} // namespace MapEditor::UI
