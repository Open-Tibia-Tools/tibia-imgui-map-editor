#include "UI/Widgets/PaletteTooltipPainter.h"

#include "Domain/ItemType.h"
#include "Rendering/Animation/ItemAnimation.h"
#include "Rendering/Core/Texture.h"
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

class ScopedTooltipFont {
  bool pushed_ = false;
public:
  explicit ScopedTooltipFont(float sizePx) noexcept {
    if (ImGui::GetCurrentContext() != nullptr && ImGui::GetFont() != nullptr && sizePx > 0.0f) {
      ImGui::PushFont(nullptr, sizePx);
      pushed_ = true;
    }
  }
  ~ScopedTooltipFont() noexcept {
    if (pushed_ && ImGui::GetCurrentContext() != nullptr) ImGui::PopFont();
  }
  ScopedTooltipFont(const ScopedTooltipFont &) = delete;
  ScopedTooltipFont &operator=(const ScopedTooltipFont &) = delete;
};

[[nodiscard]] constexpr float resolveTooltipFontSize(TooltipTextRole role, const TooltipFontSizes &s) noexcept {
  return (role == TooltipTextRole::Title) ? s.title : (role == TooltipTextRole::Tag ? s.tag : s.body);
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

void drawCardChrome(ImDrawList *dl, float x0, float y0, float w, float h,
                    ImU32 accentColor, const TooltipPaintPalette &p) {
  const float x1 = x0 + w, y1 = y0 + h;
  dl->AddRectFilled({x0, y0}, {x1, y1}, p.windowOutline, 0.0f);
  dl->AddRectFilled({x0 + 1.0f, y0 + 1.0f}, {x1 - 1.0f, y1 - 1.0f}, accentColor, 0.0f);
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

bool drawTextureFitted(ImDrawList *dl, const Rendering::Texture *tex, float sx, float sy,
                       float sw, float sh, float innerPad, bool snapEdges) {
  if (!tex || !tex->isValid()) return false;
  const auto snap = [snapEdges](float v) { return snapEdges ? std::round(v) : std::floor(v); };
  const ImVec2 innerMin(snap(sx + innerPad), snap(sy + innerPad));
  const ImVec2 innerMax(snap(sx + sw - innerPad), snap(sy + sh - innerPad));
  if (innerMax.x <= innerMin.x || innerMax.y <= innerMin.y) return false;

  const Utils::FittedRect fit = Utils::FitSpriteInSlot(
      innerMin, innerMax, static_cast<float>(std::max<uint32_t>(1u, tex->getWidth())),
      static_cast<float>(std::max<uint32_t>(1u, tex->getHeight())));
  UI::addImageNearest(dl, Core::TextureHandle::fromUint(tex->id()),
                      {fit.min_x, fit.min_y}, {fit.max_x, fit.max_y},
                      {0.0f, 0.0f}, {1.0f, 1.0f}, IM_COL32_WHITE);
  return true;
}

bool drawItemInSlot(ImDrawList *dl, uint32_t itemId, float sx, float sy, float sw, float sh,
                    float innerPad, bool snapEdges, const TooltipPaintContext &ctx) {
  if (itemId == 0 || itemId > std::numeric_limits<uint16_t>::max() ||
      !ctx.clientData || !ctx.spriteManager) return false;
  const Domain::ItemType *it = ctx.clientData->getItemTypeByServerId(static_cast<uint16_t>(itemId));
  if (!it) return false;
  const bool animate = (ctx.uiAnimationMode != UiAnimationMode::Off);
  const int frame = (animate && it->frames > 1)
                        ? Rendering::ItemAnimation::getPhase(*it, ctx.elapsedMs, 0, 0, 0) : 0;
  return drawTextureFitted(dl, Utils::GetItemPreview(*ctx.spriteManager, it, std::nullopt, frame),
                           sx, sy, sw, sh, innerPad, snapEdges);
}

void drawSlotTag(ImDrawList *dl, float sx, float sy, float sw, float sh, std::string_view tag,
                 TooltipTagAnchor anchor, float uiScale, float tagFontSize, const TooltipPaintPalette &p) {
  if (tag.empty()) return;
  ScopedTooltipFont tagFont(tagFontSize);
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
                      const TooltipTileSlot &slot, float uiScale, float tagFontSize,
                      const TooltipPaintContext &ctx, const TooltipPaintPalette &p,
                      Core::SlotStyle slotStyle) {
  const float sx = origin.x + ps.slotRect.x, sy = origin.y + ps.slotRect.y;
  const float sw = ps.slotRect.w, sh = ps.slotRect.h;

  if (!ps.flushInGroup) drawTooltipSlotBox(dl, sx, sy, sw, sh, p, ctx.isLightTheme, slotStyle);
  if (slot.overflowCount > 0) {
    std::array<char, 24> buf{};
    if (auto [ptr, ec] = std::to_chars(buf.data(), buf.data() + buf.size() - 1, slot.overflowCount);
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
    drawSlotTag(dl, sx, sy, sw, sh, slot.tag, slot.tagAnchor, uiScale, tagFontSize, p);
    return;
  }
  if (slot.itemId == 0) return;

  drawItemInSlot(dl, slot.itemId, sx, sy, sw, sh, ps.flushInGroup ? 0.0f : 2.0f, ps.flushInGroup, ctx);
  drawSlotTag(dl, sx, sy, sw, sh, slot.tag, slot.tagAnchor, uiScale, tagFontSize, p);
}

void renderHeaderVisual(ImDrawList *dl, const ImVec2 &origin, const TooltipCardData &card,
                        const TooltipRectF &slot, float tagFontSize,
                        const TooltipPaintContext &ctx, const TooltipPaintPalette &p,
                        Core::SlotStyle slotStyle) {
  const float sx = origin.x + slot.x, sy = origin.y + slot.y, sw = slot.w, sh = slot.h;
  drawTooltipSlotBox(dl, sx, sy, sw, sh, p, ctx.isLightTheme, slotStyle);

  if (card.headerBadge != TooltipHeaderBadge::None) {
    const float badgeSz = std::max(4.0f, std::min(sw, sh) - 4.0f);
    drawTooltipHeaderBadge(dl, card.headerBadge, sx + (sw - badgeSz) * 0.5f,
                           sy + (sh - badgeSz) * 0.5f, badgeSz, tagFontSize);
    return;
  }
  if (card.headerItemId != 0 &&
      drawItemInSlot(dl, card.headerItemId, sx, sy, sw, sh, 2.0f, false, ctx)) {
    return;
  }
  if (ctx.brush != nullptr) {
    const bool animate = (ctx.uiAnimationMode != UiAnimationMode::Off);
    const auto preview = Utils::ResolveBrushPreview(ctx.brush, ctx.clientData, ctx.spriteManager,
                                                    animate, ctx.elapsedMs);
    if (preview.texture && preview.texture->isValid()) {
      drawTextureFitted(dl, preview.texture, sx, sy, sw, sh, 2.0f, false);
      return;
    }
    if (!preview.fallbackLabel.empty()) {
      ScopedTooltipFont smallFont(tagFontSize);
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
      ScopedTooltipFont smallFont(tagFontSize);
      ScopedDrawClipRect clip(dl, sx, sy, sw, sh);
      drawCenteredText(
          dl, sx, sy, sw, sh, p.countText,
          std::string_view(idBuf.data(), static_cast<size_t>(ptr - idBuf.data())));
    }
  }
}

void renderRightSection(ImDrawList *dl, const ImVec2 &origin,
                        const TooltipPositionedSection &sec, float uiScale, float tagFontSize,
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
          drawSlotContents(dl, origin, ps, ps.slot, uiScale, tagFontSize, ctx, p, slotStyle);
        }
      }
    }
    for (const TooltipPositionedSlot &ps : sec.slots) {
      const bool inFrame = ps.flushInGroup && ps.groupFrameIndex >= 0 &&
                           static_cast<size_t>(ps.groupFrameIndex) < sec.groupFrames.size();
      if (!inFrame) drawSlotContents(dl, origin, ps, ps.slot, uiScale, tagFontSize, ctx, p, slotStyle);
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
      drawSlotContents(dl, origin, ps, active, uiScale, tagFontSize, ctx, p, slotStyle);
    } else {
      drawSlotContents(dl, origin, ps, ps.slot, uiScale, tagFontSize, ctx, p, slotStyle);
    }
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
    if (!f.value.empty()) {
      drawText(dl, x0 + f.valueX, y0 + f.y,
               (f.tone == TooltipFieldTone::Accent) ? p.accentValueText : p.valueText, f.value);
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

} // namespace

TooltipPaintPalette resolveTooltipPaintPalette(bool isLight) noexcept {
  const auto pick = [isLight](ImU32 d, ImU32 l) noexcept { return isLight ? l : d; };
  return {
      pick(IM_COL32( 13,  14,  16, 255), IM_COL32(120, 122, 130, 255)),
      pick(IM_COL32( 24,  26,  30, 255), IM_COL32(235, 236, 240, 255)),
      pick(IM_COL32( 14,  15,  17, 255), IM_COL32(170, 172, 180, 255)),
      pick(IM_COL32( 48,  52,  60, 255), IM_COL32(255, 255, 255, 255)),
      pick(IM_COL32( 18,  20,  24, 255), IM_COL32(215, 216, 222, 255)),
      pick(IM_COL32( 14,  15,  17, 255), IM_COL32(160, 162, 170, 255)),
      pick(IM_COL32( 52,  56,  64, 255), IM_COL32(255, 255, 255, 255)),
      pick(IM_COL32( 14,  15,  17, 255), IM_COL32(170, 172, 180, 255)),
      pick(IM_COL32( 46,  50,  58, 255), IM_COL32(255, 255, 255, 255)),
      pick(IM_COL32(255, 255, 255, 255), IM_COL32( 20,  20,  24, 255)),
      pick(IM_COL32(160, 165, 175, 255), IM_COL32( 90,  95, 105, 255)),
      pick(IM_COL32(220, 220, 220, 255), IM_COL32( 30,  30,  30, 255)),
      pick(IM_COL32(220, 220, 220, 255), IM_COL32( 80,  80,  80, 255)),
      pick(IM_COL32(255, 215,   0, 255), IM_COL32( 50,  50,  50, 255)),
      pick(IM_COL32(255, 165,   0, 255), IM_COL32(180, 100,   0, 255)),
      pick(IM_COL32(200, 200, 200, 255), IM_COL32( 60,  60,  60, 255)),
      IM_COL32(0, 0, 0, 220),
      pick(IM_COL32(160, 165, 175, 255), IM_COL32( 90,  95, 105, 255)),
      pick(IM_COL32( 96, 196, 142, 255), IM_COL32( 32, 132,  76, 255)),
      pick(IM_COL32(240, 185,  64, 255), IM_COL32(180, 120,   0, 255)),
      pick(IM_COL32(186,  85, 211, 255), IM_COL32(120,  40, 160, 255)),
  };
}

ImU32 getTooltipAccentColor(TooltipCardAccent accent, bool isLightTheme) noexcept {
  return getDogEarColor(mapAccentToCategory(accent), isLightTheme);
}

TooltipTextMetrics queryTooltipTextMetricsImGui(float tileSize) {
  const TooltipFontSizes s = computeTooltipFontSizes(Typography::getBaseSize(), tileSize);
  if (ImGui::GetCurrentContext() == nullptr) return {s.title, s.body};
  TooltipTextMetrics m;
  { ScopedTooltipFont f(s.title); m.titleLineHeight = ImGui::GetTextLineHeight(); }
  { ScopedTooltipFont f(s.body);  m.smallLineHeight = ImGui::GetTextLineHeight(); }
  return m;
}

float measureTooltipTextImGui(TooltipTextRole role, std::string_view text, float tileSize) {
  if (text.empty()) return 0.0f;
  const float sz = resolveTooltipFontSize(role, computeTooltipFontSizes(Typography::getBaseSize(), tileSize));
  if (ImGui::GetCurrentContext() == nullptr) return static_cast<float>(text.size()) * sz * 0.55f;
  ScopedTooltipFont font(sz);
  return ImGui::CalcTextSize(text.data(), text.data() + text.size()).x;
}

void drawTooltipHeaderBadge(ImDrawList *dl, TooltipHeaderBadge badge, float x, float y, float size, float fontSize) {
  if (!dl || badge == TooltipHeaderBadge::None || size <= 4.0f) return;
  drawTileIndicator(dl, tooltipBadgeToIndicator(badge),
                    ImVec2(x, y), ImVec2(x + size, y + size), 1.0f, fontSize);
}

void renderTooltipLayout(ImDrawList *dl, const ImVec2 &origin, const TooltipCardData &card,
                         const TooltipCardLayout &layout, const TooltipPaintContext &ctx) {
  if (!dl || layout.width <= 4.0f || layout.height <= 4.0f) return;
  const TooltipPaintPalette p = resolveTooltipPaintPalette(ctx.isLightTheme);
  const ImU32 accentCol = getTooltipAccentColor(card.accent, ctx.isLightTheme);
  const float x0 = std::floor(origin.x), y0 = std::floor(origin.y);
  const float w = std::ceil(layout.width), h = std::ceil(layout.height);
  const ImVec2 snapOrigin(x0, y0);

  const Core::SlotStyle slotStyle = getActiveSlotStyle();
  const TooltipFontSizes fontSizes = computeTooltipFontSizes(Typography::getBaseSize(), layout.scale.tileSize);
  drawCardChrome(dl, x0, y0, w, h, accentCol, p);
  renderHeaderVisual(dl, snapOrigin, card, layout.headerSlot, fontSizes.tag, ctx, p, slotStyle);

  const float headerClipBottom = std::min(y0 + h - 3.0f, y0 + layout.dividerY);
  {
    ScopedTooltipFont titleFont(fontSizes.title);
    ScopedDrawClipRect clip(dl, {x0 + 3.0f, y0 + 3.0f}, {x0 + w - 3.0f, headerClipBottom});
    drawText(dl, x0 + layout.titleX, y0 + layout.titleY, p.titleText, card.title);
  }

  ScopedTooltipFont bodyFont(fontSizes.body);
  if (!card.subtitle.empty()) {
    ScopedDrawClipRect clip(dl, {x0 + 3.0f, y0 + 3.0f}, {x0 + w - 3.0f, headerClipBottom});
    drawText(dl, x0 + layout.titleX, y0 + layout.subtitleY, p.subtitleText, card.subtitle);
  }

  const bool hasBody = layout.leftFieldsHeader.has_value() || !layout.leftFields.empty() ||
                       !layout.attributeGroups.empty() || !layout.rightSections.empty();
  if (hasBody || !layout.footerLines.empty()) {
    drawHorizontalGroove(dl, x0 + layout.padding, y0 + layout.dividerY, w - layout.padding * 2.0f, p);
  }

  renderLeftColumn(dl, x0, y0, w, h, card.twoColumn, layout, p);

  if (card.twoColumn) {
    if (layout.colDividerBottom > layout.colDividerTop) {
      drawVerticalGroove(dl, x0 + layout.colDividerX, y0 + layout.colDividerTop,
                         y0 + layout.colDividerBottom, p);
    }
    const float uiScale = std::max(0.5f, layout.scale.uiScale);
    for (const TooltipPositionedSection &sec : layout.rightSections) {
      renderRightSection(dl, snapOrigin, sec, uiScale, fontSizes.tag, ctx, p, slotStyle);
    }
  }

  if (layout.footerDividerY.has_value()) {
    drawHorizontalGroove(dl, x0 + layout.padding, y0 + *layout.footerDividerY,
                         w - layout.padding * 2.0f, p);
  }
  if (!layout.footerLines.empty()) {
    ScopedDrawClipRect clip(dl, {x0 + 3.0f, y0 + 3.0f}, {x0 + w - 3.0f, y0 + h - 3.0f});
    for (const TooltipPositionedLabel &line : layout.footerLines) {
      drawText(dl, x0 + line.x, y0 + line.y, p.subtitleText, line.text);
    }
  }
}

} // namespace MapEditor::UI
