#include "UI/Helpers/BrushTooltipModel.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace MapEditor::UI {
namespace {

constexpr size_t kMaxGroundVariantsShown = 3;
constexpr size_t kMaxDoodadVariantSlots = 16; // 2 rows x 8 columns max
constexpr size_t kMaxDoodadComposites = 12;
constexpr size_t kMaxDoorSlots = 4;
constexpr size_t kMaxRotateSlots = 8;

using A = TooltipTagAnchor;

void appendCappedSlots(std::span<const uint32_t> ids, size_t maxSlots,
                       std::vector<TooltipTileSlot> &out) {
  out.clear();
  if (ids.empty() || maxSlots == 0) return;
  if (ids.size() <= maxSlots) {
    out.reserve(ids.size());
    for (const uint32_t id : ids) out.push_back(TooltipTileSlot{.itemId = id});
    return;
  }
  const size_t shown = maxSlots - 1;
  out.reserve(maxSlots);
  for (const uint32_t id : ids.first(shown)) out.push_back(TooltipTileSlot{.itemId = id});
  out.push_back(TooltipTileSlot{.overflowCount = static_cast<uint16_t>(ids.size() - shown)});
}

[[nodiscard]] std::optional<TooltipSpatialGrid>
finalizeLinearGrid(std::string title, std::vector<TooltipTileSlot> slots) {
  if (slots.empty()) return std::nullopt;
  TooltipSpatialGrid grid{.title = std::move(title), .slots = std::move(slots)};
  grid.cols = static_cast<int>(std::min<size_t>(grid.slots.size(), 4));
  grid.rows = (static_cast<int>(grid.slots.size()) + grid.cols - 1) / grid.cols;
  return grid;
}

[[nodiscard]] std::optional<TooltipSpatialGrid>
buildRotateToGrid(std::span<const uint32_t> rotateToIds) {
  if (rotateToIds.empty()) return std::nullopt;
  std::vector<TooltipTileSlot> slots;
  appendCappedSlots(rotateToIds, kMaxRotateSlots, slots);
  return finalizeLinearGrid("Rotate to", std::move(slots));
}

[[nodiscard]] std::optional<TooltipSpatialGrid>
buildDecayToGrid(const TooltipDecaySummary &decay) {
  const size_t targetCount = decay.targetIds.size() + (decay.terminatesEmpty ? 1 : 0);
  if (targetCount == 0) return std::nullopt;
  std::vector<TooltipTileSlot> frames;
  frames.reserve(targetCount + (decay.sourceItemId != 0 ? 1 : 0));
  if (decay.sourceItemId != 0) frames.push_back(TooltipTileSlot{.itemId = decay.sourceItemId});
  for (const uint32_t id : decay.targetIds) frames.push_back(TooltipTileSlot{.itemId = id});
  if (decay.terminatesEmpty) frames.push_back(TooltipTileSlot{.emptyLabel = "empty"});
  auto grid = finalizeLinearGrid("Decays to", {frames.front()});
  if (grid) grid->animatedFrames = std::move(frames);
  return grid;
}

void appendGroundVariantsRow(std::span<const uint32_t> ids,
                             std::vector<TooltipTileSlot> &out) {
  out.clear();
  if (ids.empty()) return;
  out.reserve(kMaxGroundVariantsShown + 1);
  for (size_t i = 0; i < kMaxGroundVariantsShown; ++i) {
    out.push_back(i < ids.size() ? TooltipTileSlot{.itemId = ids[i]}
                                 : TooltipTileSlot{.renderEmptySlot = true});
  }
  out.push_back(ids.size() > kMaxGroundVariantsShown
                    ? TooltipTileSlot{.overflowCount = static_cast<uint16_t>(
                                          ids.size() - kMaxGroundVariantsShown)}
                    : TooltipTileSlot{.renderEmptySlot = true});
}

[[nodiscard]] int computeDoodadItemColumns(size_t count) noexcept {
  return count <= 2 ? 2 : (count <= 4 ? 4 : (count <= 6 ? 6 : 8));
}

void appendDoodadItemsGrid(std::span<const uint32_t> ids, int &outCols,
                           std::vector<TooltipTileSlot> &out) {
  out.clear();
  outCols = 2;
  if (ids.empty()) return;
  outCols = computeDoodadItemColumns(ids.size());
  const size_t cols = static_cast<size_t>(outCols);
  if (ids.size() <= kMaxDoodadVariantSlots) {
    const size_t total = ((ids.size() + cols - 1) / cols) * cols;
    out.reserve(total);
    for (const uint32_t id : ids) out.push_back(TooltipTileSlot{.itemId = id});
    while (out.size() < total) out.push_back(TooltipTileSlot{.renderEmptySlot = true});
    return;
  }
  const size_t shown = kMaxDoodadVariantSlots - 1;
  out.reserve(kMaxDoodadVariantSlots);
  for (const uint32_t id : ids.first(shown)) out.push_back(TooltipTileSlot{.itemId = id});
  out.push_back(TooltipTileSlot{.overflowCount = static_cast<uint16_t>(ids.size() - shown)});
}

[[nodiscard]] std::pair<int, int>
computeCompositeSize(const TooltipCompositePreview &comp) noexcept {
  const TooltipCompositeBoundsF b = computeCompositeBoundsF(comp);
  return {std::max(1, static_cast<int>(std::ceil(b.width))),
          std::max(1, static_cast<int>(std::ceil(b.height)))};
}

[[nodiscard]] TooltipCompositePreview
normalizeCompositeCells(const TooltipCompositePreview &comp) {
  TooltipCompositePreview norm{.alternativeIndex = comp.alternativeIndex};
  int minX = 0, minY = 0;
  bool hasValid = false;
  for (const TooltipCompositeCell &c : comp.cells) {
    if (c.itemId == 0) continue;
    // Upper floors (z < 0) project upward-left by (-z, -z) in Tibia space.
    const int left = (c.x + c.z) - (std::max(1, c.spanX) - 1);
    const int top = (c.y + c.z) - (std::max(1, c.spanY) - 1);
    minX = hasValid ? std::min(minX, left) : left;
    minY = hasValid ? std::min(minY, top) : top;
    hasValid = true;
  }
  if (!hasValid) return norm;

  norm.cells.reserve(comp.cells.size());
  for (const TooltipCompositeCell &c : comp.cells) {
    if (c.itemId == 0) continue;
    norm.cells.push_back(TooltipCompositeCell{
        (c.x + c.z) - minX, (c.y + c.z) - minY, c.itemId,
        std::max(1, c.spanX), std::max(1, c.spanY), c.z, c.offsetX, c.offsetY});
  }
  // Lower floors (larger z) first, then NW-to-SE Painter's diagonal order.
  std::ranges::stable_sort(
      norm.cells, [](const TooltipCompositeCell &a, const TooltipCompositeCell &b) {
        if (a.z != b.z) return a.z > b.z;
        if (a.x + a.y != b.x + b.y) return (a.x + a.y) < (b.x + b.y);
        return (a.y != b.y) ? (a.y < b.y) : (a.x < b.x);
      });
  return norm;
}

[[nodiscard]] bool anyNonZero(std::span<const uint32_t> ids) noexcept {
  return std::ranges::any_of(ids, [](uint32_t id) { return id != 0; });
}

[[nodiscard]] bool hasDiagCorners(const std::array<uint32_t, 13> &t) noexcept {
  return t[9] != 0 || t[10] != 0 || t[11] != 0 || t[12] != 0;
}

[[nodiscard]] bool hasInnerCorners(const std::array<uint32_t, 13> &t) noexcept {
  return t[5] != 0 || t[6] != 0 || t[7] != 0 || t[8] != 0;
}

[[nodiscard]] TooltipTileSlot slot(uint32_t itemId, std::string_view tag,
                                   TooltipTagAnchor anchor,
                                   bool renderEmpty = true) noexcept {
  if (itemId == 0) return TooltipTileSlot{.renderEmptySlot = renderEmpty};
  return TooltipTileSlot{.itemId = itemId, .tag = tag, .tagAnchor = anchor};
}

[[nodiscard]] TooltipSpatialGrid
build3x3BorderGrid(std::string title, const std::array<uint32_t, 13> &t,
                   uint32_t centerItemId, std::string_view centerTag,
                   bool renderEmptyCenter, bool preferInnerCorners,
                   bool alignOuter = true) {
  TooltipSpatialGrid grid{.title = std::move(title), .cols = 3, .rows = 3};
  const TooltipTileSlot ctr = slot(
      centerItemId, centerItemId != 0 ? centerTag : std::string_view{},
      A::TopLeft, renderEmptyCenter);
  const auto pick = [&](bool in, size_t iIdx, std::string_view iTag,
                        size_t dIdx, std::string_view dTag, A anc) {
    return in ? slot(t[iIdx], iTag, anc) : slot(t[dIdx], dTag, anc);
  };
  if (!alignOuter) {
    const bool in = !hasDiagCorners(t) && hasInnerCorners(t);
    grid.slots = {
        pick(in, 5, "CNW", 9, "NW", A::TopLeft), slot(t[1], "N", A::TopLeft),
        pick(in, 6, "CNE", 10, "NE", A::TopRight),
        slot(t[4], "W", A::TopLeft), ctr, slot(t[2], "E", A::TopRight),
        pick(in, 7, "CSW", 12, "SW", A::BottomLeft), slot(t[3], "S", A::BottomLeft),
        pick(in, 8, "CSE", 11, "SE", A::BottomRight)};
    return grid;
  }
  const bool in = preferInnerCorners
                      ? (hasInnerCorners(t) || !hasDiagCorners(t))
                      : (!hasDiagCorners(t) && hasInnerCorners(t));
  grid.slots = {
      pick(in, 8, "CSE", 11, "SE", A::TopLeft), slot(t[3], "S", A::TopLeft),
      pick(in, 7, "CSW", 12, "SW", A::TopRight),
      slot(t[2], "E", A::TopLeft), ctr, slot(t[4], "W", A::TopRight),
      pick(in, 6, "CNE", 10, "NE", A::BottomLeft), slot(t[1], "N", A::BottomLeft),
      pick(in, 5, "CNW", 9, "NW", A::BottomRight)};
  return grid;
}

[[nodiscard]] std::optional<TooltipSpatialGrid>
buildSideCornersGrid(const std::array<uint32_t, 13> &tiles,
                     bool alignOuter = true) {
  if (!hasInnerCorners(tiles)) return std::nullopt;
  struct CornerSpec { size_t idx; std::string_view tag; A anc; };
  static constexpr std::array<CornerSpec, 4> kDiag{
      {{11, "SE", A::TopLeft}, {12, "SW", A::TopRight},
       {10, "NE", A::BottomLeft}, {9, "NW", A::BottomRight}}};
  static constexpr std::array<CornerSpec, 4> kInner{
      {{5, "CNW", A::TopLeft}, {6, "CNE", A::TopRight},
       {7, "CSW", A::BottomLeft}, {8, "CSE", A::BottomRight}}};

  TooltipSpatialGrid grid{.cols = 1, .rows = 4, .dockRightOfPrevious = true,
                          .fitToPreviousHeight = true};
  if (!hasDiagCorners(tiles)) {
    grid.slots.assign(4, TooltipTileSlot{.renderEmptySlot = true});
    return grid;
  }
  for (const auto &c : (alignOuter ? kDiag : kInner)) {
    grid.slots.push_back(slot(tiles[c.idx], c.tag, c.anc));
  }
  return grid;
}

[[nodiscard]] std::optional<TooltipCompositePreview> buildWallLayoutComposite(
    const std::array<uint32_t, 17> &w,
    const std::array<TooltipSpriteSpan, 17> &spans) {
  if (w[0] == 0 && w[3] == 0 && w[5] == 0 && w[10] == 0 && w[12] == 0) {
    return std::nullopt;
  }
  struct RoomSlot { int x; int y; size_t primary; size_t fallback; };
  static constexpr std::array<RoomSlot, 8> kPerimeter{{
      {0, 0, 12, 0}, {1, 0, 6, 6}, {2, 0, 10, 6},
      {0, 1, 9, 9},                {2, 1, 9, 9},
      {0, 2, 5, 9},  {1, 2, 6, 6}, {2, 2, 3, 3},
  }};
  TooltipCompositePreview raw;
  for (const RoomSlot &s : kPerimeter) {
    const size_t idx = (w[s.primary] != 0) ? s.primary : s.fallback;
    if (w[idx] == 0) continue;
    raw.cells.push_back(TooltipCompositeCell{
        s.x, s.y, w[idx], std::max(1, spans[idx].x), std::max(1, spans[idx].y),
        0, spans[idx].offsetX, spans[idx].offsetY});
  }
  return raw.cells.empty() ? std::nullopt
                           : std::optional(normalizeCompositeCells(raw));
}

[[nodiscard]] std::optional<TooltipSpatialGrid>
buildWallLinearGrid(const std::array<uint32_t, 17> &w) {
  static constexpr std::array<std::pair<size_t, std::string_view>, 3> kSpecs{
      {{6, "H"}, {9, "V"}, {16, ""}}};
  std::vector<TooltipTileSlot> slots;
  for (const auto &[idx, tag] : kSpecs) {
    if (w[idx] != 0) slots.push_back(slot(w[idx], tag, A::TopLeft));
  }
  return finalizeLinearGrid("Wall Pieces", std::move(slots));
}

[[nodiscard]] std::optional<TooltipSpatialGrid>
buildAlignedBorderGrid(const std::array<uint32_t, 14> &c, std::string_view title) {
  if (!anyNonZero(c)) return std::nullopt;
  std::array<uint32_t, 13> bp{};
  std::copy_n(c.begin(), 13, bp.begin());
  const bool hasNs = (c[1] != 0 || c[3] != 0);
  const bool hasEw = (c[2] != 0 || c[4] != 0);
  if (!hasDiagCorners(bp) && hasInnerCorners(bp)) {
    if (hasNs && !hasEw) {
      return TooltipSpatialGrid{.title = std::string(title), .cols = 3, .rows = 2,
          .slots = {slot(c[8], "CSE", A::TopLeft), slot(c[3], "S", A::TopLeft),
                    slot(c[7], "CSW", A::TopRight), slot(c[6], "CNE", A::BottomLeft),
                    slot(c[1], "N", A::BottomLeft), slot(c[5], "CNW", A::BottomRight)}};
    }
    if (hasEw && !hasNs) {
      return TooltipSpatialGrid{.title = std::string(title), .cols = 2, .rows = 3,
          .slots = {slot(c[8], "CSE", A::TopLeft), slot(c[7], "CSW", A::TopRight),
                    slot(c[2], "E", A::TopLeft), slot(c[4], "W", A::TopRight),
                    slot(c[6], "CNE", A::BottomLeft), slot(c[5], "CNW", A::BottomRight)}};
    }
  }
  return build3x3BorderGrid(std::string(title), bp, c[13], "Ctr", true, true);
}

[[nodiscard]] std::optional<TooltipSpatialGrid>
buildTableHorizontalGrid(const std::array<uint32_t, 7> &t) {
  if (t[3] == 0 && t[4] == 0 && t[2] == 0) return std::nullopt;
  return TooltipSpatialGrid{.title = "Table Layout", .cols = 3, .rows = 1,
      .slots = {slot(t[3], "W", A::TopLeft), slot(t[4], "H", A::TopLeft),
                slot(t[2], "E", A::TopLeft)}};
}

[[nodiscard]] std::optional<TooltipSpatialGrid>
buildTableVerticalGrid(const std::array<uint32_t, 7> &t, bool dockRight) {
  if (t[0] == 0 && t[5] == 0 && t[1] == 0) return std::nullopt;
  return TooltipSpatialGrid{
      .title = dockRight ? std::string{} : std::string("Table Layout"),
      .cols = 1, .rows = 3, .dockRightOfPrevious = dockRight,
      .fitToPreviousHeight = false,
      .slots = {slot(t[0], "N", A::TopLeft), slot(t[5], "V", A::TopLeft),
                slot(t[1], "S", A::TopLeft)}};
}

[[nodiscard]] bool compositeCellsEqual(const TooltipCompositePreview &a,
                                       const TooltipCompositePreview &b) {
  if (a.cells.size() != b.cells.size()) return false;
  for (size_t i = 0; i < a.cells.size(); ++i) {
    const auto &ca = a.cells[i], &cb = b.cells[i];
    if (ca.x != cb.x || ca.y != cb.y || ca.z != cb.z ||
        ca.itemId != cb.itemId || ca.spanX != cb.spanX || ca.spanY != cb.spanY) {
      return false;
    }
  }
  return true;
}

void appendUniqueDoodadComposites(std::span<const TooltipCompositePreview> raw,
                                  TooltipCardData &card) {
  std::vector<TooltipCompositePreview> uniqueComps;
  for (const TooltipCompositePreview &comp : raw) {
    TooltipCompositePreview norm = normalizeCompositeCells(comp);
    if (norm.cells.empty()) continue;
    const bool seen = std::ranges::any_of(uniqueComps, [&](const auto &e) {
      return compositeCellsEqual(e, norm);
    });
    if (!seen) uniqueComps.push_back(std::move(norm));
  }
  std::ranges::stable_sort(uniqueComps, [](const auto &a, const auto &b) {
    const auto [aw, ah] = computeCompositeSize(a);
    const auto [bw, bh] = computeCompositeSize(b);
    return (aw * ah) > (bw * bh);
  });
  const size_t shown = std::min(uniqueComps.size(), kMaxDoodadComposites);
  card.compositesTitle = (shown > 1) ? "Composites" : "Composite";
  card.composites.reserve(shown);
  for (size_t i = 0; i < shown; ++i) card.composites.push_back(std::move(uniqueComps[i]));
}

} // namespace

TooltipCompositeBoundsF
computeCompositeBoundsF(const TooltipCompositePreview &comp) noexcept {
  bool hasAny = false;
  float minX = 0.0f, minY = 0.0f, maxX = 1.0f, maxY = 1.0f;
  for (const TooltipCompositeCell &cell : comp.cells) {
    if (cell.itemId == 0) continue;
    const float sx = static_cast<float>(std::max(1, cell.spanX));
    const float sy = static_cast<float>(std::max(1, cell.spanY));
    const float left = static_cast<float>(cell.x) - (sx - 1.0f) -
                       static_cast<float>(cell.offsetX) / 32.0f;
    const float top = static_cast<float>(cell.y) - (sy - 1.0f) -
                      static_cast<float>(cell.offsetY) / 32.0f;
    minX = hasAny ? std::min(minX, left) : left;
    minY = hasAny ? std::min(minY, top) : top;
    maxX = hasAny ? std::max(maxX, left + sx) : (left + sx);
    maxY = hasAny ? std::max(maxY, top + sy) : (top + sy);
    hasAny = true;
  }
  if (!hasAny) return {};
  return {minX, minY, std::max(1.0f, maxX - minX), std::max(1.0f, maxY - minY)};
}

namespace TooltipDetail {

void populateBrushVisualGrids(const TooltipBrushFacts &input,
                              TooltipCardData &card) {
  if (input.defaultAutoborder.has_value()) {
    card.spatialGrids.push_back(build3x3BorderGrid(
        "Default Autoborder", *input.defaultAutoborder, input.primaryItemId,
        "Base", true, true, input.defaultAutoborderOuter));
    if (auto c = buildSideCornersGrid(*input.defaultAutoborder,
                                      input.defaultAutoborderOuter)) {
      card.spatialGrids.push_back(std::move(*c));
    }
  }
  if (input.optionalBorder.has_value() && anyNonZero(*input.optionalBorder)) {
    card.spatialGrids.push_back(build3x3BorderGrid(
        "Optional Border", *input.optionalBorder, 0, {}, false, false));
  }
  if (auto wc = buildWallLayoutComposite(input.wallAlignments, input.wallAlignmentSpans)) {
    card.wallLayoutComposite = std::move(wc);
  } else if (auto wg = buildWallLinearGrid(input.wallAlignments)) {
    card.spatialGrids.push_back(std::move(*wg));
  }
  if (!input.wallDoors.empty()) {
    TooltipSpatialGrid doors{.title = "Doors", .rows = 1};
    appendCappedSlots(input.wallDoors, kMaxDoorSlots, doors.slots);
    doors.cols = static_cast<int>(doors.slots.size());
    card.spatialGrids.push_back(std::move(doors));
  }
  const std::string_view layoutTitle =
      (input.accent == TooltipCardAccent::Border) ? "Border Layout"
                                                  : "Carpet Layout";
  if (auto cg = buildAlignedBorderGrid(input.alignedBorderItems, layoutTitle)) {
    const bool strip = (cg->cols != 3 || cg->rows != 3);
    card.spatialGrids.push_back(std::move(*cg));
    if (!strip) {
      std::array<uint32_t, 13> alignedCorners{};
      std::copy_n(input.alignedBorderItems.begin(), 13, alignedCorners.begin());
      if (auto c = buildSideCornersGrid(alignedCorners)) card.spatialGrids.push_back(std::move(*c));
    }
  }
  auto tableH = buildTableHorizontalGrid(input.tableAlignments);
  const bool hasTableH = tableH.has_value();
  if (tableH) card.spatialGrids.push_back(std::move(*tableH));
  if (auto tv = buildTableVerticalGrid(input.tableAlignments, hasTableH)) {
    card.spatialGrids.push_back(std::move(*tv));
  }

  const bool hasDirectionalGrids =
      !card.spatialGrids.empty() || card.wallLayoutComposite.has_value();
  if (hasDirectionalGrids) {
    if (input.variantIds.size() > 1) {
      card.variantsTitle = (input.accent == TooltipCardAccent::Ground)
                               ? "Ground Variants" : "Variants";
      appendGroundVariantsRow(input.variantIds, card.variantSlots);
      card.variantCols = 4;
    }
  } else if (!input.doodadComposites.empty()) {
    if (!input.doodadSingleIds.empty()) {
      card.variantsTitle = "Items";
      appendDoodadItemsGrid(input.doodadSingleIds, card.variantCols, card.variantSlots);
    }
    appendUniqueDoodadComposites(input.doodadComposites, card);
  } else if (input.variantIds.size() > 1 ||
             (!input.variantIds.empty() && input.variantIds.front() != input.primaryItemId)) {
    card.variantsTitle = "Items";
    appendDoodadItemsGrid(input.variantIds, card.variantCols, card.variantSlots);
  }

  if (auto g = buildRotateToGrid(input.rotateToIds)) card.spatialGrids.push_back(std::move(*g));
  if (auto g = buildDecayToGrid(input.decay)) card.spatialGrids.push_back(std::move(*g));
  card.twoColumn = !card.variantSlots.empty() || card.wallLayoutComposite.has_value() ||
                   !card.spatialGrids.empty() || !card.composites.empty();
}

void appendItemVisualGrids(std::span<const uint32_t> rotateToIds,
                           const TooltipDecaySummary &decay,
                           TooltipCardData &card) {
  if (auto g = buildRotateToGrid(rotateToIds)) card.spatialGrids.push_back(std::move(*g));
  if (auto g = buildDecayToGrid(decay)) card.spatialGrids.push_back(std::move(*g));
  card.twoColumn = !card.spatialGrids.empty();
}

} // namespace TooltipDetail
} // namespace MapEditor::UI
