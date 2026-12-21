#include "WaypointBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Tile.h"
#include <cctype>
#include <spdlog/spdlog.h>
#include <string_view>

namespace MapEditor::Brushes {
namespace {

bool equalsIgnoreCaseAscii(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size()) {
    return false;
  }
  for (size_t i = 0; i < a.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) !=
        std::tolower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return true;
}

} // namespace

WaypointBrush::WaypointBrush() = default;

void WaypointBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                         const DrawContext &ctx) {
  if (!tile || waypointName_.empty()) {
    return;
  }

  const Domain::Position pos = tile->getPosition();
  if (const auto *existing = map.getWaypointByName(waypointName_)) {
    if (existing->position.x > 0 && existing->position.y > 0 &&
        existing->position != pos) {
      if (auto *previousTile = map.getTile(existing->position)) {
        previousTile->setWaypointBrushId(InvalidBrushId);
      }
    }
  }

  if (const auto *occupant = map.getWaypointAt(pos);
      occupant && !equalsIgnoreCaseAscii(occupant->name, waypointName_)) {
    map.removeWaypointAt(pos);
  }

  map.upsertWaypoint(waypointName_, pos);
  tile->setWaypointBrushId(ctx.ownerBrushId);

  spdlog::trace("[WaypointBrush] Set waypoint '{}' at ({},{},{})",
                waypointName_, pos.x, pos.y, pos.z);

  map.markChanged();
}

void WaypointBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  if (!tile) {
    return;
  }

  const bool removed = map.removeWaypointAt(tile->getPosition());
  tile->setWaypointBrushId(InvalidBrushId);

  if (removed) {
    spdlog::trace("[WaypointBrush] Removed waypoint from ({},{},{})",
                  tile->getPosition().x, tile->getPosition().y,
                  tile->getPosition().z);
    map.markChanged();
  }
}

} // namespace MapEditor::Brushes
