#pragma once

#include "Services/Map/Fill/IFillStrategy.h"

namespace MapEditor::Services::Map::Fill {

[[nodiscard]] uint32_t roomOverlayColorArgb(
    const ::MapEditor::Brushes::IBrush &brush, bool eraseMode) noexcept;

class RoomOverlayFillStrategy final : public IFillStrategy {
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
