#pragma once

#include "Brushes/Core/IBrush.h"
#include "Domain/Position.h"
#include <cstdint>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
class Tile;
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

struct FloorBelowTileDiff {
  Domain::Position position;
  std::unique_ptr<Domain::Tile> after;
  bool inFootprint = false;
};

struct FloorBelowPlanOptions {
  int offsetX = 0;
  int offsetY = 0;
  bool autoBorder = true;
  uint32_t seedNonce = 0;
};

struct FloorBelowPlan {
  std::vector<Domain::Position> currentPositions;
  std::vector<Domain::Position> belowPositions;
  std::vector<FloorBelowTileDiff> belowDiffs;
  std::mt19937 rngAfterBelow;
};

[[nodiscard]] bool shouldDrawOnFloorBelow(
    const IBrush *brush, const Services::BrushSettingsService *settings,
    uint32_t modifiers, bool eraseMode) noexcept;

[[nodiscard]] uint32_t buildFloorBelowRngSeed(
    const IBrush &brush, const DrawContext &ctx,
    std::span<const Domain::Position> sortedBelowPositions,
    uint32_t seedNonce = 0) noexcept;

/**
 * Pure floor-below ground planner shared by preview and commit.
 * Simulates z+1 placement and optional 3x3 re-bordering on a local scratch map
 * without mutating `map`, guaranteeing bit-for-bit RNG and tile parity.
 */
[[nodiscard]] std::optional<FloorBelowPlan> planGroundFloorBelow(
    const Domain::ChunkedMap &map, const BrushRegistry *registry,
    const GroundBrush &brush,
    std::span<const Domain::Position> footprintTiles, const DrawContext &ctx,
    const FloorBelowPlanOptions &options);

bool applyGroundFloorBelow(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const BrushRegistry *registry, const GroundBrush &brush,
    std::span<const Domain::Position> footprintTiles, const DrawContext &ctx,
    int offsetX, int offsetY, bool autoBorder,
    std::vector<Domain::Position> &mutatedOut, uint32_t seedNonce = 0);

} // namespace MapEditor::Brushes
