#pragma once

#include "Domain/Position.h"
#include "Services/Autoborder/TileDiff.h"
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace MapEditor::Brushes {
class BrushRegistry;
class WallBrush;
} // namespace MapEditor::Brushes

namespace MapEditor::Domain {
class ChunkedMap;
namespace History {
class HistoryManager;
}
} // namespace MapEditor::Domain

namespace MapEditor::Services::Map {

struct WallComponentResult {
  const ::MapEditor::Brushes::WallBrush *sourceBrush = nullptr;
  std::vector<Domain::Position> positions;
  bool capped = false;
};

struct WallSwapPlan {
  bool valid = false;
  bool capped = false;
  const ::MapEditor::Brushes::WallBrush *sourceBrush = nullptr;
  const ::MapEditor::Brushes::WallBrush *targetBrush = nullptr;
  std::vector<Domain::Position> componentPositions;
  Autoborder::TileDiffList diffs;
  size_t swappedWalls = 0;
  size_t swappedDoors = 0;
  size_t preservedUnmappedDoors = 0;
};

struct WallSwapApplyResult {
  bool applied = false;
  bool capped = false;
  size_t swappedTiles = 0;
  size_t swappedDoors = 0;
  std::vector<Domain::Position> changedPositions;
};

[[nodiscard]] WallComponentResult collectConnectedWallComponent(
    const Domain::ChunkedMap &map,
    const ::MapEditor::Brushes::BrushRegistry &registry,
    const Domain::Position &startPos,
    const ::MapEditor::Brushes::WallBrush &targetBrush,
    size_t maxTiles = 4096);

[[nodiscard]] WallSwapPlan planWallMaterialSwap(
    const Domain::ChunkedMap &map,
    const ::MapEditor::Brushes::BrushRegistry &registry,
    const Domain::Position &startPos,
    const ::MapEditor::Brushes::WallBrush &targetBrush,
    uint32_t seed = 0, bool autoBorder = true, size_t maxTiles = 4096);

[[nodiscard]] WallSwapPlan planWallMaterialSwapForPositions(
    const Domain::ChunkedMap &map,
    const ::MapEditor::Brushes::BrushRegistry &registry,
    std::span<const Domain::Position> positions,
    const ::MapEditor::Brushes::WallBrush &targetBrush, uint32_t seed = 0,
    bool autoBorder = true, size_t maxTiles = 4096);

WallSwapApplyResult applyWallMaterialSwap(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const WallSwapPlan &plan);

} // namespace MapEditor::Services::Map
