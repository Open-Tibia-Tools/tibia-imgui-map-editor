#include "FillStrategyRegistry.h"

#include "Brushes/Core/IBrush.h"
#include "Services/Map/Fill/GroundFillStrategy.h"
#include "Services/Map/Fill/RoomOverlayFillStrategy.h"
#include "Services/Map/Fill/ScatterEraseFillStrategies.h"
#include "Services/Map/Fill/SurfaceFillStrategies.h"
#include "Services/Map/Fill/WallFillStrategy.h"

namespace MapEditor::Services::Map::Fill {

void FillStrategyRegistry::registerStrategy(
    std::unique_ptr<IFillStrategy> strategy) {
  if (strategy) {
    strategies_.push_back(std::move(strategy));
  }
}

void FillStrategyRegistry::registerDefaultStrategies() {
  registerStrategy(std::make_unique<GroundFillStrategy>());
  registerStrategy(std::make_unique<WallFillStrategy>());
  registerStrategy(std::make_unique<RoomOverlayFillStrategy>());
  registerStrategy(std::make_unique<CarpetTableFillStrategy>());
  registerStrategy(std::make_unique<WallDecorationFillStrategy>());
  registerStrategy(std::make_unique<DoodadFillStrategy>());
  registerStrategy(std::make_unique<EraserFillStrategy>());
}

const IFillStrategy *
FillStrategyRegistry::findStrategy(
    const ::MapEditor::Brushes::IBrush &brush) const noexcept {
  for (const auto &strategy : strategies_) {
    if (strategy && strategy->supports(brush)) {
      return strategy.get();
    }
  }
  return nullptr;
}

bool FillStrategyRegistry::supportsBrush(
    const ::MapEditor::Brushes::IBrush &brush) const noexcept {
  return findStrategy(brush) != nullptr;
}

FillPlan FillStrategyRegistry::plan(
    const FillContext &ctx, const Domain::Position &cursorPos,
    std::span<const Domain::Position> selectionMask) const {
  if (!ctx.map || !ctx.brush) {
    return {};
  }
  const auto *strategy = findStrategy(*ctx.brush);
  if (!strategy) {
    return {};
  }
  return strategy->plan(ctx, cursorPos, selectionMask);
}

FillApplyResult FillStrategyRegistry::apply(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const FillContext &ctx, const FillPlan &plan) const {
  if (!ctx.brush || !plan.valid) {
    return {};
  }
  const auto *strategy = findStrategy(*ctx.brush);
  if (!strategy) {
    return {};
  }
  return strategy->apply(map, history, ctx, plan);
}

FillApplyResult FillStrategyRegistry::apply(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const FillContext &ctx, FillPlan &&plan) const {
  if (!ctx.brush || !plan.valid) {
    return {};
  }
  const auto *strategy = findStrategy(*ctx.brush);
  if (!strategy) {
    return {};
  }
  return strategy->apply(map, history, ctx, std::move(plan));
}

} // namespace MapEditor::Services::Map::Fill
