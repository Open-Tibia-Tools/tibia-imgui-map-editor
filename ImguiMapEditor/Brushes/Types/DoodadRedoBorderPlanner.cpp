#include "DoodadRedoBorderPlanner.h"

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include <unordered_set>

namespace MapEditor::Brushes {

namespace {

void appendUnique(std::vector<Domain::Position> &positions,
                  std::unordered_set<Domain::Position> &seen,
                  const Domain::Position &position,
                  const Domain::ChunkedMap *map) {
  if (!isDoodadPositionInBounds(position, map)) {
    return;
  }
  if (seen.insert(position).second) {
    positions.push_back(position);
  }
}

void appendGroundRedoPositions(std::vector<Domain::Position> &positions,
                               std::unordered_set<Domain::Position> &seen,
                               const Domain::Position &center,
                               const Domain::ChunkedMap *map) {
  for (int32_t dy = -1; dy <= 1; ++dy) {
    for (int32_t dx = -1; dx <= 1; ++dx) {
      appendUnique(positions, seen,
                   {center.x + dx, center.y + dy, center.z}, map);
    }
  }
}

void appendWallRedoPositions(std::vector<Domain::Position> &positions,
                             std::unordered_set<Domain::Position> &seen,
                             const Domain::Position &center,
                             const Domain::ChunkedMap *map) {
  appendUnique(positions, seen, {center.x, center.y - 1, center.z}, map);
  appendUnique(positions, seen, {center.x - 1, center.y, center.z}, map);
  appendUnique(positions, seen, {center.x + 1, center.y, center.z}, map);
  appendUnique(positions, seen, {center.x, center.y + 1, center.z}, map);
}

} // namespace

bool isDoodadPositionInBounds(const Domain::Position &position,
                              const Domain::ChunkedMap *map) noexcept {
  if (position.z < Config::Map::MIN_FLOOR ||
      position.z > Config::Map::MAX_FLOOR) {
    return false;
  }
  if (position.x < 0 || position.y < 0) {
    return false;
  }
  if (map && map->getWidth() > 0 && map->getHeight() > 0) {
    if (position.x >= static_cast<int32_t>(map->getWidth()) ||
        position.y >= static_cast<int32_t>(map->getHeight())) {
      return false;
    }
  }
  return true;
}

std::vector<Domain::Position>
buildDoodadRedoBorderPositions(std::span<const DoodadRedoBorderTouch> touches,
                               const Domain::ChunkedMap *map) {
  std::vector<Domain::Position> positions;
  positions.reserve(touches.size() * 5);
  std::unordered_set<Domain::Position> seen;
  seen.reserve(touches.size() * 5);

  for (const auto &touch : touches) {
    appendUnique(positions, seen, touch.position, map);

    if (touch.placedGround) {
      appendGroundRedoPositions(positions, seen, touch.position, map);
    }
    if (touch.placedWall) {
      appendWallRedoPositions(positions, seen, touch.position, map);
    }
  }

  return positions;
}

} // namespace MapEditor::Brushes
