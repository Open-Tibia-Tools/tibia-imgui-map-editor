#include "UI/Widgets/PaletteTooltipPainter.h"

#include "Core/TileIndicatorTypes.h"
#include "Core/UiTextureRegion.h"
#include "Domain/ItemType.h"
#include "Rendering/Animation/ItemAnimation.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "UI/Core/SlotChrome.h"
#include "UI/Core/Typography.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "UI/Utils/BrushPreviewResolver.h"
#include "UI/Utils/ImGuiTexture.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Widgets/PaletteSlotRenderer.h"
#include "UI/Widgets/TileIndicatorPainter.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>

namespace MapEditor::UI {
using namespace MapEditor::Core::Tooltips;
namespace {

struct ScopedDrawClipRect {
  ImDrawList *dl = nullptr;
  ScopedDrawClipRect(ImDrawList *drawList, ImVec2 minPos, ImVec2 maxPos) : dl(drawList) {
    if (dl) dl->PushClipRect(minPos, maxPos, true);
  }
  ScopedDrawClipRect(ImDrawList *drawList, float x, float y, float w, float h, float inset = 1.0f)
      : ScopedDrawClipRect(drawList, {std::floor(x + inset), std::floor(y + inset)},
                           {std::floor(x + w - inset), std::floor(y + h - inset)}) {}
  ~ScopedDrawClipRect() {
    if (dl) dl->PopClipRect();
  }
  ScopedDrawClipRect(const ScopedDrawClipRect &) = delete;
  ScopedDrawClipRect &operator=(const ScopedDrawClipRect &) = delete;
};

[[nodiscard]] constexpr PaletteDogEarCategory mapAccentToCategory(TooltipCardAccent accent) noexcept {
  switch (accent) {
  case TooltipCardAccent::Ground:         return PaletteDogEarCategory::Ground;
  case TooltipCardAccent::Wall:           return PaletteDogEarCategory::Wall;
  case TooltipCardAccent::WallDecoration: return PaletteDogEarCategory::WallDecoration;
  case TooltipCardAccent::Door:           return PaletteDogEarCategory::Door;
  case TooltipCardAccent::Doodad:         return PaletteDogEarCategory::Doodad;
  case TooltipCardAccent::Table:          return PaletteDogEarCategory::Table;
  case TooltipCardAccent::Carpet:         return PaletteDogEarCategory::Carpet;
  case TooltipCardAccent::Border:         return PaletteDogEarCategory::Border;
  case TooltipCardAccent::Default:
  default:                                return PaletteDogEarCategory::DefaultRaw;
  }
}

[[nodiscard]] constexpr Typography::Role resolveTooltipTypographyRole(TooltipTextRole role) noexcept {
  return (role == TooltipTextRole::Title) ? Typography::Role::Body : Typography::Role::Small;
}

void drawText(ImDrawList *dl, float x, float y, ImU32 color, std::string_view text) {
  if (!text.empty()) {
    dl->AddText(ImVec2(std::floor(x), std::floor(y)), color, text.data(), text.data() + text.size());
  }
}

void drawCenteredText(ImDrawList *dl, float x, float y, float w, float h,
                      ImU32 color, std::string_view text) {
  if (text.empty()) return;
  const ImVec2 sz = ImGui::CalcTextSize(text.data(), text.data() + text.size());
  dl->AddText(ImVec2(std::floor(x + (w - sz.x) * 0.5f), std::floor(y + (h - sz.y) * 0.5f)),
              color, text.data(), text.data() + text.size());
}

void drawBevel1px(ImDrawList *dl, float x0, float y0, float x1, float y1,
                  ImU32 topLeftCol, ImU32 bottomRightCol) {
  if (x1 <= x0 + 1.0f || y1 <= y0 + 1.0f) return;
  dl->AddRectFilled({x0, y0}, {x1, y0 + 1.0f}, topLeftCol, 0.0f);
  dl->AddRectFilled({x0, y0 + 1.0f}, {x0 + 1.0f, y1}, topLeftCol, 0.0f);
  dl->AddRectFilled({x0 + 1.0f, y1 - 1.0f}, {x1, y1}, bottomRightCol, 0.0f);
  dl->AddRectFilled({x1 - 1.0f, y0 + 1.0f}, {x1, y1 - 1.0f}, bottomRightCol, 0.0f);
}

[[nodiscard]] ImU32 brightenBorderColor(ImU32 color, float t) noexcept {
  const float amount = std::clamp(t, 0.0f, 1.0f) * 0.35f;
  if (amount <= 0.0f) {
    return color;
  }
  const int r = static_cast<int>((color >> IM_COL32_R_SHIFT) & 0xFFu);
  const int g = static_cast<int>((color >> IM_COL32_G_SHIFT) & 0xFFu);
  const int b = static_cast<int>((color >> IM_COL32_B_SHIFT) & 0xFFu);
  const int a = static_cast<int>((color >> IM_COL32_A_SHIFT) & 0xFFu);
  auto lift = [amount](int ch) noexcept -> int {
    return std::clamp(
        static_cast<int>(std::lround(static_cast<float>(ch) +
                                     (255.0f - static_cast<float>(ch)) * amount)),
        0, 255);
  };
  return IM_COL32(lift(r), lift(g), lift(b), a);
}

void drawCardChrome(ImDrawList *dl, float x0, float y0, float w, float h,
                    ImU32 accentColor, const TooltipPaintPalette &p,
                    bool highlightActive, float hoverProgress, float dpiScale) {
  const float x1 = x0 + w, y1 = y0 + h;
  const float hp = std::clamp(hoverProgress, 0.0f, 1.0f);
  if (hp > 0.001f) {
    const float s = std::max(0.5f, dpiScale);
    struct ShadowLayer {
      float expand;
      float offsetY;
      float alpha;
    };
    static constexpr std::array<ShadowLayer, 3> kShadowLayers = {{
        {6.0f, 5.0f, 26.0f},
        {4.0f, 3.5f, 44.0f},
        {2.0f, 2.0f, 68.0f},
    }};
    for (const ShadowLayer &layer : kShadowLayers) {
      const float ex = std::round(layer.expand * s * hp);
      const float oy = std::round(layer.offsetY * s * hp);
      const int a = std::clamp(static_cast<int>(std::lround(layer.alpha * hp)), 0, 255);
      dl->AddRectFilled({x0 - ex, y0 - ex * 0.5f + oy},
                        {x1 + ex, y1 + ex * 0.5f + oy},
                        IM_COL32(0, 0, 0, a), 0.0f);
    }
  }
  const ImU32 effectiveAccent =
      (hp > 0.001f) ? brightenBorderColor(accentColor, hp) : accentColor;
  if (highlightActive) {
    dl->AddRect({x0 - 1.0f, y0 - 1.0f}, {x1 + 1.0f, y1 + 1.0f}, p.highlightRing,
                0.0f, 0, 2.0f);
  }
  dl->AddRectFilled({x0, y0}, {x1, y1}, p.windowOutline, 0.0f);
  dl->AddRectFilled({x0 + 1.0f, y0 + 1.0f}, {x1 - 1.0f, y1 - 1.0f}, effectiveAccent, 0.0f);
  dl->AddRectFilled({x0 + 2.0f, y0 + 2.0f}, {x1 - 2.0f, y1 - 2.0f}, p.windowBg, 0.0f);
  drawBevel1px(dl, x0 + 2.0f, y0 + 2.0f, x1 - 2.0f, y1 - 2.0f, p.windowBevelDark, p.windowBevelLight);
}

void drawHorizontalGroove(ImDrawList *dl, float x, float y, float w, const TooltipPaintPalette &p) {
  const float x0 = std::floor(x), x1 = std::floor(x + w), gy = std::floor(y);
  if (x1 <= x0) return;
  dl->AddRectFilled({x0, gy - 1.0f}, {x1, gy}, p.dividerDark, 0.0f);
  dl->AddRectFilled({x0, gy}, {x1, gy + 1.0f}, p.dividerLight, 0.0f);
}

void drawVerticalGroove(ImDrawList *dl, float x, float yTop, float yBottom,
                        const TooltipPaintPalette &p) {
  const float gx = std::floor(x), y0 = std::floor(yTop), y1 = std::floor(yBottom);
  if (y1 <= y0) return;
  dl->AddRectFilled({gx - 1.0f, y0}, {gx, y1}, p.dividerDark, 0.0f);
  dl->AddRectFilled({gx, y0}, {gx + 1.0f, y1}, p.dividerLight, 0.0f);
}

void drawTooltipSlotBox(ImDrawList *dl, float x, float y, float w, float h,
                        const TooltipPaintPalette &p, bool isLight,
                        Core::SlotStyle style) {
  const float x0 = std::floor(x), y0 = std::floor(y), x1 = std::floor(x + w), y1 = std::floor(y + h);
  if (x1 <= x0 + 2.0f || y1 <= y0 + 2.0f) return;
  if (style == Core::SlotStyle::Rounded) {
    const float r = std::min(activeSlotRounding(3.0f, style),
                             std::min(x1 - x0, y1 - y0) * 0.5f);
    const ImU32 borderCol = isLight ? p.slotBevelDark : p.slotBevelLight;
    dl->AddRectFilled({x0, y0}, {x1, y1}, p.slotBg, r);
    dl->AddRect({x0, y0}, {x1, y1}, borderCol, r, 1.0f, ImDrawFlags_StrokeInside);
    return;
  }
  dl->AddRectFilled({x0 + 1.0f, y0 + 1.0f}, {x1 - 1.0f, y1 - 1.0f}, p.slotBg, 0.0f);
  drawBevel1px(dl, x0, y0, x1, y1, p.slotBevelDark, p.slotBevelLight);
}

bool drawTextureFitted(ImDrawList *dl, const Core::UiTextureRegion &reg,
                       float sx, float sy, float sw, float sh, float innerPad,
                       bool snapEdges) {
  if (!reg.isValid()) return false;
  const auto snap = [snapEdges](float v) { return snapEdges ? std::round(v) : std::floor(v); };
  const ImVec2 innerMin(snap(sx + innerPad), snap(sy + innerPad));
  const ImVec2 innerMax(snap(sx + sw - innerPad), snap(sy + sh - innerPad));
  if (innerMax.x <= innerMin.x || innerMax.y <= innerMin.y) return false;

  const Utils::FittedRect fit = Utils::FitSpriteInSlot(
      innerMin, innerMax,
      static_cast<float>(std::max<uint16_t>(1u, reg.width)),
      static_cast<float>(std::max<uint16_t>(1u, reg.height)));
  UI::addImageNearest(dl, reg.texture,
                      {fit.min_x, fit.min_y}, {fit.max_x, fit.max_y},
                      {reg.u0, reg.v0}, {reg.u1, reg.v1}, IM_COL32_WHITE);
  return true;
}

bool drawItemInSlot(ImDrawList *dl, uint32_t itemId,
                    std::optional<uint16_t> subtype, float sx, float sy,
                    float sw, float sh, float innerPad, bool snapEdges,
                    const TooltipPaintContext &ctx) {
  if (itemId == 0 || itemId > std::numeric_limits<uint16_t>::max() ||
      !ctx.clientData || !ctx.spriteManager) return false;
  const Domain::ItemType *it = ctx.clientData->getItemTypeByServerId(static_cast<uint16_t>(itemId));
  if (!it) return false;
  const bool animate = (ctx.uiAnimationMode != UiAnimationMode::Off);
  const int frame = (animate && it->frames > 1)
                        ? Rendering::ItemAnimation::getPhase(*it, ctx.elapsedMs, 0, 0, 0) : 0;
  return drawTextureFitted(dl, Utils::GetItemPreview(*ctx.spriteManager, it, subtype, frame),
                           sx, sy, sw, sh, innerPad, snapEdges);
}

void drawSlotTag(ImDrawList *dl, float sx, float sy, float sw, float sh, std::string_view tag,
                 TooltipTagAnchor anchor, float uiScale, const TooltipPaintPalette &p) {
  if (tag.empty()) return;
  Typography::ScopedFont tagFont(Typography::Role::Small);
  const ImVec2 sz = ImGui::CalcTextSize(tag.data(), tag.data() + tag.size());
  const float mx = std::max(2.0f * uiScale, sw * 0.06f);
  const float my = std::max(1.0f * uiScale, sh * 0.04f);
  float tx = sx + mx, ty = sy + my;
  if (anchor == TooltipTagAnchor::TopRight || anchor == TooltipTagAnchor::BottomRight) {
    tx = std::max(sx + 1.0f, sx + sw - mx - sz.x);
  }
  if (anchor == TooltipTagAnchor::BottomLeft || anchor == TooltipTagAnchor::BottomRight) {
    ty = std::max(sy + 1.0f, sy + sh - my - sz.y);
  }
  const float px = std::floor(tx), py = std::floor(ty);
  ScopedDrawClipRect clip(dl, sx, sy, sw, sh);
  dl->AddText({px + 1.0f, py + 1.0f}, p.tagShadow, tag.data(), tag.data() + tag.size());
  dl->AddText({px, py}, p.valueText, tag.data(), tag.data() + tag.size());
}

void drawSlotContents(ImDrawList *dl, const ImVec2 &origin, const TooltipPositionedSlot &ps,
                      const TooltipTileSlot &slot, float uiScale,
                      const TooltipPaintContext &ctx, const TooltipPaintPalette &p,
                      Core::SlotStyle slotStyle) {
  const float sx = origin.x + ps.slotRect.x, sy = origin.y + ps.slotRect.y;
  const float sw = ps.slotRect.w, sh = ps.slotRect.h;

  if (!ps.flushInGroup) drawTooltipSlotBox(dl, sx, sy, sw, sh, p, ctx.isLightTheme, slotStyle);
  if (slot.overflowCount > 0) {
    std::array<char, 24> buf{};
    if (slot.overflowStyle == TooltipOverflowStyle::PrefixPlus) {
      buf[0] = '+';
      if (auto [ptr, ec] = std::to_chars(buf.data() + 1, buf.data() + buf.size(), slot.overflowCount);
          ec == std::errc{}) {
        Typography::ScopedFont smallFont(Typography::Role::Small);
        ScopedDrawClipRect clip(dl, sx, sy, sw, sh);
        drawCenteredText(dl, sx, sy, sw, sh, p.countText,
                         std::string_view(buf.data(), static_cast<size_t>(ptr - buf.data())));
      }
    } else if (auto [ptr, ec] = std::to_chars(buf.data(), buf.data() + buf.size() - 1, slot.overflowCount);
               ec == std::errc{}) {
      *ptr++ = '+';
      ScopedDrawClipRect clip(dl, sx, sy, sw, sh);
      drawCenteredText(dl, sx, sy, sw, sh, p.countText,
                       std::string_view(buf.data(), static_cast<size_t>(ptr - buf.data())));
    }
    return;
  }
  if (!slot.emptyLabel.empty()) {
    { ScopedDrawClipRect clip(dl, sx, sy, sw, sh); drawCenteredText(dl, sx, sy, sw, sh, p.countText, slot.emptyLabel); }
    drawSlotTag(dl, sx, sy, sw, sh, slot.tag, slot.tagAnchor, uiScale, p);
    return;
  }
  if (slot.itemId == 0) return;

  drawItemInSlot(dl, slot.itemId, slot.subtype, sx, sy, sw, sh,
                 ps.flushInGroup ? 0.0f : 2.0f, ps.flushInGroup, ctx);
  if (!slot.tag.empty()) {
    drawSlotTag(dl, sx, sy, sw, sh, slot.tag, slot.tagAnchor, uiScale, p);
  } else if (slot.stackCount > 1u) {
    std::array<char, 16> countBuf{};
    if (auto [ptr, ec] = std::to_chars(countBuf.data(), countBuf.data() + countBuf.size(),
                                       slot.stackCount);
        ec == std::errc{}) {
      Typography::ScopedFont countFont(Typography::Role::Small);
      const std::string_view countSv(countBuf.data(), static_cast<size_t>(ptr - countBuf.data()));
      const ImVec2 sz = ImGui::CalcTextSize(countSv.data(), countSv.data() + countSv.size());
      const float mx = std::max(2.0f, sw * 0.06f);
      const float my = std::max(1.0f, sh * 0.04f);
      const float px = std::floor(std::max(sx + 1.0f, sx + sw - mx - sz.x));
      const float py = std::floor(std::max(sy + 1.0f, sy + sh - my - sz.y));
      ScopedDrawClipRect clip(dl, sx, sy, sw, sh);
      dl->AddText({px + 1.0f, py + 1.0f}, p.tagShadow, countSv.data(), countSv.data() + countSv.size());
      dl->AddText({px, py}, p.countText, countSv.data(), countSv.data() + countSv.size());
    }
  }
}

void renderHeaderVisual(ImDrawList *dl, const ImVec2 &origin, const TooltipCardData &card,
                        const TooltipRectF &slot,
                        const TooltipPaintContext &ctx, const TooltipPaintPalette &p,
                        Core::SlotStyle slotStyle) {
  const float sx = origin.x + slot.x, sy = origin.y + slot.y, sw = slot.w, sh = slot.h;
  drawTooltipSlotBox(dl, sx, sy, sw, sh, p, ctx.isLightTheme, slotStyle);

  if (card.headerCustomBadge.has_value()) {
    const auto &b = *card.headerCustomBadge;
    const float badgeSz = std::max(4.0f, std::min(sw, sh) - 4.0f);
    const float bx = sx + (sw - badgeSz) * 0.5f;
    const float by = sy + (sh - badgeSz) * 0.5f;
    drawCustomTileIndicator(dl, ImVec2(bx, by), ImVec2(bx + badgeSz, by + badgeSz),
                            b.r, b.g, b.b, b.fullLabel, b.shortLabel, 1.0f);
    return;
  }
  if (card.headerBadge != TooltipHeaderBadge::None) {
    const float badgeSz = std::max(4.0f, std::min(sw, sh) - 4.0f);
    drawTooltipHeaderBadge(dl, card.headerBadge, sx + (sw - badgeSz) * 0.5f,
                           sy + (sh - badgeSz) * 0.5f, badgeSz);
    return;
  }
  if (card.headerItemId != 0 &&
      drawItemInSlot(dl, card.headerItemId, card.headerSubtype, sx, sy, sw, sh,
                     2.0f, false, ctx)) {
    return;
  }
  if (ctx.brush != nullptr) {
    const bool animate = (ctx.uiAnimationMode != UiAnimationMode::Off);
    const auto preview = Utils::ResolveBrushPreview(ctx.brush, ctx.clientData, ctx.spriteManager,
                                                    animate, ctx.elapsedMs);
    if (preview.region.isValid()) {
      drawTextureFitted(dl, preview.region, sx, sy, sw, sh, 2.0f, false);
      return;
    }
    if (!preview.fallbackLabel.empty()) {
      Typography::ScopedFont smallFont(Typography::Role::Small);
      ScopedDrawClipRect clip(dl, sx, sy, sw, sh);
      drawCenteredText(dl, sx, sy, sw, sh, p.countText, preview.fallbackLabel);
    }
    return;
  }
  if (ctx.rawItemId != 0) {
    std::array<char, 16> idBuf{};
    if (auto [ptr, ec] = std::to_chars(idBuf.data(), idBuf.data() + idBuf.size(),
                                       ctx.rawItemId);
        ec == std::errc{}) {
      Typography::ScopedFont smallFont(Typography::Role::Small);
      ScopedDrawClipRect clip(dl, sx, sy, sw, sh);
      drawCenteredText(
          dl, sx, sy, sw, sh, p.countText,
          std::string_view(idBuf.data(), static_cast<size_t>(ptr - idBuf.data())));
    }
  }
}

void renderRightSection(ImDrawList *dl, const ImVec2 &origin,
                        const TooltipPositionedSection &sec, float uiScale,
                        const TooltipPaintContext &ctx, const TooltipPaintPalette &p,
                        Core::SlotStyle slotStyle) {
  drawText(dl, origin.x + sec.titleX, origin.y + sec.titleY, p.titleText, sec.title);

  if (!sec.groupFrames.empty()) {
    for (size_t fi = 0; fi < sec.groupFrames.size(); ++fi) {
      const TooltipRectF &gf = sec.groupFrames[fi];
      const float fx = origin.x + gf.x, fy = origin.y + gf.y;
      drawTooltipSlotBox(dl, fx, fy, gf.w, gf.h, p, ctx.isLightTheme, slotStyle);
      ScopedDrawClipRect clip(dl, fx, fy, gf.w, gf.h);
      for (const TooltipPositionedSlot &ps : sec.slots) {
        if (ps.flushInGroup && ps.groupFrameIndex == static_cast<int32_t>(fi)) {
          drawSlotContents(dl, origin, ps, ps.slot, uiScale, ctx, p, slotStyle);
        }
      }
    }
    for (const TooltipPositionedSlot &ps : sec.slots) {
      const bool inFrame = ps.flushInGroup && ps.groupFrameIndex >= 0 &&
                           static_cast<size_t>(ps.groupFrameIndex) < sec.groupFrames.size();
      if (!inFrame) drawSlotContents(dl, origin, ps, ps.slot, uiScale, ctx, p, slotStyle);
    }
    return;
  }

  const uint32_t decayStep = (ctx.tooltipShownElapsedMs > 0.0)
                                 ? static_cast<uint32_t>(ctx.tooltipShownElapsedMs / kTooltipDecayAnimIntervalMs)
                                 : 0u;
  for (const TooltipPositionedSlot &ps : sec.slots) {
    if (sec.animatedFrames.size() > 1) {
      const size_t idx = selectTooltipAnimatedFrameIndex(sec.animatedFrames.size(), decayStep);
      TooltipTileSlot active = sec.animatedFrames[idx];
      std::array<char, 32> tagBuf{};
      char *end = tagBuf.data() + tagBuf.size();
      if (auto [p1, ec1] = std::to_chars(tagBuf.data(), end, idx + 1); ec1 == std::errc{} && p1 < end) {
        *p1++ = '/';
        if (auto [p2, ec2] = std::to_chars(p1, end, sec.animatedFrames.size()); ec2 == std::errc{}) {
          active.tag = std::string_view(tagBuf.data(), static_cast<size_t>(p2 - tagBuf.data()));
        }
      }
      active.tagAnchor = TooltipTagAnchor::BottomRight;
      drawSlotContents(dl, origin, ps, active, uiScale, ctx, p, slotStyle);
    } else {
      drawSlotContents(dl, origin, ps, ps.slot, uiScale, ctx, p, slotStyle);
    }
  }
}

void renderTextWell(ImDrawList *dl, float x0, float y0, float cardW,
                    const TooltipCardLayout &layout,
                    const TooltipPaintPalette &p) {
  if (!layout.textWellRect.has_value()) {
    return;
  }
  if (layout.textWellDividerY > 0.0f) {
    drawHorizontalGroove(dl, x0 + layout.padding, y0 + layout.textWellDividerY,
                         cardW - layout.padding * 2.0f, p);
  }
  const TooltipRectF &wr = *layout.textWellRect;
  const float wx0 = std::floor(x0 + wr.x);
  const float wy0 = std::floor(y0 + wr.y);
  const float wx1 = std::floor(x0 + wr.x + wr.w);
  const float wy1 = std::floor(y0 + wr.y + wr.h);
  if (wx1 <= wx0 + 2.0f || wy1 <= wy0 + 2.0f) {
    return;
  }
  dl->AddRectFilled({wx0 + 1.0f, wy0 + 1.0f}, {wx1 - 1.0f, wy1 - 1.0f}, p.textWellBg, 0.0f);
  drawBevel1px(dl, wx0, wy0, wx1, wy1, p.slotBevelDark, p.slotBevelLight);

  ScopedDrawClipRect clip(dl, wx0, wy0, wx1 - wx0, wy1 - wy0, 2.0f);
  float lineY = wy0 + layout.textWellPadY;
  const float lineX = wx0 + layout.textWellPadX;
  for (const std::string_view line : layout.readableTextLines) {
    if (!line.empty()) {
      drawText(dl, lineX, lineY, p.readableText, line);
    }
    lineY += layout.textWellLineAdvance;
  }
}

void renderLeftColumn(ImDrawList *dl, float x0, float y0, float w, float h, bool twoColumn,
                      const TooltipCardLayout &layout, const TooltipPaintPalette &p) {
  const float clipRight = twoColumn ? std::floor(x0 + layout.colDividerX - 2.0f) : (x0 + w - 3.0f);
  ScopedDrawClipRect clip(dl, {x0 + 3.0f, y0 + 3.0f}, {std::max(x0 + 4.0f, clipRight), y0 + h - 3.0f});
  if (layout.leftFieldsHeader.has_value()) {
    drawText(dl, x0 + layout.leftFieldsHeader->x, y0 + layout.leftFieldsHeader->y,
             p.titleText, layout.leftFieldsHeader->text);
  }
  for (const TooltipPositionedField &f : layout.leftFields) {
    drawText(dl, x0 + f.labelX, y0 + f.y, p.labelText, f.label);
    if (f.swatchRect.has_value() && f.swatchColor.has_value()) {
      const TooltipRectF &sr = *f.swatchRect;
      const TooltipColorSwatch &c = *f.swatchColor;
      const float sx0 = std::floor(x0 + sr.x), sy0 = std::floor(y0 + sr.y);
      const float sx1 = std::floor(x0 + sr.x + sr.w), sy1 = std::floor(y0 + sr.y + sr.h);
      dl->AddRectFilled({sx0, sy0}, {sx1, sy1}, IM_COL32(c.r, c.g, c.b, 255), 0.0f);
      drawBevel1px(dl, sx0, sy0, sx1, sy1, p.dividerLight, p.dividerLight);
    }
    const ImU32 valueColor = resolveFieldValueColor(f.tone, p);
    if (!f.wrappedLines.empty()) {
      float lineY = y0 + f.y;
      for (const std::string_view line : f.wrappedLines) {
        if (!line.empty()) {
          drawText(dl, x0 + f.valueX, lineY, valueColor, line);
        }
        lineY += f.lineAdvance;
      }
    } else if (!f.value.empty()) {
      drawText(dl, x0 + f.valueX, y0 + f.y, valueColor, f.value);
    }
  }
  if (layout.leftDivider.has_value()) {
    drawHorizontalGroove(dl, x0 + layout.leftDivider->x, y0 + layout.leftDivider->y, layout.leftDivider->w, p);
  }
  for (const TooltipPositionedAttributeGroup &group : layout.attributeGroups) {
    drawText(dl, x0 + group.header.x, y0 + group.header.y, p.titleText, group.header.text);
    for (const TooltipPositionedAttribute &a : group.items) {
      const ImU32 dotCol = (a.tone == TooltipAttributeTone::Positive) ? p.dotPositive
                           : (a.tone == TooltipAttributeTone::Warning) ? p.dotWarning
                           : (a.tone == TooltipAttributeTone::Accent)  ? p.dotAccent
                                                                       : p.dotNeutral;
      dl->AddCircleFilled({x0 + a.dotCx, y0 + a.dotCy}, a.dotR, dotCol, 12);
      drawText(dl, x0 + a.textX, y0 + a.y, p.bodyText, a.label);
    }
  }
}

[[nodiscard]] ImU32 scaleColorAlpha(ImU32 col, float alphaScale) noexcept {
  const float a = static_cast<float>((col >> IM_COL32_A_SHIFT) & 0xFFu);
  const int na = std::clamp(static_cast<int>(std::lround(a * std::clamp(alphaScale, 0.0f, 1.0f))), 0, 255);
  return (col & ~(0xFFu << IM_COL32_A_SHIFT)) | (static_cast<ImU32>(na) << IM_COL32_A_SHIFT);
}

} // namespace

TooltipPaintPalette resolveTooltipPaintPalette(bool isLight) noexcept {
  const auto pick = [isLight](ImU32 d, ImU32 l) noexcept { return isLight ? l : d; };
  return {
      .windowOutline = pick(IM_COL32(13, 14, 16, 255), IM_COL32(120, 122, 130, 255)),
      .windowBg = pick(IM_COL32(24, 26, 30, 255), IM_COL32(235, 236, 240, 255)),
      .windowBevelDark = pick(IM_COL32(14, 15, 17, 255), IM_COL32(170, 172, 180, 255)),
      .windowBevelLight = pick(IM_COL32(48, 52, 60, 255), IM_COL32(255, 255, 255, 255)),
      .slotBg = pick(IM_COL32(18, 20, 24, 255), IM_COL32(215, 216, 222, 255)),
      .slotBevelDark = pick(IM_COL32(14, 15, 17, 255), IM_COL32(160, 162, 170, 255)),
      .slotBevelLight = pick(IM_COL32(52, 56, 64, 255), IM_COL32(255, 255, 255, 255)),
      .dividerDark = pick(IM_COL32(14, 15, 17, 255), IM_COL32(170, 172, 180, 255)),
      .dividerLight = pick(IM_COL32(46, 50, 58, 255), IM_COL32(255, 255, 255, 255)),
      .textWellBg = pick(IM_COL32(16, 17, 20, 255), IM_COL32(225, 226, 230, 255)),
      .titleText = pick(IM_COL32(255, 255, 255, 255), IM_COL32(20, 20, 24, 255)),
      .subtitleText = pick(IM_COL32(160, 165, 175, 255), IM_COL32(90, 95, 105, 255)),
      .bodyText = pick(IM_COL32(220, 220, 220, 255), IM_COL32(30, 30, 30, 255)),
      .labelText = pick(IM_COL32(220, 220, 220, 255), IM_COL32(80, 80, 80, 255)),
      .valueText = pick(IM_COL32(255, 215, 0, 255), IM_COL32(50, 50, 50, 255)),
      .accentValueText = pick(IM_COL32(255, 165, 0, 255), IM_COL32(155, 78, 0, 255)),
      .actionIdText = pick(IM_COL32(255, 165, 0, 255), IM_COL32(155, 78, 0, 255)),
      .uniqueIdText = pick(IM_COL32(100, 149, 237, 255), IM_COL32(30, 80, 180, 255)),
      .doorIdText = pick(IM_COL32(56, 196, 196, 255), IM_COL32(0, 100, 100, 255)),
      .depotIdText = pick(IM_COL32(0, 206, 209, 255), IM_COL32(0, 108, 112, 255)),
      .readableText = pick(IM_COL32(255, 215, 0, 255), IM_COL32(120, 82, 0, 255)),
      .teleportText = pick(IM_COL32(206, 120, 230, 255), IM_COL32(120, 40, 160, 255)),
      .waypointText = pick(IM_COL32(0, 160, 255, 255), IM_COL32(0, 92, 184, 255)),
      .countText = pick(IM_COL32(200, 200, 200, 255), IM_COL32(60, 60, 60, 255)),
      .tagShadow = IM_COL32(0, 0, 0, 220),
      .dotNeutral = pick(IM_COL32(160, 165, 175, 255), IM_COL32(90, 95, 105, 255)),
      .dotPositive = pick(IM_COL32(96, 196, 142, 255), IM_COL32(32, 132, 76, 255)),
      .dotWarning = pick(IM_COL32(240, 185, 64, 255), IM_COL32(180, 120, 0, 255)),
      .dotAccent = pick(IM_COL32(186, 85, 211, 255), IM_COL32(120, 40, 160, 255)),
      .highlightRing = pick(IM_COL32(255, 224, 96, 255), IM_COL32(205, 132, 0, 255)),
  };
}

ImU32 resolveFieldValueColor(TooltipFieldTone tone,
                             const TooltipPaintPalette &p) noexcept {
  switch (tone) {
  case TooltipFieldTone::Accent:       return p.accentValueText;
  case TooltipFieldTone::ActionId:     return p.actionIdText;
  case TooltipFieldTone::UniqueId:     return p.uniqueIdText;
  case TooltipFieldTone::DoorId:       return p.doorIdText;
  case TooltipFieldTone::DepotId:      return p.depotIdText;
  case TooltipFieldTone::ReadableText: return p.readableText;
  case TooltipFieldTone::Teleport:     return p.teleportText;
  case TooltipFieldTone::Waypoint:     return p.waypointText;
  case TooltipFieldTone::Body:         return p.bodyText;
  case TooltipFieldTone::Default:
  default:                             return p.valueText;
  }
}

ImU32 getTooltipAccentColor(TooltipCardAccent accent, bool isLightTheme) noexcept {
  switch (accent) {
  case TooltipCardAccent::Item:
    return isLightTheme ? IM_COL32(110, 115, 125, 255) : IM_COL32(150, 155, 165, 255);
  case TooltipCardAccent::Text:
    return isLightTheme ? IM_COL32(175, 122, 0, 255) : IM_COL32(255, 215, 0, 255);
  case TooltipCardAccent::Teleport:
    return isLightTheme ? IM_COL32(128, 48, 168, 255) : IM_COL32(198, 108, 224, 255);
  case TooltipCardAccent::Depot:
    return isLightTheme ? IM_COL32(0, 118, 122, 255) : IM_COL32(0, 206, 209, 255);
  case TooltipCardAccent::Waypoint: {
    const auto vis = Core::getTileIndicatorVisual(Core::TileIndicatorType::Waypoint);
    return isLightTheme ? IM_COL32(0, 108, 198, 255) : IM_COL32(vis.r, vis.g, vis.b, 255);
  }
  case TooltipCardAccent::TownTemple: {
    const auto vis = Core::getTileIndicatorVisual(Core::TileIndicatorType::TownTemple);
    return isLightTheme ? IM_COL32(182, 138, 0, 255) : IM_COL32(vis.r, vis.g, vis.b, 255);
  }
  case TooltipCardAccent::House: {
    const auto vis = Core::getTileIndicatorVisual(Core::TileIndicatorType::House);
    return isLightTheme ? IM_COL32(45, 135, 10, 255) : IM_COL32(vis.r, vis.g, vis.b, 255);
  }
  case TooltipCardAccent::Zone:
    return isLightTheme ? IM_COL32(40, 115, 185, 255) : IM_COL32(120, 190, 255, 255);
  default:
    return getDogEarColor(mapAccentToCategory(accent), isLightTheme);
  }
}

TooltipTextMetrics queryTooltipTextMetricsImGui() {
  const float titleFallback = Typography::getSize(Typography::Role::Body);
  const float smallFallback = Typography::getSize(Typography::Role::Small);
  if (ImGui::GetCurrentContext() == nullptr) return {titleFallback, smallFallback};
  TooltipTextMetrics m;
  { Typography::ScopedFont f(Typography::Role::Body);  m.titleLineHeight = ImGui::GetTextLineHeight(); }
  { Typography::ScopedFont f(Typography::Role::Small); m.smallLineHeight = ImGui::GetTextLineHeight(); }
  return m;
}

float measureTooltipTextImGui(TooltipTextRole role, std::string_view text) {
  if (text.empty()) return 0.0f;
  const Typography::Role fontRole = resolveTooltipTypographyRole(role);
  if (ImGui::GetCurrentContext() == nullptr) {
    return static_cast<float>(text.size()) * Typography::getSize(fontRole) * 0.55f;
  }
  Typography::ScopedFont font(fontRole);
  return ImGui::CalcTextSize(text.data(), text.data() + text.size()).x;
}

void drawTooltipHeaderBadge(ImDrawList *dl, TooltipHeaderBadge badge, float x, float y, float size) {
  if (!dl || badge == TooltipHeaderBadge::None || size <= 4.0f) return;
  drawTileIndicator(dl, tooltipBadgeToIndicator(badge),
                    ImVec2(x, y), ImVec2(x + size, y + size), 1.0f);
}

void drawMapCardDeckCountPill(ImDrawList *dl, const ImVec2 &cardOrigin,
                              float cardWidth, uint32_t hiddenCount,
                              float alphaScale, bool isLightTheme,
                              float dpiScale) {
  if (!dl || hiddenCount == 0u || alphaScale <= 0.01f) return;
  std::array<char, 16> buf{};
  buf[0] = '+';
  auto [ptr, ec] = std::to_chars(buf.data() + 1, buf.data() + buf.size(), hiddenCount);
  if (ec != std::errc{}) return;
  const std::string_view label(buf.data(), static_cast<size_t>(ptr - buf.data()));
  const float s = std::max(0.5f, dpiScale);
  const TooltipPaintPalette p = resolveTooltipPaintPalette(isLightTheme);
  Typography::ScopedFont smallFont(Typography::Role::Small);
  const ImVec2 ts = ImGui::CalcTextSize(label.data(), label.data() + label.size());
  const float pw = std::ceil(ts.x + 10.0f * s);
  const float ph = std::ceil(std::max(14.0f * s, ts.y + 3.0f * s));
  const float px0 = std::floor(cardOrigin.x + cardWidth - pw - 6.0f * s);
  const float py0 = std::floor(cardOrigin.y - ph * 0.55f);
  const float px1 = px0 + pw, py1 = py0 + ph;
  const ImU32 accent = scaleColorAlpha(getTooltipAccentColor(TooltipCardAccent::Waypoint, isLightTheme), alphaScale);
  dl->AddRectFilled({px0, py0}, {px1, py1}, scaleColorAlpha(p.windowOutline, alphaScale), 0.0f);
  dl->AddRectFilled({px0 + 1.0f, py0 + 1.0f}, {px1 - 1.0f, py1 - 1.0f}, accent, 0.0f);
  dl->AddRectFilled({px0 + 2.0f, py0 + 2.0f}, {px1 - 2.0f, py1 - 2.0f}, scaleColorAlpha(p.slotBg, alphaScale), 0.0f);
  drawCenteredText(dl, px0, py0, pw, ph, scaleColorAlpha(p.titleText, alphaScale), label);
}

void renderTooltipLayout(ImDrawList *dl, const ImVec2 &origin, const TooltipCardData &card,
                         const TooltipCardLayout &layout, const TooltipPaintContext &ctx) {
  if (!dl || layout.width <= 4.0f || layout.height <= 4.0f) return;
  const TooltipPaintPalette p = resolveTooltipPaintPalette(ctx.isLightTheme);
  ImU32 accentCol = 0;
  if (card.headerAccentOverride.has_value()) {
    const auto &ov = *card.headerAccentOverride;
    const float kLightDarken = 0.72f;
    const auto ch = [isLight = ctx.isLightTheme, kLightDarken](uint8_t c) noexcept -> int {
      return isLight
                 ? std::clamp(static_cast<int>(std::lround(static_cast<float>(c) * kLightDarken)), 0, 255)
                 : static_cast<int>(c);
    };
    accentCol = IM_COL32(ch(ov.r), ch(ov.g), ch(ov.b), 255);
  } else {
    accentCol = getTooltipAccentColor(card.accent, ctx.isLightTheme);
  }
  const float x0 = std::floor(origin.x), y0 = std::floor(origin.y);
  const float w = std::ceil(layout.width), h = std::ceil(layout.height);
  const ImVec2 snapOrigin(x0, y0);
  const float s = std::max(0.5f, ctx.dpiScale);
  const bool clipBottom = ctx.clipBottomY.has_value() && *ctx.clipBottomY < y0 + h;
  const float effBottom = clipBottom ? std::max(y0 + 4.0f, std::floor(*ctx.clipBottomY)) : (y0 + h);
  std::optional<ScopedDrawClipRect> deckClip;
  if (clipBottom) {
    deckClip.emplace(dl, ImVec2(x0 - 12.0f * s, y0 - 8.0f * s), ImVec2(x0 + w + 12.0f * s, effBottom));
  }

  const Core::SlotStyle slotStyle = getActiveSlotStyle();
  drawCardChrome(dl, x0, y0, w, h, accentCol, p, ctx.highlightActive, ctx.hoverProgress, ctx.dpiScale);
  renderHeaderVisual(dl, snapOrigin, card, layout.headerSlot, ctx, p, slotStyle);

  const float headerClipBottom = std::min(effBottom - 2.0f, y0 + layout.dividerY);
  float titleClipRight = x0 + w - 3.0f;
  if (layout.headerRightPillRect.has_value()) {
    titleClipRight = std::min(titleClipRight, x0 + layout.headerRightPillRect->x - 3.0f * s);
  }
  {
    Typography::ScopedFont titleFont(Typography::Role::Body);
    ScopedDrawClipRect clip(dl, {x0 + 3.0f, y0 + 3.0f}, {std::max(x0 + 4.0f, titleClipRight), headerClipBottom});
    drawText(dl, x0 + layout.titleX, y0 + layout.titleY, p.titleText, card.title);
  }

  Typography::ScopedFont bodyFont(Typography::Role::Small);
  if (!card.subtitle.empty()) {
    ScopedDrawClipRect clip(dl, {x0 + 3.0f, y0 + 3.0f}, {x0 + w - 3.0f, headerClipBottom});
    drawText(dl, x0 + layout.titleX, y0 + layout.subtitleY, p.subtitleText, card.subtitle);
  }
  if (layout.headerRightPillRect.has_value() && !card.headerRightPill.empty()) {
    const TooltipRectF &pr = *layout.headerRightPillRect;
    drawTooltipSlotBox(dl, x0 + pr.x, y0 + pr.y, pr.w, pr.h, p, ctx.isLightTheme, Core::SlotStyle::Sunken);
    drawCenteredText(dl, x0 + pr.x, y0 + pr.y, pr.w, pr.h, p.subtitleText, card.headerRightPill);
  }

  const bool hasBody = layout.leftFieldsHeader.has_value() || !layout.leftFields.empty() ||
                       !layout.attributeGroups.empty() || layout.textWellRect.has_value() ||
                       !layout.rightSections.empty();
  if (hasBody || !layout.footerLines.empty()) {
    drawHorizontalGroove(dl, x0 + layout.padding, y0 + layout.dividerY, w - layout.padding * 2.0f, p);
  }

  renderLeftColumn(dl, x0, y0, w, h, card.twoColumn, layout, p);
  renderTextWell(dl, x0, y0, w, layout, p);

  if (card.twoColumn && layout.colDividerBottom > layout.colDividerTop) {
    drawVerticalGroove(dl, x0 + layout.colDividerX, y0 + layout.colDividerTop, y0 + layout.colDividerBottom, p);
  }
  const float uiScale = std::max(0.5f, layout.scale.uiScale);
  for (const TooltipPositionedSection &sec : layout.rightSections) {
    if (sec.dividerY.has_value()) drawHorizontalGroove(dl, x0 + layout.padding, y0 + *sec.dividerY, w - layout.padding * 2.0f, p);
    renderRightSection(dl, snapOrigin, sec, uiScale, ctx, p, slotStyle);
  }
  if (layout.footerDividerY.has_value()) drawHorizontalGroove(dl, x0 + layout.padding, y0 + *layout.footerDividerY, w - layout.padding * 2.0f, p);
  if (!layout.footerLines.empty()) {
    ScopedDrawClipRect clip(dl, {x0 + 3.0f, y0 + 3.0f}, {x0 + w - 3.0f, effBottom - 2.0f});
    for (const TooltipPositionedLabel &line : layout.footerLines) drawText(dl, x0 + line.x, y0 + line.y, p.subtitleText, line.text);
  }
  if (clipBottom) {
    const ImU32 effectiveAccent = (ctx.hoverProgress > 0.001f) ? brightenBorderColor(accentCol, ctx.hoverProgress) : accentCol;
    dl->AddRectFilled({x0, effBottom - 1.0f}, {x0 + w, effBottom}, p.windowOutline, 0.0f);
    dl->AddRectFilled({x0 + 1.0f, effBottom - 2.0f}, {x0 + w - 1.0f, effBottom - 1.0f}, effectiveAccent, 0.0f);
  }
}

} // namespace MapEditor::UI
