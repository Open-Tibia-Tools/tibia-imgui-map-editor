#pragma once

#include "Services/Map/Fill/IFillStrategy.h"

namespace MapEditor::Domain {
class Tile;
}

namespace MapEditor::Brushes {
class BrushRegistry;
}

namespace MapEditor::Services::Map::Fill {

[[nodiscard]] bool resolveTopEraserTarget(
    const Domain::Tile *tile,
    const ::MapEditor::Brushes::BrushRegistry *registry, bool leaveUnique,
    bool superErase, uint32_t &outItemId, bool &outIsGround);

class DoodadFillStrategy final : public IFillStrategy {
public:
  [[nodiscard]] bool
  supports(const ::MapEditor::Brushes::IBrush &brush) const noexcept override;

  [[nodiscard]] FillPlan
  plan(const FillContext &ctx, const Domain::Position &cursorPos,
       std::span<const Domain::Position> selectionMask) const override;

  FillApplyResult apply(Domain::ChunkedMap &map,
                        Domain::History::HistoryManager &history,
                        const FillContext &ctx,
                        const FillPlan &plan) const override;

  FillApplyResult apply(Domain::ChunkedMap &map,
                        Domain::History::HistoryManager &history,
                        const FillContext &ctx,
                        FillPlan &&plan) const override;
};

class EraserFillStrategy final : public IFillStrategy {
public:
  [[nodiscard]] bool
  supports(const ::MapEditor::Brushes::IBrush &brush) const noexcept override;

  [[nodiscard]] FillPlan
  plan(const FillContext &ctx, const Domain::Position &cursorPos,
       std::span<const Domain::Position> selectionMask) const override;

  FillApplyResult apply(Domain::ChunkedMap &map,
                        Domain::History::HistoryManager &history,
                        const FillContext &ctx,
                        const FillPlan &plan) const override;

  FillApplyResult apply(Domain::ChunkedMap &map,
                        Domain::History::HistoryManager &history,
                        const FillContext &ctx,
                        FillPlan &&plan) const override;
};

} // namespace MapEditor::Services::Map::Fill
