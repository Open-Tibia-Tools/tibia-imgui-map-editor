#pragma once

#include "Domain/Position.h"
#include <span>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
}

namespace MapEditor::Brushes {

struct DoodadRedoBorderTouch {
  Domain::Position position;
  bool placedGround = false;
  bool placedWall = false;
};

[[nodiscard]] bool
isDoodadPositionInBounds(const Domain::Position &position,
                         const Domain::ChunkedMap *map) noexcept;

[[nodiscard]] std::vector<Domain::Position>
buildDoodadRedoBorderPositions(std::span<const DoodadRedoBorderTouch> touches,
                               const Domain::ChunkedMap *map = nullptr);

} // namespace MapEditor::Brushes
