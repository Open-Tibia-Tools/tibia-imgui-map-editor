#include "UI/Widgets/PaletteEntityCard.h"

#include "UI/Core/SlotChrome.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Widgets/TileIndicatorPainter.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace MapEditor::UI {
namespace {

constexpr std::string_view kEllipsis = "...";
constexpr std::string_view kSubSep = " | ";
constexpr float kChevronColW = 16.0f;

float textWidth(std::string_view sv) {
  return sv.empty() ? 0.0f
                    : ImGui::CalcTextSize(sv.data(), sv.data() + sv.size()).x;
}

std::string_view clipText(std::string_view text, float maxWidth, char *buf,
                          size_t bufCap) {
  if (text.empty() || bufCap == 0 || maxWidth <= 0.0f) {
    return {};
  }
  if (textWidth(text) <= maxWidth) {
    return text;
  }
  const float ellW = textWidth(kEllipsis);
  if (ellW >= maxWidth || bufCap <= kEllipsis.size() + 1) {
    return kEllipsis;
  }
  const size_t maxKeep =
      std::min(text.size(), bufCap - kEllipsis.size() - 1);
  size_t lo = 0;
  size_t hi = maxKeep;
  while (lo < hi) {
    const size_t mid = lo + (hi - lo + 1) / 2;
    if (textWidth(text.substr(0, mid)) + ellW <= maxWidth) {
      lo = mid;
    } else {
      hi = mid - 1;
    }
  }
  if (lo > 0) {
    std::memcpy(buf, text.data(), lo);
  }
  std::memcpy(buf + lo, kEllipsis.data(), kEllipsis.size());
  buf[lo + kEllipsis.size()] = '\0';
  return std::string_view(buf, lo + kEllipsis.size());
}

void drawChevron(ImDrawList *dl, float cx, float cy, bool expanded, ImU32 col) {
  if (expanded) {
    dl->AddTriangleFilled({cx - 3.5f, cy - 2.0f}, {cx + 3.5f, cy - 2.0f},
                          {cx, cy + 3.0f}, col);
  } else {
    dl->AddTriangleFilled({cx - 2.0f, cy - 3.5f}, {cx + 3.0f, cy},
                          {cx - 2.0f, cy + 3.5f}, col);
  }
}

} // namespace

float paletteEntityCardHeight() {
  if (ImGui::GetCurrentContext() == nullptr) {
    return kPaletteEntityCardMinHeight;
  }
  const float bodyH = ImGui::GetTextLineHeight();
  Typography::ScopedFont smallFont(Typography::Role::Small);
  const float smallH = ImGui::GetTextLineHeight();
  return std::max(kPaletteEntityCardMinHeight,
                  std::ceil(bodyH + smallH + 14.0f));
}

PaletteEntityChevronRect
paletteEntityCardChevronRect(ImVec2 cardMin, ImVec2 cardMax,
                             float indentPx) noexcept {
  const float x0 = std::floor(cardMin.x + std::max(0.0f, indentPx));
  const float y0 = std::floor(cardMin.y);
  const float y1 = std::floor(cardMax.y);
  return PaletteEntityChevronRect{.minPos = {x0 + 2.0f, y0},
                                  .maxPos = {x0 + 2.0f + kChevronColW, y1}};
}

void drawPaletteEntityCard(ImDrawList *dl, const PaletteEntityCardSpec &spec,
                           const PaletteSlotColors &colors) {
  if (!dl) {
    return;
  }
  const float x0 = std::floor(spec.minPos.x + std::max(0.0f, spec.indentPx));
  const float y0 = std::floor(spec.minPos.y);
  const float x1 = std::floor(spec.maxPos.x);
  const float y1 = std::floor(spec.maxPos.y);
  const float cardH = y1 - y0;
  if (x1 <= x0 + 8.0f || cardH <= 8.0f) {
    return;
  }

  drawSpriteSlotChrome(dl, {x0, y0}, {x1, y1},
                       {.selected = spec.selected, .hovered = spec.hovered},
                       &colors);

  float cursorX = x0 + 6.0f;
  float rightX = x1 - 8.0f;

  if (spec.showChevron) {
    const float cx = std::floor(x0 + 2.0f + kChevronColW * 0.5f);
    const float cy = std::floor(y0 + cardH * 0.5f);
    drawChevron(dl, cx, cy, spec.expanded, colors.textMuted);
    cursorX = x0 + 2.0f + kChevronColW + 2.0f;
  }

  if (!spec.indexText.empty()) {
    Typography::ScopedFont smallFont(Typography::Role::Small);
    const float idxW = std::max(24.0f, textWidth(spec.indexText) + 4.0f);
    const float idxY =
        std::floor(y0 + (cardH - ImGui::GetTextLineHeight()) * 0.5f);
    dl->AddText({cursorX, idxY}, colors.textMuted, spec.indexText.data(),
                spec.indexText.data() + spec.indexText.size());
    cursorX += idxW + 2.0f;
  }

  constexpr float kIconSz = 32.0f;
  const float iconY = std::floor(y0 + (cardH - kIconSz) * 0.5f);
  const ImVec2 iconMin(cursorX, iconY);
  const ImVec2 iconMax(cursorX + kIconSz, iconY + kIconSz);

  if (spec.useCustomBadge) {
    drawCustomTileIndicator(dl, iconMin, iconMax, spec.customR, spec.customG,
                            spec.customB, spec.customFullLabel,
                            spec.customShortLabel);
  } else if (spec.indicator != Core::TileIndicatorType::None) {
    drawTileIndicator(dl, spec.indicator, iconMin, iconMax);
  } else if (spec.swatchColor.has_value()) {
    const float swR = activeSlotRounding(2.0f, colors.style);
    const ImU32 swBorder = (colors.style == Core::SlotStyle::Rounded)
                               ? colors.roundedBorderNormal
                               : colors.outerShadow;
    dl->AddRectFilled(iconMin, iconMax, *spec.swatchColor, swR);
    dl->AddRect(iconMin, iconMax, swBorder, swR);
  } else {
    dl->AddRectFilled(iconMin, iconMax, colors.missingSpriteWell,
                      activeSlotRounding(2.0f, colors.style));
  }

  const float divX = iconMax.x + 4.0f;
  if (divX + 2.0f < rightX) {
    drawSlotDividerVertical(dl, divX, y0 + 3.0f, y1 - 3.0f, colors);
    cursorX = divX + 8.0f;
  } else {
    cursorX = iconMax.x + 6.0f;
  }

  if (!spec.rightBadge.empty()) {
    Typography::ScopedFont smallFont(Typography::Role::Small);
    const float badgeW = textWidth(spec.rightBadge);
    if (rightX - cursorX > badgeW + 24.0f) {
      const float bx = std::floor(rightX - badgeW);
      const float by =
          std::floor(y0 + (cardH - ImGui::GetTextLineHeight()) * 0.5f);
      const ImU32 badgeCol =
          spec.rightBadgeAccent
              ? ImGui::ColorConvertFloat4ToU32(SemanticColors::InfoText())
              : colors.textMuted;
      dl->AddText({bx, by}, badgeCol, spec.rightBadge.data(),
                  spec.rightBadge.data() + spec.rightBadge.size());
      rightX = bx - 8.0f;
    }
  }

  const float textMaxW = rightX - cursorX;
  if (textMaxW <= 4.0f) {
    return;
  }

  float bodyLineH = 14.0f;
  float smallLineH = 12.0f;
  if (ImGui::GetCurrentContext() != nullptr) {
    bodyLineH = ImGui::GetTextLineHeight();
    Typography::ScopedFont smallFont(Typography::Role::Small);
    smallLineH = ImGui::GetTextLineHeight();
  }

  const bool hasSubtitle = !spec.subtitle.empty() || !spec.subtitleSecond.empty();
  const bool hasTitle = !spec.title.empty();
  const float totalTextH =
      (hasTitle && hasSubtitle) ? (bodyLineH + smallLineH + 2.0f)
      : hasSubtitle             ? smallLineH
                                : bodyLineH;
  const float topY = std::floor(y0 + (cardH - totalTextH) * 0.5f);

  dl->PushClipRect({cursorX, y0 + 1.0f}, {rightX, y1 - 1.0f}, true);
  if (hasTitle) {
    Typography::ScopedFont bodyFont(Typography::Role::Body);
    std::array<char, 256> titleBuf{};
    const std::string_view fittedTitle =
        clipText(spec.title, textMaxW, titleBuf.data(), titleBuf.size());
    if (!fittedTitle.empty()) {
      dl->AddText({std::floor(cursorX), topY}, colors.textPrimary,
                  fittedTitle.data(), fittedTitle.data() + fittedTitle.size());
    }
  }
  if (hasSubtitle) {
    Typography::ScopedFont smallFont(Typography::Role::Small);
    float subX = std::floor(cursorX);
    const float subY = hasTitle ? (topY + bodyLineH + 2.0f) : topY;
    const ImU32 firstCol =
        (spec.subtitleColor != 0) ? spec.subtitleColor : colors.textMuted;
    const ImU32 secondCol = (spec.subtitleSecondColor != 0)
                                ? spec.subtitleSecondColor
                                : colors.textMuted;

    if (!spec.subtitle.empty() && spec.subtitleSecond.empty()) {
      std::array<char, 256> subBuf{};
      const std::string_view fitted =
          clipText(spec.subtitle, textMaxW, subBuf.data(), subBuf.size());
      if (!fitted.empty()) {
        dl->AddText({subX, subY}, firstCol, fitted.data(),
                    fitted.data() + fitted.size());
      }
    } else {
      if (!spec.subtitle.empty()) {
        dl->AddText({subX, subY}, firstCol, spec.subtitle.data(),
                    spec.subtitle.data() + spec.subtitle.size());
        subX += textWidth(spec.subtitle);
      }
      if (!spec.subtitle.empty() && !spec.subtitleSecond.empty() &&
          subX < rightX) {
        dl->AddText({subX, subY}, colors.textMuted, kSubSep.data(),
                    kSubSep.data() + kSubSep.size());
        subX += textWidth(kSubSep);
      }
      if (!spec.subtitleSecond.empty() && subX < rightX) {
        std::array<char, 256> subBuf{};
        const std::string_view fitted2 = clipText(
            spec.subtitleSecond, rightX - subX, subBuf.data(), subBuf.size());
        if (!fitted2.empty()) {
          dl->AddText({subX, subY}, secondCol, fitted2.data(),
                      fitted2.data() + fitted2.size());
        }
      }
    }
  }
  dl->PopClipRect();
}

} // namespace MapEditor::UI
