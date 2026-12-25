#include "UI/Widgets/PaletteSlotRenderer.h"

#include "Rendering/Core/Texture.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/BrushPreviewResolver.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Widgets/TileIndicatorPainter.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <imgui.h>

namespace MapEditor::UI {
namespace {

namespace SC = SemanticColors;
constexpr std::string_view kAsciiEllipsis = "...";

size_t utf8PrevBoundary(std::string_view s, size_t idx) noexcept {
  if (idx >= s.size()) return s.size();
  while (idx > 0 && (static_cast<unsigned char>(s[idx]) & 0xC0u) == 0x80u) --idx;
  return idx;
}

size_t utf8NextBoundary(std::string_view s, size_t idx) noexcept {
  while (idx < s.size() && (static_cast<unsigned char>(s[idx]) & 0xC0u) == 0x80u) ++idx;
  return std::min(idx, s.size());
}

size_t firstUtf8CodePointLen(std::string_view s) noexcept {
  if (s.empty()) return 0;
  return utf8NextBoundary(s, 1);
}

float calcTextWidth(std::string_view sv) {
  return sv.empty() ? 0.0f : ImGui::CalcTextSize(sv.data(), sv.data() + sv.size()).x;
}

size_t longestFittingUtf8Prefix(std::string_view text, float maxWidth,
                                 size_t minLen, size_t maxLen) {
  size_t lo = std::min(minLen, maxLen);
  size_t hi = std::min(maxLen, text.size());
  while (lo < hi) {
    const size_t mid = lo + (hi - lo + 1) / 2;
    size_t safeLen = std::max(minLen, utf8PrevBoundary(text, mid));
    if (safeLen == lo) {
      safeLen = utf8NextBoundary(text, mid);
      if (safeLen > hi) break;
      if (calcTextWidth(text.substr(0, safeLen)) <= maxWidth) lo = safeLen;
      else break;
      continue;
    }
    if (calcTextWidth(text.substr(0, safeLen)) <= maxWidth) {
      lo = safeLen;
    } else {
      hi = (safeLen > minLen) ? (safeLen - 1) : minLen;
    }
  }
  return std::max(minLen, utf8PrevBoundary(text, lo));
}

// UTF-8 safe ASCII "..." ellipsization into a stack buffer (zero heap allocs).
std::string_view ellipsizeToBuffer(std::string_view text, float maxWidth,
                                   char *buf, size_t bufCap) {
  if (text.empty() || bufCap == 0) return {};
  if (maxWidth <= 0.0f) return (bufCap > kAsciiEllipsis.size()) ? kAsciiEllipsis : std::string_view{};
  if (calcTextWidth(text) <= maxWidth) return text;
  const float ellipsisW = calcTextWidth(kAsciiEllipsis);
  if (ellipsisW >= maxWidth || bufCap <= kAsciiEllipsis.size() + 1) return kAsciiEllipsis;

  const size_t maxPrefix = std::min(text.size(), bufCap - kAsciiEllipsis.size() - 1);
  const size_t keep = longestFittingUtf8Prefix(text, maxWidth - ellipsisW, 0, maxPrefix);
  if (keep > 0) std::memcpy(buf, text.data(), keep);
  std::memcpy(buf + keep, kAsciiEllipsis.data(), kAsciiEllipsis.size());
  const size_t total = keep + kAsciiEllipsis.size();
  buf[total] = '\0';
  return std::string_view(buf, total);
}

void drawPixelSnappedFrame(ImDrawList *dl, float x0, float y0, float x1,
                           float y1, float thickness, ImU32 color) {
  const float t = std::max(1.0f, std::round(thickness));
  dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y0 + t), color, 0.0f);
  dl->AddRectFilled(ImVec2(x0, y1 - t), ImVec2(x1, y1), color, 0.0f);
  dl->AddRectFilled(ImVec2(x0, y0 + t), ImVec2(x0 + t, y1 - t), color, 0.0f);
  dl->AddRectFilled(ImVec2(x1 - t, y0 + t), ImVec2(x1, y1 - t), color, 0.0f);
}

ImU32 computePulseBorderColor(bool isLightTheme, float pulseAlpha) noexcept {
  const float t = std::clamp(pulseAlpha, 0.0f, 1.0f);
  if (isLightTheme) {
    return IM_COL32(static_cast<int>(std::round(24.0f + 16.0f * t)),
                    static_cast<int>(std::round(135.0f + 60.0f * t)),
                    static_cast<int>(std::round(50.0f + 25.0f * t)), 255);
  }
  return IM_COL32(static_cast<int>(std::round(35.0f * (1.0f - t) + 55.0f * t)),
                  static_cast<int>(std::round(160.0f + 95.0f * t)),
                  static_cast<int>(std::round(65.0f + 45.0f * t)), 255);
}

struct SplitLabelResult {
  std::string_view line1;
  std::string_view line2;
};

SplitLabelResult splitLabelIntoTwoLines(std::string_view text, float maxWidth,
                                        char *buf1, size_t cap1, char *buf2,
                                        size_t cap2) {
  if (text.empty()) return {};
  if (calcTextWidth(text) <= maxWidth) return {text, {}};

  std::string_view raw1, raw2;
  if (const size_t dashPos = text.find(" - ");
      dashPos != std::string_view::npos && dashPos > 0) {
    if (calcTextWidth(text.substr(0, dashPos)) <= maxWidth) {
      raw1 = text.substr(0, dashPos);
      raw2 = text.substr(dashPos + 3);
    }
  }
  if (raw1.empty()) {
    size_t bestSplit = std::string_view::npos;
    for (size_t i = 1; i < text.size(); ++i) {
      if (text[i] != ' ' && text[i] != '-') continue;
      if (calcTextWidth(text.substr(0, text[i] == '-' ? i + 1 : i)) <= maxWidth) bestSplit = i;
      else break;
    }
    if (bestSplit != std::string_view::npos) {
      raw1 = text.substr(0, text[bestSplit] == '-' ? bestSplit + 1 : bestSplit);
      raw2 = text.substr(bestSplit + 1);
    } else {
      const size_t minCp = firstUtf8CodePointLen(text);
      const size_t cut = longestFittingUtf8Prefix(text, maxWidth, minCp, text.size());
      raw1 = text.substr(0, cut);
      raw2 = text.substr(cut);
    }
  }

  auto isSep = [](char c) { return c == ' ' || c == '-' || c == '\t'; };
  while (!raw1.empty() && isSep(raw1.back())) raw1.remove_suffix(1);
  while (!raw2.empty() && isSep(raw2.front())) raw2.remove_prefix(1);
  while (!raw2.empty() && isSep(raw2.back())) raw2.remove_suffix(1);

  SplitLabelResult out;
  out.line1 = ellipsizeToBuffer(raw1, maxWidth, buf1, cap1);
  if (!raw2.empty()) out.line2 = ellipsizeToBuffer(raw2, maxWidth, buf2, cap2);
  return out;
}

void drawGridCellLabel(ImDrawList *dl, float x0, float x1, float y1,
                       float labelTop, std::string_view label,
                       const PaletteSlotColors &colors) {
  if (label.empty() || y1 <= labelTop + 4.0f) return;

  Typography::ScopedFont smallFont(Typography::Role::Small);
  const float cellW = x1 - x0;
  const float labelH = y1 - labelTop;
  const float lineH = ImGui::GetTextLineHeight();
  const float centerX = x0 + cellW * 0.5f;

  char buf1[128], buf2[128];
  const SplitLabelResult lines = splitLabelIntoTwoLines(
      label, std::max(8.0f, cellW - 4.0f), buf1, sizeof(buf1), buf2, sizeof(buf2));
  if (lines.line1.empty()) return;

  dl->PushClipRect(ImVec2(x0 + 2.0f, labelTop + 1.0f), ImVec2(x1 - 2.0f, y1 - 1.0f), true);
  if (lines.line2.empty()) {
    const float w1 = calcTextWidth(lines.line1);
    dl->AddText(ImVec2(std::floor(centerX - w1 * 0.5f),
                       std::floor(labelTop + (labelH - lineH) * 0.5f)),
                colors.textPrimary, lines.line1.data(), lines.line1.data() + lines.line1.size());
  } else {
    constexpr float kLineGap = 1.0f;
    const float startY = labelTop + std::max(1.0f, (labelH - (lineH * 2.0f + kLineGap)) * 0.5f);
    const float w1 = calcTextWidth(lines.line1);
    const float w2 = calcTextWidth(lines.line2);
    dl->AddText(ImVec2(std::floor(centerX - w1 * 0.5f), std::floor(startY)),
                colors.textPrimary, lines.line1.data(), lines.line1.data() + lines.line1.size());
    dl->AddText(ImVec2(std::floor(centerX - w2 * 0.5f), std::floor(startY + lineH + kLineGap)),
                colors.textPrimary, lines.line2.data(), lines.line2.data() + lines.line2.size());
  }
  dl->PopClipRect();
}

void drawSlotIconAndBadges(ImDrawList *dl, ImVec2 iconMin, ImVec2 iconMax,
                           const Utils::ResolvedBrushPreview *preview,
                           Core::TileIndicatorType indicator,
                           PaletteDogEarCategory category, bool showDogEar,
                           bool showDecay, const PaletteSlotColors &colors) {
  if (indicator != Core::TileIndicatorType::None) {
    drawTileIndicator(dl, indicator, iconMin, iconMax);
  } else if (preview) {
    drawSlotSprite(dl, iconMin, iconMax, *preview, colors);
  } else {
    dl->AddRectFilled(iconMin, iconMax, colors.missingSpriteWell, 0.0f);
  }
  if (showDogEar) drawDogEarBadge(dl, iconMin, iconMax, category, colors.isLightTheme);
  if (showDecay) drawDecayBadge(dl, iconMin, iconMax, colors);
}

} // namespace

PaletteSlotColors resolvePaletteSlotColors() {
  return resolvePaletteSlotColors(SC::IsLightTheme());
}

PaletteSlotColors resolvePaletteSlotColors(bool isLightTheme) {
  PaletteSlotColors c;
  c.isLightTheme = isLightTheme;
  c.selectionBorder = IM_COL32(0, 120, 215, 255); // #0078D7
  c.textPrimary = ImGui::ColorConvertFloat4ToU32(SC::TextPrimary());
  c.textMuted = ImGui::ColorConvertFloat4ToU32(SC::TextDim());

  if (isLightTheme) {
    c.outerShadow = IM_COL32(180, 184, 192, 255);   // #B4B8C0
    c.outerLip = IM_COL32(255, 255, 255, 255);      // #FFFFFF
    c.wellNormal = IM_COL32(242, 244, 248, 255);    // #F2F4F8
    c.wellHover = IM_COL32(255, 255, 255, 255);     // #FFFFFF
    c.wellSelected = IM_COL32(228, 240, 252, 255);  // #E4F0FC
    c.dividerShadow = IM_COL32(205, 210, 218, 255); // #CDD2DA
    c.dividerLip = IM_COL32(255, 255, 255, 255);    // #FFFFFF
    c.missingSpriteWell = IM_COL32(218, 221, 228, 255);
    c.decayBadgeBg = IM_COL32(215, 216, 222, 220);
    c.decayBadgeFg = IM_COL32(180, 120, 0, 255);    // #B47800
    c.decayBadgeBorder = IM_COL32(180, 120, 0, 220);
  } else {
    c.outerShadow = IM_COL32(14, 15, 17, 255);      // #0E0F11
    c.outerLip = IM_COL32(52, 56, 64, 255);         // #343840
    c.wellNormal = IM_COL32(22, 24, 27, 255);       // #16181B
    c.wellHover = IM_COL32(34, 37, 43, 255);        // #22252B
    c.wellSelected = IM_COL32(26, 36, 48, 255);     // #1A2430
    c.dividerShadow = IM_COL32(14, 15, 17, 255);    // #0E0F11
    c.dividerLip = IM_COL32(46, 50, 58, 255);       // #2E323A
    c.missingSpriteWell = IM_COL32(42, 45, 50, 255);
    c.decayBadgeBg = IM_COL32(18, 20, 24, 220);
    c.decayBadgeFg = IM_COL32(240, 185, 64, 255);   // #F0B940
    c.decayBadgeBorder = IM_COL32(240, 185, 64, 220);
  }
  return c;
}

ImU32 getDogEarColor(PaletteDogEarCategory category, bool isLightTheme) noexcept {
  switch (category) {
  case PaletteDogEarCategory::Ground:
    return isLightTheme ? IM_COL32(30, 155, 40, 255) : IM_COL32(85, 230, 85, 255);
  case PaletteDogEarCategory::WallDecoration:
    return isLightTheme ? IM_COL32(30, 125, 235, 255) : IM_COL32(95, 175, 255, 255);
  case PaletteDogEarCategory::Wall:
    return isLightTheme ? IM_COL32(110, 115, 165, 255) : IM_COL32(180, 185, 230, 255);
  case PaletteDogEarCategory::Door:
    return isLightTheme ? IM_COL32(215, 100, 10, 255) : IM_COL32(255, 175, 55, 255);
  case PaletteDogEarCategory::Doodad:
    return isLightTheme ? IM_COL32(185, 125, 0, 255) : IM_COL32(255, 225, 45, 255);
  case PaletteDogEarCategory::Table:
    return isLightTheme ? IM_COL32(165, 95, 30, 255) : IM_COL32(225, 145, 70, 255);
  case PaletteDogEarCategory::Carpet:
    return isLightTheme ? IM_COL32(175, 40, 195, 255) : IM_COL32(225, 90, 235, 255);
  case PaletteDogEarCategory::Border:
    return isLightTheme ? IM_COL32(0, 145, 165, 255) : IM_COL32(65, 215, 230, 255);
  case PaletteDogEarCategory::DefaultRaw:
  default:
    return isLightTheme ? IM_COL32(120, 125, 135, 255) : IM_COL32(150, 155, 165, 255);
  }
}

ImVec4 getDogEarColorVec4(PaletteDogEarCategory category,
                          bool isLightTheme) noexcept {
  return ImGui::ColorConvertU32ToFloat4(getDogEarColor(category, isLightTheme));
}

float paletteGridLabelHeight() {
  if (ImGui::GetCurrentContext() == nullptr) return kPaletteSlotLabelHeight;
  Typography::ScopedFont smallFont(Typography::Role::Small);
  return std::max(kPaletteSlotLabelHeight,
                  std::ceil(ImGui::GetTextLineHeight() * 2.0f + 4.0f));
}

float paletteGridCellWidth(float iconSize) noexcept {
  return std::round(iconSize) + 2.0f * kPaletteSlotIconInset;
}

float paletteGridCellHeight(float iconSize, bool showLabels) {
  return paletteGridCellWidth(iconSize) +
         (showLabels ? paletteGridLabelHeight() : 0.0f);
}

float paletteListRowHeight() {
  if (ImGui::GetCurrentContext() == nullptr) return kPaletteListRowMinHeight;
  return std::max(kPaletteListRowMinHeight, std::ceil(ImGui::GetFrameHeight() + 8.0f));
}

void drawSunkenSlotChrome(ImDrawList *dl, ImVec2 minPos, ImVec2 maxPos,
                          bool selected, bool hovered,
                          const PaletteSlotColors &colors, float dividerY,
                          float pulseAlpha) {
  if (!dl) return;
  const float x0 = std::floor(minPos.x), y0 = std::floor(minPos.y);
  const float x1 = std::floor(maxPos.x), y1 = std::floor(maxPos.y);
  if (x1 <= x0 + 2.0f || y1 <= y0 + 2.0f) return;

  const ImU32 wellBg =
      selected ? colors.wellSelected : (hovered ? colors.wellHover : colors.wellNormal);
  dl->AddRectFilled(ImVec2(x0 + 1.0f, y0 + 1.0f), ImVec2(x1 - 1.0f, y1 - 1.0f), wellBg, 0.0f);

  // Pixel-snapped 1px Tibia-client outer sunken groove (top/left shadow, bottom/right lip).
  dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y0 + 1.0f), colors.outerShadow, 0.0f);
  dl->AddRectFilled(ImVec2(x0, y0 + 1.0f), ImVec2(x0 + 1.0f, y1), colors.outerShadow, 0.0f);
  dl->AddRectFilled(ImVec2(x0 + 1.0f, y1 - 1.0f), ImVec2(x1, y1), colors.outerLip, 0.0f);
  dl->AddRectFilled(ImVec2(x1 - 1.0f, y0 + 1.0f), ImVec2(x1, y1 - 1.0f), colors.outerLip, 0.0f);

  if (dividerY > y0 + 2.0f && dividerY < y1 - 2.0f) {
    const float dy = std::floor(dividerY);
    dl->AddRectFilled(ImVec2(x0 + 1.0f, dy - 1.0f), ImVec2(x1 - 1.0f, dy), colors.dividerShadow, 0.0f);
    dl->AddRectFilled(ImVec2(x0 + 1.0f, dy), ImVec2(x1 - 1.0f, dy + 1.0f), colors.dividerLip, 0.0f);
  }

  if (pulseAlpha > 0.001f) {
    drawPixelSnappedFrame(dl, x0, y0, x1, y1, 2.0f,
                          computePulseBorderColor(colors.isLightTheme, pulseAlpha));
  } else if (selected) {
    drawPixelSnappedFrame(dl, x0, y0, x1, y1, 2.0f, colors.selectionBorder);
  }
}

void drawSlotSprite(ImDrawList *dl, ImVec2 iconMin, ImVec2 iconMax,
                    const Utils::ResolvedBrushPreview &preview,
                    const PaletteSlotColors &colors) {
  if (!dl) return;
  const ImVec2 pMin(std::floor(iconMin.x), std::floor(iconMin.y));
  const ImVec2 pMax(std::floor(iconMax.x), std::floor(iconMax.y));
  if (pMax.x <= pMin.x || pMax.y <= pMin.y) return;

  if (preview.texture && preview.texture->isValid()) {
    const Utils::FittedRect fit = Utils::FitSpriteInSlot(
        pMin, pMax,
        static_cast<float>(std::max<uint32_t>(1u, preview.texture->getWidth())),
        static_cast<float>(std::max<uint32_t>(1u, preview.texture->getHeight())));
    dl->AddImage(
        reinterpret_cast<void *>(static_cast<uintptr_t>(preview.texture->id())),
        ImVec2(fit.min_x, fit.min_y), ImVec2(fit.max_x, fit.max_y),
        ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), IM_COL32_WHITE);
    return;
  }

  dl->AddRectFilled(pMin, pMax, colors.missingSpriteWell, 0.0f);
  const std::string_view rawFallback =
      preview.fallbackLabel.empty() ? std::string_view("?")
                                    : std::string_view(preview.fallbackLabel);

  Typography::ScopedFont smallFont(Typography::Role::Small);
  char fallbackBuf[64];
  const std::string_view fitted = ellipsizeToBuffer(
      rawFallback, std::max(4.0f, (pMax.x - pMin.x) - 4.0f), fallbackBuf, sizeof(fallbackBuf));
  if (fitted.empty()) return;

  const ImVec2 textSz = ImGui::CalcTextSize(fitted.data(), fitted.data() + fitted.size());
  const ImVec2 textPos(std::floor(pMin.x + ((pMax.x - pMin.x) - textSz.x) * 0.5f),
                       std::floor(pMin.y + ((pMax.y - pMin.y) - textSz.y) * 0.5f));
  dl->PushClipRect(pMin, pMax, true);
  dl->AddText(textPos, colors.textPrimary, fitted.data(), fitted.data() + fitted.size());
  dl->PopClipRect();
}

void drawDogEarBadge(ImDrawList *dl, ImVec2 iconMin, ImVec2 iconMax,
                     PaletteDogEarCategory category, bool isLightTheme) {
  if (!dl) return;
  const float x0 = std::floor(iconMin.x);
  const float tri = dogEarTriangleSize(std::max(1.0f, std::floor(iconMax.x) - x0));
  const float bx = x0 + 1.0f;
  const float by = std::floor(iconMax.y) - 1.0f;
  dl->AddTriangleFilled(ImVec2(bx, by), ImVec2(bx, by - tri),
                        ImVec2(bx + tri, by), getDogEarColor(category, isLightTheme));
}

void drawDecayBadge(ImDrawList *dl, ImVec2 iconMin, ImVec2 iconMax,
                    const PaletteSlotColors &colors) {
  if (!dl) return;
  const float x0 = std::floor(iconMin.x), y0 = std::floor(iconMin.y);
  const float scale = std::clamp(std::max(1.0f, std::floor(iconMax.x) - x0) / 32.0f, 1.0f, 2.5f);
  const float radius = std::round(12.0f * scale) * 0.5f;
  const float cx = x0 + 1.0f + radius;
  const float cy = y0 + 1.0f + radius;

  dl->AddCircleFilled(ImVec2(cx, cy), radius, colors.decayBadgeBg, 16);
  dl->AddCircle(ImVec2(cx, cy), radius, colors.decayBadgeBorder, 16, std::max(1.0f, 0.9f * scale));

  // Two convex triangles meeting at (cx, cy) + top/bottom horizontal caps.
  const float hw = radius * 0.44f, hh = radius * 0.50f;
  const float capThickness = std::max(1.0f, 1.0f * scale);
  dl->AddLine(ImVec2(cx - hw, cy - hh), ImVec2(cx + hw, cy - hh), colors.decayBadgeFg, capThickness);
  dl->AddLine(ImVec2(cx - hw, cy + hh), ImVec2(cx + hw, cy + hh), colors.decayBadgeFg, capThickness);

  const float triW = hw * 0.85f;
  dl->AddTriangleFilled(ImVec2(cx - triW, cy - hh), ImVec2(cx + triW, cy - hh),
                        ImVec2(cx, cy), colors.decayBadgeFg);
  dl->AddTriangleFilled(ImVec2(cx, cy), ImVec2(cx + triW, cy + hh),
                        ImVec2(cx - triW, cy + hh), colors.decayBadgeFg);
}

void renderGridSlot(ImDrawList *dl, const PaletteGridSlotRenderSpec &spec,
                    const PaletteSlotColors &colors) {
  if (!dl) return;
  const float x0 = std::floor(spec.cellMin.x), y0 = std::floor(spec.cellMin.y);
  const float x1 = std::floor(spec.cellMax.x), y1 = std::floor(spec.cellMax.y);
  const float iconSz = std::round(spec.iconSize);
  const float dividerY =
      spec.showLabels ? (y0 + iconSz + 2.0f * kPaletteSlotIconInset) : -1.0f;

  drawSunkenSlotChrome(dl, ImVec2(x0, y0), ImVec2(x1, y1), spec.selected,
                       spec.hovered, colors, dividerY, spec.pulseAlpha);

  const float ix0 = std::floor(x0 + ((x1 - x0) - iconSz) * 0.5f);
  const float iy0 = y0 + kPaletteSlotIconInset;
  drawSlotIconAndBadges(dl, ImVec2(ix0, iy0), ImVec2(ix0 + iconSz, iy0 + iconSz),
                        spec.preview, spec.indicator, spec.dogEarCategory,
                        spec.showDogEar, spec.showDecayBadge, colors);
  if (spec.showLabels) drawGridCellLabel(dl, x0, x1, y1, dividerY, spec.label, colors);
}

void renderListRow(ImDrawList *dl, const PaletteListRowRenderSpec &spec,
                   const PaletteSlotColors &colors) {
  if (!dl) return;
  const float x0 = std::floor(spec.rowMin.x), y0 = std::floor(spec.rowMin.y);
  const float x1 = std::floor(spec.rowMax.x), y1 = std::floor(spec.rowMax.y);
  const float rowH = y1 - y0;
  if (x1 <= x0 + 4.0f || rowH <= 4.0f) return;

  drawSunkenSlotChrome(dl, ImVec2(x0, y0), ImVec2(x1, y1), spec.selected,
                       spec.hovered, colors, -1.0f, spec.pulseAlpha);

  const float ix0 = x0 + kPaletteSlotIconInset;
  const float iy0 = std::floor(y0 + std::max(kPaletteSlotIconInset, (rowH - kPaletteListIconSize) * 0.5f));
  const ImVec2 iconMin(ix0, iy0), iconMax(ix0 + kPaletteListIconSize, iy0 + kPaletteListIconSize);
  dl->AddRectFilled(iconMin, iconMax, colors.wellNormal, 0.0f);
  drawSlotIconAndBadges(dl, iconMin, iconMax, spec.preview, spec.indicator,
                        spec.dogEarCategory, spec.showDogEar,
                        spec.showDecayBadge, colors);

  const float divX = iconMax.x + 2.0f;
  if (divX + 2.0f < x1 - 2.0f) {
    dl->AddRectFilled(ImVec2(divX, y0 + 2.0f), ImVec2(divX + 1.0f, y1 - 2.0f), colors.dividerShadow, 0.0f);
    dl->AddRectFilled(ImVec2(divX + 1.0f, y0 + 2.0f), ImVec2(divX + 2.0f, y1 - 2.0f), colors.dividerLip, 0.0f);
  }

  const float textX = divX + 8.0f;
  float rightEdge = x1 - 8.0f;
  if (rightEdge <= textX + 4.0f) return;

  if (spec.serverId > 0) {
    std::array<char, 24> idBuf{};
    const auto idRes = std::format_to_n(
        idBuf.data(), idBuf.size() - 1, "#{}",
        static_cast<unsigned>(spec.serverId));
    const size_t idLen = static_cast<size_t>(idRes.out - idBuf.data());
    if (idLen > 0) {
      Typography::ScopedFont smallFont(Typography::Role::Small);
      const std::string_view idSv(idBuf.data(), idLen);
      const float idW = calcTextWidth(idSv);
      if (rightEdge - textX > idW + 32.0f) {
        const float idX = std::floor(rightEdge - idW);
        const float idY = std::floor(y0 + (rowH - ImGui::GetTextLineHeight()) * 0.5f);
        dl->AddText(ImVec2(idX, idY), colors.textMuted, idSv.data(), idSv.data() + idSv.size());
        rightEdge = idX - 8.0f;
      }
    }
  }

  const float nameMaxW = rightEdge - textX;
  if (nameMaxW <= 4.0f || spec.displayName.empty()) return;

  Typography::ScopedFont bodyFont(Typography::Role::Body);
  char nameBuf[256];
  const std::string_view fitted =
      ellipsizeToBuffer(spec.displayName, nameMaxW, nameBuf, sizeof(nameBuf));
  if (fitted.empty()) return;

  const float nameY = std::floor(y0 + (rowH - ImGui::GetTextLineHeight()) * 0.5f);
  dl->PushClipRect(ImVec2(textX, y0 + 1.0f), ImVec2(rightEdge, y1 - 1.0f), true);
  dl->AddText(ImVec2(std::floor(textX), nameY), colors.textPrimary, fitted.data(),
              fitted.data() + fitted.size());
  dl->PopClipRect();
}

} // namespace MapEditor::UI
