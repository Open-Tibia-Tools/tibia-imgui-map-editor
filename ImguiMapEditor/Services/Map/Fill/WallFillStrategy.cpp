#include "WallFillStrategy.h"

#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/WallBrush.h"
#include "Services/Map/Fill/FillRegionUtils.h"
#include "Services/Map/WallMaterialSwap.h"

namespace MapEditor::Services::Map::Fill {

namespace {
constexpr size_t kMaxWallSwapTiles = 4096;
} // namespace

bool WallFillStrategy::supports(const ::MapEditor::Brushes::IBrush &brush) const noexcept {
  return brush.getType() == ::MapEditor::Brushes::BrushType::Wall;
}

FillPlan WallFillStrategy::plan(
    const FillContext &ctx, const Domain::Position &cursorPos,
    std::span<const Domain::Position> selectionMask) const {
  FillPlan out;
  out.eraseMode = false;
  if (!ctx.map || !ctx.brush || !ctx.registry) {
    return out;
  }
  const auto *wallBrush =
      ::MapEditor::Brushes::asBrush<::MapEditor::Brushes::WallBrush>(ctx.brush);
  if (!wallBrush) {
    return out;
  }
  out.targetBrushName = wallBrush->getName();

  WallSwapPlan swapPlan;
  if (!selectionMask.empty()) {
    out.selectionMasked = true;
    const auto normalized = normalizeSelectionMask(selectionMask);
    if (!isCursorInsideSelectionMask(cursorPos, normalized)) {
      return out;
    }
    swapPlan = planWallMaterialSwapForPositions(
        *ctx.map, *ctx.registry, normalized, *wallBrush, ctx.seed,
        ctx.autoBorder, kMaxWallSwapTiles);
  } else {
    swapPlan = planWallMaterialSwap(*ctx.map, *ctx.registry, cursorPos,
                                    *wallBrush, ctx.seed, ctx.autoBorder,
                                    kMaxWallSwapTiles);
  }

  out.valid = swapPlan.valid;
  out.capped = swapPlan.capped;
  out.affectedPositions = std::move(swapPlan.componentPositions);
  out.diffs = std::move(swapPlan.diffs);

  if (out.valid && out.capped) {
    out.capWarning =
        "Wall swap stopped at the safety limit (4,096 tiles / 256-tile radius).";
  }
  return out;
}

FillApplyResult WallFillStrategy::apply(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const FillContext & /*ctx*/, const FillPlan &plan) const {
  return applyTileDiffFillPlan(map, history,
                               "Wall Swap: " + plan.targetBrushName, plan);
}

FillApplyResult WallFillStrategy::apply(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const FillContext & /*ctx*/, FillPlan &&plan) const {
  const std::string opName = "Wall Swap: " + plan.targetBrushName;
  return applyTileDiffFillPlan(map, history, opName, std::move(plan));
}

} // namespace MapEditor::Services::Map::Fill
