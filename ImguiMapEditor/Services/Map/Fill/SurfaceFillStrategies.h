#pragma once

#include "Brushes/Core/IBrush.h"
#include "Services/Map/Fill/IFillStrategy.h"

namespace MapEditor::Domain {
class Tile;
}

namespace MapEditor::Brushes {
class BrushRegistry;
}

namespace MapEditor::Services::Map::Fill {

[[nodiscard]] const ::MapEditor::Brushes::IBrush *resolveTopSurfaceBrush(
    const Domain::Tile *tile,
    const ::MapEditor::Brushes::BrushRegistry &registry,
    ::MapEditor::Brushes::BrushType brushType);

[[nodiscard]] bool
hasDrawableSurfaceItems(const ::MapEditor::Brushes::IBrush &brush) noexcept;

[[nodiscard]] bool tileHasExactSurfaceBrush(
    const Domain::Tile *tile, const ::MapEditor::Brushes::IBrush &brush,
    const ::MapEditor::Brushes::BrushRegistry &registry);

class CarpetTableFillStrategy final : public IFillStrategy {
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

class WallDecorationFillStrategy final : public IFillStrategy {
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
