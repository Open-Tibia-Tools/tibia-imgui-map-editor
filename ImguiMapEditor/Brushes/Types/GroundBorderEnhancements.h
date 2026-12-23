#pragma once

#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Enums/BrushEnums.h"
#include <array>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace MapEditor::Services {
class ClientDataService;
}

namespace MapEditor::Brushes {

class GroundBrush;

inline constexpr int kVoidInnerZOrder = std::numeric_limits<int>::min();

struct GroundBorderClusterSource {
  const BorderBlock *block = nullptr;
  const GroundBrush *ownerBrush = nullptr;
};

struct GroundBorderCluster {
  TileNeighbor alignment = TileNeighbor::None;
  int zOrder = 0;
  const BorderBlock *block = nullptr;
  const GroundBrush *ownerBrush = nullptr;
  std::vector<GroundBorderClusterSource> sourceBlocks;
};

/**
 * Curved U-shape & 1x1 island diagonal resolver: replaces boxy 3-cardinal
 * U-shapes and 4-cardinal islands with smooth paired diagonal borders when the
 * border block defines the required diagonals.
 */
[[nodiscard]] bool tryResolveCurvedNarrowEdges(
    const BorderBlock &block, TileNeighbor alignment,
    std::array<EdgeType, 4> &outEdges, uint8_t &outCount,
    const Services::ClientDataService *clientData = nullptr,
    const GroundBrush *ownerBrush = nullptr,
    std::span<const GroundBorderClusterSource> extraSources = {}) noexcept;

/**
 * Unconditional post-cluster pass for narrow-geometry collision reduction
 * (3+ cardinal multi-terrain squeezes and partial no-diagonal border blocks).
 */
void applySmartBorderClusterEnhancements(
    std::vector<GroundBorderCluster> &clusters);

} // namespace MapEditor::Brushes
