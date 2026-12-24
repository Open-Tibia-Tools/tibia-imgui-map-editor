#pragma once

#include "Services/Map/Fill/IFillStrategy.h"
#include <memory>
#include <span>
#include <vector>

namespace MapEditor::Services::Map::Fill {

class FillStrategyRegistry {
public:
  FillStrategyRegistry() = default;
  ~FillStrategyRegistry() = default;

  FillStrategyRegistry(const FillStrategyRegistry &) = delete;
  FillStrategyRegistry &operator=(const FillStrategyRegistry &) = delete;
  FillStrategyRegistry(FillStrategyRegistry &&) noexcept = default;
  FillStrategyRegistry &operator=(FillStrategyRegistry &&) noexcept = default;

  void registerStrategy(std::unique_ptr<IFillStrategy> strategy);
  void registerDefaultStrategies();

  [[nodiscard]] const IFillStrategy *
  findStrategy(const ::MapEditor::Brushes::IBrush &brush) const noexcept;

  [[nodiscard]] bool
  supportsBrush(const ::MapEditor::Brushes::IBrush &brush) const noexcept;

  [[nodiscard]] FillPlan
  plan(const FillContext &ctx, const Domain::Position &cursorPos,
       std::span<const Domain::Position> selectionMask = {}) const;

  FillApplyResult apply(Domain::ChunkedMap &map,
                        Domain::History::HistoryManager &history,
                        const FillContext &ctx, const FillPlan &plan) const;

  FillApplyResult apply(Domain::ChunkedMap &map,
                        Domain::History::HistoryManager &history,
                        const FillContext &ctx, FillPlan &&plan) const;

private:
  std::vector<std::unique_ptr<IFillStrategy>> strategies_;
};

} // namespace MapEditor::Services::Map::Fill
