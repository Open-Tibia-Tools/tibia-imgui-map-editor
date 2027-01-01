#pragma once

#include "Domain/Position.h"
#include "Services/Autoborder/TileDiff.h"
#include <cstddef>
#include <cstdint>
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

enum class WallPushAxis : uint8_t {
  None = 0,
  Horizontal,
  Vertical
};

struct WallPushPullPlan {
  bool valid = false;
  bool hasMutation = false;
  bool clamped = false;
  WallPushAxis axis = WallPushAxis::None;
  Domain::Position origin{0, 0, 0};
  int32_t delta = 0;
  int32_t deltaX = 0;
  int32_t deltaY = 0;
  bool is2DCorner = false;
  size_t segmentLength = 0;
  size_t innerWidth = 0;
  std::vector<Domain::Position> removedPositions;
  std::vector<Domain::Position> placedPositions;
  Autoborder::TileDiffList diffs;
};

struct WallPushPullApplyResult {
  bool applied = false;
  std::vector<Domain::Position> changedPositions;
};

[[nodiscard]] const ::MapEditor::Brushes::WallBrush *
hasMovableWallAt(const Domain::ChunkedMap &map,
                 ::MapEditor::Brushes::BrushRegistry &registry,
                 const Domain::Position &pos);

[[nodiscard]] WallPushPullPlan planWallPushPull(
    const Domain::ChunkedMap &map, ::MapEditor::Brushes::BrushRegistry &registry,
    const Domain::Position &origin, const Domain::Position &cursor,
    WallPushAxis lockedAxis = WallPushAxis::None, bool autoBorder = true,
    uint32_t seed = 0, int32_t spanSizeX = 1, int32_t spanSizeY = 1);

WallPushPullApplyResult applyWallPushPull(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const WallPushPullPlan &plan, bool manageHistoryOp = true);

} // namespace MapEditor::Services::Map
