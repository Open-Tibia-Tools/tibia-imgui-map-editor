#pragma once

#include "Brushes/Core/IBrush.h"
#include "Domain/Position.h"
#include <cstdint>
#include <span>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
namespace History {
class HistoryManager;
}
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class BrushSettingsService;
}

namespace MapEditor::Brushes {

class BrushRegistry;
class GroundBrush;

[[nodiscard]] bool shouldDrawOnFloorBelow(
    const IBrush *brush, const Services::BrushSettingsService *settings,
    uint32_t modifiers, bool eraseMode) noexcept;

[[nodiscard]] uint32_t buildFloorBelowRngSeed(
    const IBrush &brush, const DrawContext &ctx,
    std::span<const Domain::Position> sortedBelowPositions,
    uint32_t seedNonce = 0) noexcept;

bool applyGroundFloorBelow(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const BrushRegistry *registry, const GroundBrush &brush,
    const std::vector<Domain::Position> &footprintTiles, const DrawContext &ctx,
    int offsetX, int offsetY, bool autoBorder,
    std::vector<Domain::Position> &mutatedOut, uint32_t seedNonce = 0);

} // namespace MapEditor::Brushes
