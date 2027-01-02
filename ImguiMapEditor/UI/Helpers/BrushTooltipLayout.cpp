#include "UI/Helpers/BrushTooltipLayout.h"

#include "Core/Tooltips/TooltipTextWrap.h"
#include "UI/Helpers/BrushTooltipModel.h"

#include <algorithm>
#include <cmath>
#include <ranges>
#include <span>
#include <utility>

namespace MapEditor::UI {
using namespace MapEditor::Core::Tooltips;
namespace {

[[nodiscard]] constexpr float safeFinite(float v, float fallback) noexcept {
  return std::isfinite(v) ? v : fallback;
}

struct LayoutMetrics {
  float s = 1.0f, tilePx = 32.0f, tileScale = 1.0f, textScale = 1.0f, k = 1.0f;
  float titleLineH = 15.0f, smallLineH = 13.0f;
  float pad = 10.0f, headerSlotSz = 34.0f, headerGap = 8.0f, headerDividerGap = 8.0f;
  float slotSz = 36.0f, slotGapX = 2.0f, slotGapY = 2.0f, colGap = 20.0f;
  float swatchSz = 10.0f, swatchGap = 5.0f, fieldColGap = 10.0f;
  float dotR = 2.5f, attrTextIndent = 12.0f;
  float sectionAdvance = 16.0f, fieldRowAdvance = 16.0f, attrRowAdvance = 15.0f;
};

[[nodiscard]] LayoutMetrics buildMetrics(float dpiScale, const TooltipLayoutOptions &opt,
                                         bool useCompactHeader) {
  LayoutMetrics m;
  m.s = std::max(0.5f, safeFinite(dpiScale, 1.0f));
  m.tilePx = std::clamp(safeFinite(opt.tileSize, 32.0f), 24.0f, 96.0f);
  m.tileScale = std::clamp(m.tilePx / 32.0f, 0.85f, 3.0f);
  m.textScale = m.s;
  m.k = m.s * m.tileScale;
  m.titleLineH = std::max(8.0f * m.textScale, safeFinite(opt.textMetrics.titleLineHeight, 15.0f * m.textScale));
  m.smallLineH = std::max(7.0f * m.textScale, safeFinite(opt.textMetrics.smallLineHeight, 13.0f * m.textScale));

  m.pad = (useCompactHeader ? 7.0f : 10.0f) * m.k;
  m.headerSlotSz = useCompactHeader ? (24.0f * m.s) : ((m.tilePx + 2.0f) * m.s);
  m.headerGap = (useCompactHeader ? 6.0f : 8.0f) * m.k;
  m.headerDividerGap = (useCompactHeader ? 5.0f : 8.0f) * m.k;
  m.slotSz = (m.tilePx + 4.0f) * m.s;
  m.slotGapX = 2.0f * m.k;
  m.slotGapY = 2.0f * m.k;
  m.colGap = 20.0f * m.k;
  m.swatchSz = std::round(10.0f * m.textScale);
  m.swatchGap = 5.0f * m.textScale;
  m.fieldColGap = 10.0f * m.textScale;
  m.dotR = 2.5f * m.textScale;
  m.attrTextIndent = 12.0f * m.textScale;
  m.sectionAdvance = std::max(16.0f * m.textScale, m.smallLineH + 3.0f * m.textScale);
  m.fieldRowAdvance = std::max(m.smallLineH + 3.0f * m.textScale, m.swatchSz + 4.0f * m.textScale);
  m.attrRowAdvance = std::max(14.5f * m.textScale, m.smallLineH + 2.0f * m.textScale);
  return m;
}

[[nodiscard]] float measureSafe(const TooltipMeasureTextFn &fn, const LayoutMetrics &m,
                                TooltipTextRole role, std::string_view text) {
  if (text.empty()) return 0.0f;
  if (fn) {
    const float w = fn(role, text);
    return std::isfinite(w) ? std::max(0.0f, w) : 0.0f;
  }
  const float lh = (role == TooltipTextRole::Title) ? m.titleLineH : m.smallLineH;
  return static_cast<float>(text.size()) * lh * 0.55f;
}

struct RightColumnBuilder {
  const LayoutMetrics &m;
  const TooltipMeasureTextFn &measureText;
  std::vector<TooltipPositionedSection> &out;
  float rightX = 0.0f, rightY = 0.0f, rightColW = 0.0f;
  bool hasPrevGrid = false;
  float prevGridTitleY = 0.0f, prevGridTopY = 0.0f, prevGridW = 0.0f, prevGridH = 0.0f;

  void appendGrid(std::string title, int cols, std::span<const TooltipTileSlot> slots,
                  std::span<const TooltipTileSlot> animatedFrames = {}) {
    if (cols <= 0 || slots.empty()) return;

    TooltipPositionedSection sec;
    sec.title = std::move(title);
    sec.titleX = rightX;
    sec.titleY = rightY;
    if (!animatedFrames.empty()) sec.animatedFrames.assign(animatedFrames.begin(), animatedFrames.end());
    rightY += m.sectionAdvance;

    const float titleW = measureSafe(measureText, m, TooltipTextRole::SectionTitle, sec.title);
    const int rows = (static_cast<int>(slots.size()) + cols - 1) / cols;
    const float gridTopY = rightY;
    const float gridW = static_cast<float>(cols) * m.slotSz +
                        static_cast<float>(std::max(0, cols - 1)) * m.slotGapX;
    const float gridH = static_cast<float>(rows) * m.slotSz +
                        static_cast<float>(std::max(0, rows - 1)) * m.slotGapY;

    sec.slots.reserve(slots.size());
    for (size_t i = 0; i < slots.size(); ++i) {
      if (slots[i].isEmpty()) continue;
      const float sx = rightX + static_cast<float>(static_cast<int>(i) % cols) * (m.slotSz + m.slotGapX);
      const float sy = gridTopY + static_cast<float>(static_cast<int>(i) / cols) * (m.slotSz + m.slotGapY);
      sec.slots.push_back({TooltipRectF{sx, sy, m.slotSz, m.slotSz}, slots[i], false, -1});
    }
    rightColW = std::max({rightColW, titleW, gridW});
    hasPrevGrid = true;
    prevGridTitleY = sec.titleY;
    prevGridTopY = gridTopY;
    prevGridW = gridW;
    prevGridH = gridH;
    rightY += gridH + 8.0f * m.k;
    out.push_back(std::move(sec));
  }

  void appendDockedSide(std::string title, std::span<const TooltipTileSlot> slots,
                        bool fitToPrevHeight) {
    if (slots.empty() || !hasPrevGrid) {
      appendGrid(std::move(title), 1, slots);
      return;
    }
    const float col4X = rightX + prevGridW + 6.0f * m.k;
    TooltipPositionedSection sec;
    sec.title = std::move(title);
    sec.titleX = col4X;
    sec.titleY = prevGridTitleY;
    const float titleW = measureSafe(measureText, m, TooltipTextRole::SectionTitle, sec.title);

    const float countF = static_cast<float>(slots.size());
    const float gap = fitToPrevHeight ? (2.0f * m.k) : m.slotGapY;
    const float gapsTotal = std::max(0.0f, countF - 1.0f) * gap;
    const float cellSz = fitToPrevHeight
                             ? std::max(12.0f * m.k, (prevGridH - gapsTotal) / countF)
                             : m.slotSz;

    for (size_t i = 0; i < slots.size(); ++i) {
      if (slots[i].isEmpty()) continue;
      const float sy = prevGridTopY + static_cast<float>(i) * (cellSz + gap);
      sec.slots.push_back({TooltipRectF{col4X, sy, cellSz, cellSz}, slots[i], false, -1});
    }
    const float colH = countF * cellSz + gapsTotal;
    rightColW = std::max(rightColW, (col4X - rightX) + std::max(cellSz, titleW));
    rightY = std::max(rightY, prevGridTopY + colH + 8.0f * m.k);
    out.push_back(std::move(sec));
  }

  void appendSpatial(const TooltipSpatialGrid &sg) {
    if (sg.dockRightOfPrevious) appendDockedSide(sg.title, sg.slots, sg.fitToPreviousHeight);
    else appendGrid(sg.title, sg.cols, sg.slots, sg.animatedFrames);
  }

  void appendComposites(int variantCols, std::string title,
                        std::span<const TooltipCompositePreview> comps) {
    if (comps.empty()) return;

    TooltipPositionedSection sec;
    sec.title = std::move(title);
    sec.titleX = rightX;
    sec.titleY = rightY;
    rightY += m.sectionAdvance;

    const float spriteSz = m.tilePx * m.s, frameInset = 2.0f * m.s, compGap = 6.0f * m.k;
    struct PackedBox { TooltipCompositeBoundsF bounds; TooltipRectF frame; };
    int maxW = 1;
    std::vector<PackedBox> packed;
    packed.reserve(comps.size());
    for (const TooltipCompositePreview &comp : comps) {
      const TooltipCompositeBoundsF bounds = computeCompositeBoundsF(comp);
      maxW = std::max(maxW, std::max(1, static_cast<int>(std::ceil(bounds.width))));
      packed.push_back({bounds, {}});
    }

    int minCols = 4;
    if (comps.size() >= 6 && maxW <= 2) minCols = 8;
    else if ((comps.size() == 5 && maxW <= 2) || (maxW >= 3 && comps.size() > 1)) minCols = 6;
    const int packCols = std::max(maxW, std::clamp(std::max(minCols, variantCols), 4, 8));
    const float maxRowRight = rightX +
                              static_cast<float>(packCols) * (spriteSz + frameInset * 2.0f) +
                              static_cast<float>(std::max(0, packCols - 1)) * compGap;

    constexpr float kEps = 0.01f;
    std::vector<float> candXs, candYs;
    candXs.reserve(comps.size() + 1);
    candYs.reserve(comps.size() + 1);
    sec.groupFrames.reserve(comps.size());

    for (size_t idx = 0; idx < packed.size(); ++idx) {
      PackedBox &box = packed[idx];
      const float bw = box.bounds.width * spriteSz + frameInset * 2.0f;
      const float bh = box.bounds.height * spriteSz + frameInset * 2.0f;
      candXs.assign({rightX});
      candYs.assign({rightY});
      for (size_t prev = 0; prev < idx; ++prev) {
        candXs.push_back(packed[prev].frame.x + packed[prev].frame.w + compGap);
        candYs.push_back(packed[prev].frame.y + packed[prev].frame.h + compGap);
      }
      std::ranges::sort(candXs);
      std::ranges::sort(candYs);

      TooltipRectF chosen{rightX, rightY, bw, bh};
      bool placed = false;
      for (const float cy : candYs) {
        for (const float cx : candXs) {
          if (cx + bw > maxRowRight + kEps) continue;
          bool overlaps = false;
          for (size_t prev = 0; prev < idx; ++prev) {
            const TooltipRectF &of = packed[prev].frame;
            const bool sepX = (cx + bw + compGap <= of.x + kEps) || (of.x + of.w + compGap <= cx + kEps);
            const bool sepY = (cy + bh + compGap <= of.y + kEps) || (of.y + of.h + compGap <= cy + kEps);
            if (!sepX && !sepY) { overlaps = true; break; }
          }
          if (!overlaps) { chosen = {cx, cy, bw, bh}; placed = true; break; }
        }
        if (placed) break;
      }
      if (!placed && !candYs.empty()) chosen = {rightX, candYs.back(), bw, bh};
      box.frame = chosen;
      sec.groupFrames.push_back(box.frame);
    }

    float maxRight = rightX + measureSafe(measureText, m, TooltipTextRole::SectionTitle, sec.title);
    float maxBottom = rightY;
    for (size_t idx = 0; idx < comps.size(); ++idx) {
      const PackedBox &box = packed[idx];
      const TooltipRectF &f = box.frame;
      maxRight = std::max(maxRight, f.x + f.w);
      maxBottom = std::max(maxBottom, f.y + f.h);
      for (const TooltipCompositeCell &cell : comps[idx].cells) {
        if (cell.itemId == 0) continue;
        const float sxF = static_cast<float>(std::max(1, cell.spanX));
        const float syF = static_cast<float>(std::max(1, cell.spanY));
        const float relX = static_cast<float>(cell.x) - (sxF - 1.0f) -
                           static_cast<float>(cell.offsetX) / 32.0f - box.bounds.minX;
        const float relY = static_cast<float>(cell.y) - (syF - 1.0f) -
                           static_cast<float>(cell.offsetY) / 32.0f - box.bounds.minY;
        TooltipTileSlot cellSlot{};
        cellSlot.itemId = cell.itemId;
        sec.slots.push_back({
            TooltipRectF{f.x + frameInset + relX * spriteSz, f.y + frameInset + relY * spriteSz,
                         sxF * spriteSz, syF * spriteSz},
            cellSlot, true, static_cast<int32_t>(idx),
        });
      }
    }

    hasPrevGrid = false;
    rightColW = std::max(rightColW, maxRight - rightX);
    rightY = maxBottom + 8.0f * m.k;
    out.push_back(std::move(sec));
  }
};

void populateRightColumn(const TooltipCardData &card, const LayoutMetrics &m, float leftColW,
                         bool hasNonEmptyGroups, float band1LeftBottom,
                         TooltipCardLayout &layout, RightColumnBuilder &rc,
                         float &leftDividerY, float &attrStartY) {
  layout.colDividerX = m.pad + leftColW + m.colGap * 0.5f;
  layout.colDividerTop = layout.dividerY + 6.0f * m.k;

  size_t sgIdx = 0;
  bool band1IsCompact = false;
  if (!card.variantSlots.empty()) {
    const int rows = (card.variantCols > 0)
                         ? ((static_cast<int>(card.variantSlots.size()) + card.variantCols - 1) / card.variantCols)
                         : 0;
    rc.appendGrid(card.variantsTitle, card.variantCols, card.variantSlots);
    band1IsCompact = (rows == 1);
  } else if (card.wallLayoutComposite.has_value()) {
    rc.appendComposites(card.variantCols, "Wall Layout", std::span(&*card.wallLayoutComposite, 1));
  } else if (!card.spatialGrids.empty()) {
    const TooltipSpatialGrid &first = card.spatialGrids[sgIdx++];
    rc.appendSpatial(first);
    int band1MaxRows = first.rows;
    while (sgIdx < card.spatialGrids.size() && card.spatialGrids[sgIdx].dockRightOfPrevious) {
      const TooltipSpatialGrid &docked = card.spatialGrids[sgIdx++];
      rc.appendSpatial(docked);
      if (!docked.fitToPreviousHeight && static_cast<int>(docked.slots.size()) > 1) {
        band1MaxRows = std::max(band1MaxRows, static_cast<int>(docked.slots.size()));
      }
    }
    band1IsCompact = (band1MaxRows == 1);
  }

  // Band-1 / Band-2 horizontal synchronization
  if (!card.leftFields.empty() && hasNonEmptyGroups && band1IsCompact) {
    const float band2Y = std::max(band1LeftBottom, rc.rightY);
    rc.rightY = band2Y;
    leftDividerY = band2Y - 7.0f * m.k;
    attrStartY = band2Y;
  }

  if (!card.variantSlots.empty() && card.wallLayoutComposite.has_value()) {
    rc.appendComposites(card.variantCols, "Wall Layout", std::span(&*card.wallLayoutComposite, 1));
  }
  for (; sgIdx < card.spatialGrids.size(); ++sgIdx) rc.appendSpatial(card.spatialGrids[sgIdx]);
  if (!card.composites.empty()) {
    rc.appendComposites(card.variantCols, card.compositesTitle, card.composites);
  }
}

[[nodiscard]] float computeLeftColumnWidth(const TooltipCardData &card, const LayoutMetrics &m,
                                           const TooltipMeasureTextFn &measureText,
                                           float headerW, float &outValueColOffset) {
  float maxLabelW = 0.0f;
  for (const TooltipField &f : card.leftFields) {
    maxLabelW = std::max(maxLabelW, measureSafe(measureText, m, TooltipTextRole::Body, f.label));
  }
  outValueColOffset = maxLabelW + m.fieldColGap;

  float w = card.twoColumn ? 0.0f : std::max(0.0f, headerW - m.pad * 2.0f);
  if (!card.leftFields.empty()) {
    w = std::max(w, measureSafe(measureText, m, TooltipTextRole::SectionTitle, "Properties"));
  }
  for (const TooltipField &f : card.leftFields) {
    const float sw = f.swatch.has_value() ? (f.value.empty() ? m.swatchSz : (m.swatchSz + m.swatchGap)) : 0.0f;
    w = std::max(w, outValueColOffset + sw + measureSafe(measureText, m, TooltipTextRole::Body, f.value));
  }
  for (const TooltipAttributeGroup &g : card.attributeGroups) {
    if (g.items.empty()) continue;
    w = std::max(w, measureSafe(measureText, m, TooltipTextRole::SectionTitle, g.title));
    for (const TooltipAttributeItem &it : g.items) {
      w = std::max(w, m.attrTextIndent + measureSafe(measureText, m, TooltipTextRole::Body, it.label));
    }
  }
  const float minW = card.twoColumn ? (105.0f * m.textScale) : (135.0f * m.textScale);
  const float maxW = std::max(270.0f * m.textScale, m.pad * 2.0f + m.headerSlotSz + m.headerGap + 160.0f * m.textScale);
  return std::clamp(w, minW, maxW);
}

struct HeaderExtras {
  float pillW = 0.0f, pillH = 0.0f, totalW = 0.0f;
};

[[nodiscard]] HeaderExtras measureHeaderExtras(const TooltipCardData &card, const LayoutMetrics &m,
                                               const TooltipMeasureTextFn &measureText) {
  HeaderExtras ex;
  if (!card.headerRightPill.empty()) {
    const float gap = 6.0f * m.s;
    ex.pillW = measureSafe(measureText, m, TooltipTextRole::Subtitle, card.headerRightPill) + 10.0f * m.s;
    ex.pillH = std::max(14.0f * m.s, m.smallLineH + 3.0f * m.s);
    ex.totalW = gap + ex.pillW;
  }
  return ex;
}

void placeHeaderExtras(const HeaderExtras &ex, const LayoutMetrics &m,
                       float headerCenterY, TooltipCardLayout &layout) noexcept {
  if (ex.pillW > 0.0f) {
    layout.headerRightPillRect = TooltipRectF{
        layout.width - m.pad - ex.pillW,
        headerCenterY - ex.pillH * 0.5f,
        ex.pillW,
        ex.pillH,
    };
  }
}

void layoutSearchFooter(const TooltipCardData &card, const LayoutMetrics &m,
                        const TooltipMeasureTextFn &measureText, bool hasBody,
                        float leftColW, float bodyBottom, TooltipCardLayout &layout);

void layoutVerticalMapCardBody(const TooltipCardData &card, const LayoutMetrics &m,
                               const TooltipMeasureTextFn &measureText,
                               const TooltipLayoutOptions &options,
                               float headerW, TooltipCardLayout &layout) {
  auto measureBody = [&](std::string_view text) {
    return measureSafe(measureText, m, TooltipTextRole::Body, text);
  };
  float maxLabelW = 0.0f;
  for (const TooltipField &f : card.leftFields) maxLabelW = std::max(maxLabelW, measureBody(f.label));
  const float valueColOffset = card.leftFields.empty() ? 0.0f : (maxLabelW + m.fieldColGap);
  const float baseMinW = (options.minCardWidth > 0.0f) ? options.minCardWidth : (160.0f * m.s);
  const float minTargetW = !card.readableText.empty() ? std::max(baseMinW, 220.0f * m.s) : baseMinW;
  const float maxTargetW = (options.maxCardWidth > 0.0f)
                               ? std::max(minTargetW, options.maxCardWidth)
                               : std::max(260.0f * m.s, minTargetW);
  float maxGridW = 0.0f;
  for (const TooltipSpatialGrid &sg : card.spatialGrids) {
    if (sg.cols <= 0 || sg.slots.empty()) continue;
    const int effCols = std::min(sg.cols, static_cast<int>(sg.slots.size()));
    const float gridContentW = static_cast<float>(effCols) * m.slotSz +
                               static_cast<float>(std::max(0, effCols - 1)) * m.slotGapX;
    const float titleW = measureSafe(measureText, m, TooltipTextRole::SectionTitle, sg.title);
    maxGridW = std::max(maxGridW, m.pad * 2.0f + std::max(gridContentW, titleW));
  }
  const float effectiveMaxW = std::max(maxTargetW, maxGridW);
  const float maxValueW = std::max(40.0f * m.s, effectiveMaxW - valueColOffset - m.pad * 2.0f);
  float desiredFieldsW = 0.0f;
  layout.leftFields.reserve(card.leftFields.size());
  for (const TooltipField &f : card.leftFields) {
    const float sw = f.swatch.has_value() ? (f.value.empty() ? m.swatchSz : (m.swatchSz + m.swatchGap)) : 0.0f;
    TooltipPositionedField pf;
    pf.label = f.label;
    pf.value = f.value;
    pf.labelX = m.pad;
    pf.valueX = m.pad + valueColOffset + (f.swatch.has_value() && !f.value.empty() ? (m.swatchSz + m.swatchGap) : 0.0f);
    pf.tone = f.tone;
    pf.swatchColor = f.swatch;
    pf.lineAdvance = m.smallLineH + 2.0f * m.textScale;
    if (f.wrap && f.maxWrapLines > 0u && !f.value.empty()) {
      WrappedTextResult wrapped = wrapTextLines(f.value, std::max(24.0f * m.s, maxValueW - sw), f.maxWrapLines, measureBody);
      pf.wrappedLines = std::move(wrapped.lines);
      if (wrapped.truncated) pf.wrappedLines.push_back(kTruncationMarker);
      if (pf.wrappedLines.empty()) pf.wrappedLines.push_back(f.value);
      for (const std::string_view line : pf.wrappedLines) desiredFieldsW = std::max(desiredFieldsW, valueColOffset + sw + measureBody(line));
    } else {
      desiredFieldsW = std::max(desiredFieldsW, valueColOffset + sw + measureBody(f.value));
    }
    layout.leftFields.push_back(std::move(pf));
  }
  for (const TooltipAttributeGroup &g : card.attributeGroups) {
    if (g.items.empty()) continue;
    desiredFieldsW = std::max(desiredFieldsW, measureSafe(measureText, m, TooltipTextRole::SectionTitle, g.title));
    for (const TooltipAttributeItem &it : g.items) desiredFieldsW = std::max(desiredFieldsW, m.attrTextIndent + measureBody(it.label));
  }
  layout.width = std::clamp(std::max({minTargetW, headerW, m.pad * 2.0f + desiredFieldsW, maxGridW}), minTargetW, effectiveMaxW);
  float cursorY = layout.dividerY + 6.0f * m.k;
  bool hasSectionAbove = false;
  for (TooltipPositionedField &pf : layout.leftFields) {
    pf.y = cursorY;
    if (pf.swatchColor.has_value()) pf.swatchRect = TooltipRectF{m.pad + valueColOffset, cursorY + (m.smallLineH - m.swatchSz) * 0.5f, m.swatchSz, m.swatchSz};
    cursorY += !pf.wrappedLines.empty() ? (static_cast<float>(pf.wrappedLines.size()) * pf.lineAdvance + 2.0f * m.textScale) : m.fieldRowAdvance;
    hasSectionAbove = true;
  }
  const bool hasAttrGroups = std::ranges::any_of(card.attributeGroups, [](const TooltipAttributeGroup &g) { return !g.items.empty(); });
  if (hasAttrGroups) {
    if (hasSectionAbove) {
      const float divY = cursorY + 2.0f * m.k;
      layout.leftDivider = TooltipRectF{m.pad, divY, layout.width - m.pad * 2.0f, 1.0f};
      cursorY = divY + 5.0f * m.k;
    }
    bool placedGroup = false;
    for (const TooltipAttributeGroup &g : card.attributeGroups) {
      if (g.items.empty()) continue;
      if (placedGroup) cursorY += 6.0f * m.k;
      placedGroup = true;
      TooltipPositionedAttributeGroup pg{{m.pad, cursorY, g.title}, {}};
      cursorY += m.sectionAdvance;
      pg.items.reserve(g.items.size());
      for (const TooltipAttributeItem &it : g.items) {
        pg.items.push_back({m.pad + 4.0f * m.textScale, cursorY + m.smallLineH * 0.5f, m.dotR, m.pad + m.attrTextIndent, cursorY, it.label, it.tone});
        cursorY += m.attrRowAdvance;
      }
      layout.attributeGroups.push_back(std::move(pg));
    }
    hasSectionAbove = true;
  }
  if (!card.readableText.empty() && card.maxReadableTextLines > 0u) {
    if (hasSectionAbove) { layout.textWellDividerY = cursorY + 3.0f * m.k; cursorY = layout.textWellDividerY + 6.0f * m.k; }
    const float wellW = std::max(40.0f * m.s, layout.width - m.pad * 2.0f);
    const float wellPadX = 7.0f * m.s, wellPadY = 6.0f * m.s, wellLineAdv = m.smallLineH + 2.0f * m.textScale;
    WrappedTextResult wrapped = wrapTextLines(card.readableText, std::max(16.0f * m.s, wellW - wellPadX * 2.0f), card.maxReadableTextLines, measureBody);
    layout.readableTextLines = std::move(wrapped.lines);
    layout.readableTextTruncated = wrapped.truncated;
    if (wrapped.truncated) layout.readableTextLines.push_back(kTruncationMarker);
    if (layout.readableTextLines.empty()) layout.readableTextLines.push_back(card.readableText);
    const float wellH = static_cast<float>(layout.readableTextLines.size()) * wellLineAdv + wellPadY * 2.0f;
    layout.textWellRect = TooltipRectF{m.pad, cursorY, wellW, wellH};
    layout.textWellPadX = wellPadX;
    layout.textWellPadY = wellPadY;
    layout.textWellLineAdvance = wellLineAdv;
    cursorY += wellH + 4.0f * m.k;
    hasSectionAbove = true;
  }
  for (const TooltipSpatialGrid &sg : card.spatialGrids) {
    if (sg.cols <= 0 || sg.slots.empty()) continue;
    std::optional<float> divY;
    if (hasSectionAbove) { divY = cursorY + 3.0f * m.k; cursorY = *divY + 6.0f * m.k; }
    TooltipPositionedSection sec;
    sec.title = sg.title;
    sec.titleX = m.pad;
    sec.titleY = cursorY;
    sec.dividerY = divY;
    if (!sg.animatedFrames.empty()) sec.animatedFrames = sg.animatedFrames;
    cursorY += m.sectionAdvance;
    const int cols = sg.cols, rows = (static_cast<int>(sg.slots.size()) + cols - 1) / cols;
    const float gridTopY = cursorY;
    sec.slots.reserve(sg.slots.size());
    for (size_t i = 0; i < sg.slots.size(); ++i) {
      if (sg.slots[i].isEmpty()) continue;
      sec.slots.push_back({TooltipRectF{m.pad + static_cast<float>(static_cast<int>(i) % cols) * (m.slotSz + m.slotGapX),
                                        gridTopY + static_cast<float>(static_cast<int>(i) / cols) * (m.slotSz + m.slotGapY),
                                        m.slotSz, m.slotSz}, sg.slots[i], false, -1});
    }
    cursorY += static_cast<float>(rows) * m.slotSz + static_cast<float>(std::max(0, rows - 1)) * m.slotGapY + 4.0f * m.k;
    layout.rightSections.push_back(std::move(sec));
    hasSectionAbove = true;
  }
  if (!card.searchOriginLine.empty()) {
    layoutSearchFooter(card, m, measureText, hasSectionAbove, layout.width - m.pad * 2.0f, cursorY, layout);
  } else if (hasSectionAbove) {
    layout.height = std::max(layout.dividerY + 10.0f * m.k, cursorY + m.pad - 2.0f * m.k);
  } else {
    layout.height = layout.dividerY - m.headerDividerGap + m.pad;
  }
}

void layoutSearchFooter(const TooltipCardData &card, const LayoutMetrics &m,
                        const TooltipMeasureTextFn &measureText, bool hasBody,
                        float leftColW, float bodyBottom, TooltipCardLayout &layout) {
  const float originW = measureSafe(measureText, m, TooltipTextRole::Body, card.searchOriginLine);
  const float hintW = measureSafe(measureText, m, TooltipTextRole::Body, card.searchHintLine);
  const float footerW = m.pad + std::max(originW, hintW) + m.pad;
  if (footerW > layout.width) {
    layout.width = footerW;
    if (!card.twoColumn && layout.leftDivider.has_value()) {
      layout.leftDivider->w = std::max(leftColW, layout.width - m.pad * 2.0f);
    }
  }
  float footerY = layout.dividerY + 8.0f * m.k;
  if (hasBody) {
    const float footerDivY = std::max(layout.dividerY + 10.0f * m.k, bodyBottom + 2.0f * m.k);
    layout.footerDividerY = footerDivY;
    footerY = footerDivY + 7.0f * m.k;
  }
  layout.footerLines.push_back({m.pad, footerY, card.searchOriginLine});
  footerY += m.attrRowAdvance;
  if (!card.searchHintLine.empty()) {
    layout.footerLines.push_back({m.pad, footerY, card.searchHintLine});
    footerY += m.attrRowAdvance;
  }
  layout.height = std::max(layout.dividerY + 12.0f * m.k, footerY + m.pad - 2.0f * m.k);
}

} // namespace

TooltipCardLayout computeTooltipCardLayout(const TooltipCardData &card,
                                           const TooltipMeasureTextFn &measureText,
                                           float dpiScale, TooltipLayoutOptions options) {
  const bool useCompactHeader = options.compactHeader && card.subtitle.empty();
  const LayoutMetrics m = buildMetrics(dpiScale, options, useCompactHeader);
  const float headerLineGap = 2.0f * m.textScale;
  const float headerTextH = card.subtitle.empty() ? std::max(16.0f * m.textScale, m.titleLineH)
                                                  : (m.titleLineH + headerLineGap + m.smallLineH);
  const float headerBandH = std::max(m.headerSlotSz, headerTextH);
  const float textTop = m.pad + (headerBandH - headerTextH) * 0.5f;
  const float headerCenterY = m.pad + headerBandH * 0.5f;

  TooltipCardLayout layout;
  layout.scale = {m.s, m.tilePx, m.tileScale, m.k, TooltipTextMetrics{m.titleLineH, m.smallLineH}};
  layout.padding = m.pad;
  layout.headerSlot = {m.pad, m.pad + (headerBandH - m.headerSlotSz) * 0.5f, m.headerSlotSz, m.headerSlotSz};
  layout.titleX = m.pad + m.headerSlotSz + m.headerGap;
  layout.titleY = card.subtitle.empty() ? (m.pad + (headerBandH - m.titleLineH) * 0.5f) : textTop;
  layout.subtitleY = textTop + m.titleLineH + headerLineGap;
  layout.dividerY = m.pad + headerBandH + m.headerDividerGap;

  const float titleW = measureSafe(measureText, m, TooltipTextRole::Title, card.title);
  const float subW = measureSafe(measureText, m, TooltipTextRole::Subtitle, card.subtitle);
  const HeaderExtras extras = measureHeaderExtras(card, m, measureText);
  const float headerW = m.pad + m.headerSlotSz + m.headerGap +
                        std::max(titleW + extras.totalW, subW) + m.pad;

  if (!card.twoColumn && options.stackSectionsVertically) {
    layoutVerticalMapCardBody(card, m, measureText, options, headerW, layout);
    placeHeaderExtras(extras, m, headerCenterY, layout);
    return layout;
  }

  float valueColOffset = 0.0f;
  const float leftColW = computeLeftColumnWidth(card, m, measureText, headerW, valueColOffset);

  // Left Band 1: Properties
  float leftY = layout.dividerY + 8.0f * m.k;
  const float valueStartX = m.pad + valueColOffset;
  if (!card.leftFields.empty()) {
    layout.leftFieldsHeader = TooltipPositionedLabel{m.pad, leftY, "Properties"};
    leftY += m.sectionAdvance;
  }
  layout.leftFields.reserve(card.leftFields.size());
  for (const TooltipField &f : card.leftFields) {
    std::optional<TooltipRectF> swatchRect;
    float valueX = valueStartX;
    if (f.swatch.has_value()) {
      swatchRect = TooltipRectF{valueStartX, leftY + (m.smallLineH - m.swatchSz) * 0.5f, m.swatchSz, m.swatchSz};
      valueX = f.value.empty() ? valueStartX : (valueStartX + m.swatchSz + m.swatchGap);
    }
    layout.leftFields.push_back({f.label, f.value, m.pad, valueX, leftY, f.tone, swatchRect, f.swatch});
    leftY += m.fieldRowAdvance;
  }

  const float leftAfterFieldsY = leftY;
  const bool hasNonEmptyGroups = std::ranges::any_of(
      card.attributeGroups, [](const TooltipAttributeGroup &g) { return !g.items.empty(); });
  const float band1LeftBottom = card.leftFields.empty() ? leftAfterFieldsY : (leftAfterFieldsY + 9.0f * m.k);
  float leftDividerY = leftAfterFieldsY + 2.0f * m.k;
  float attrStartY = hasNonEmptyGroups ? band1LeftBottom : leftAfterFieldsY;

  RightColumnBuilder rc{m, measureText, layout.rightSections,
                        m.pad + leftColW + m.colGap, layout.dividerY + 8.0f * m.k,
                        0.0f, false, 0.0f, 0.0f, 0.0f, 0.0f};
  if (card.twoColumn) {
    populateRightColumn(card, m, leftColW, hasNonEmptyGroups, band1LeftBottom,
                        layout, rc, leftDividerY, attrStartY);
  }

  // Left Band 2: sunken divider + Attribute groups
  if (!card.leftFields.empty() && hasNonEmptyGroups) {
    layout.leftDivider = TooltipRectF{m.pad, leftDividerY, leftColW, 1.0f};
  }
  leftY = attrStartY;
  bool placedGroup = false;
  for (const TooltipAttributeGroup &g : card.attributeGroups) {
    if (g.items.empty()) continue;
    if (placedGroup) leftY += 6.0f * m.k;
    placedGroup = true;
    TooltipPositionedAttributeGroup pg{{m.pad, leftY, g.title}, {}};
    leftY += m.sectionAdvance;
    pg.items.reserve(g.items.size());
    for (const TooltipAttributeItem &it : g.items) {
      pg.items.push_back({m.pad + 4.0f * m.textScale, leftY + m.smallLineH * 0.5f, m.dotR,
                          m.pad + m.attrTextIndent, leftY, it.label, it.tone});
      leftY += m.attrRowAdvance;
    }
    layout.attributeGroups.push_back(std::move(pg));
  }

  const bool hasBody = !card.leftFields.empty() || hasNonEmptyGroups || card.twoColumn;
  const float bodyBottom = card.twoColumn ? std::max(leftY, rc.rightY) : leftY;
  layout.colDividerBottom = std::max(layout.colDividerTop, bodyBottom - 4.0f * m.k);

  // Header Surplus Distribution
  if (card.twoColumn) {
    const float naturalW = m.pad + leftColW + m.colGap + rc.rightColW + m.pad;
    layout.width = std::max(headerW, naturalW);
    if (headerW > naturalW) {
      const float shift = (headerW - naturalW) * 0.5f;
      layout.colDividerX += shift;
      if (layout.leftDivider.has_value()) layout.leftDivider->w += shift;
      for (TooltipPositionedSection &sec : layout.rightSections) {
        sec.titleX += shift;
        for (TooltipRectF &frame : sec.groupFrames) frame.x += shift;
        for (TooltipPositionedSlot &ps : sec.slots) ps.slotRect.x += shift;
      }
    }
  } else {
    layout.width = std::max(headerW, m.pad + leftColW + m.pad);
    if (layout.leftDivider.has_value()) layout.leftDivider->w = std::max(leftColW, layout.width - m.pad * 2.0f);
  }

  if (!card.searchOriginLine.empty()) {
    layoutSearchFooter(card, m, measureText, hasBody, leftColW, bodyBottom, layout);
  } else if (hasBody) {
    layout.height = std::max(layout.dividerY + 12.0f * m.k, bodyBottom + m.pad - 2.0f * m.k);
  } else {
    layout.height = m.pad + headerBandH + m.pad;
  }
  placeHeaderExtras(extras, m, headerCenterY, layout);
  return layout;
}

bool isTooltipAnchorInCullBounds(float anchorCenterX, float anchorTopY,
                                 const TooltipRectF &viewport,
                                 float dpiScale) noexcept {
  if (!std::isfinite(anchorCenterX) || !std::isfinite(anchorTopY) ||
      viewport.w <= 0.0f || viewport.h <= 0.0f) {
    return false;
  }
  const float s = std::max(0.5f, safeFinite(dpiScale, 1.0f));
  const float padX = kTooltipCullPadX * s;
  const float padY = kTooltipCullPadY * s;
  return anchorCenterX >= viewport.x - padX &&
         anchorCenterX <= viewport.x + viewport.w + padX &&
         anchorTopY >= viewport.y - padY &&
         anchorTopY <= viewport.y + viewport.h + padY;
}

bool doesTooltipRectIntersectViewport(const TooltipRectF &cardRect,
                                      const TooltipRectF &viewport) noexcept {
  if (cardRect.w <= 0.0f || cardRect.h <= 0.0f ||
      viewport.w <= 0.0f || viewport.h <= 0.0f) {
    return false;
  }
  return (cardRect.x + cardRect.w > viewport.x) &&
         (cardRect.x < viewport.x + viewport.w) &&
         (cardRect.y + cardRect.h > viewport.y) &&
         (cardRect.y < viewport.y + viewport.h);
}

} // namespace MapEditor::UI
