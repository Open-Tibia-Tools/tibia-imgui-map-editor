#include "WaypointBrush.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Tile.h"
#include "Utils/AsciiStringUtils.h"
#include <optional>
#include <spdlog/spdlog.h>

namespace MapEditor::Brushes {

WaypointBrush::WaypointBrush() = default;

bool WaypointBrush::hasVoidUndrawTarget(
    const Domain::ChunkedMap &map, const Domain::Position &pos) const noexcept {
  return map.getWaypointAt(pos) != nullptr;
}

bool WaypointBrush::canDraw(const Domain::ChunkedMap &map,
                            const Domain::Position &pos) const {
  if (waypointName_.empty()) {
    return false;
  }
  if (pos.x <= 0 || pos.y <= 0 || pos.z < Config::Map::MIN_FLOOR ||
      pos.z > Config::Map::MAX_FLOOR) {
    return false;
  }
  if (map.getWidth() > 0 && pos.x > static_cast<int32_t>(map.getWidth())) {
    return false;
  }
  if (map.getHeight() > 0 && pos.y > static_cast<int32_t>(map.getHeight())) {
    return false;
  }
  return map.getTile(pos) != nullptr;
}

bool WaypointBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                         const DrawContext &ctx) {
  if (!tile || waypointName_.empty()) {
    return false;
  }

  const Domain::Position pos = tile->getPosition();
  if (pos.x <= 0 || pos.y <= 0 || pos.z < Config::Map::MIN_FLOOR ||
      pos.z > Config::Map::MAX_FLOOR) {
    return false;
  }
  if ((map.getWidth() > 0 && pos.x > static_cast<int32_t>(map.getWidth())) ||
      (map.getHeight() > 0 && pos.y > static_cast<int32_t>(map.getHeight()))) {
    return false;
  }

  const auto *existing = map.getWaypointByName(waypointName_);
  if (existing && existing->position == pos &&
      existing->name == waypointName_) {
    if (tile->getWaypointBrushId() != ctx.ownerBrushId) {
      tile->setWaypointBrushId(ctx.ownerBrushId);
      map.markChanged();
      return true;
    }
    return false;
  }

  std::optional<Domain::Position> oldPos;
  if (existing && existing->position.x > 0 && existing->position.y > 0 &&
      existing->position != pos) {
    oldPos = existing->position;
  }

  if (const auto *occupant = map.getWaypointAt(pos);
      occupant && !Utils::equalsIgnoreCaseAscii(occupant->name, waypointName_)) {
    map.removeWaypointAt(pos);
  }

  if (!map.upsertWaypoint(waypointName_, pos)) {
    return false;
  }

  if (oldPos.has_value()) {
    if (auto *previousTile = map.getTile(*oldPos)) {
      previousTile->setWaypointBrushId(InvalidBrushId);
    }
  }

  tile->setWaypointBrushId(ctx.ownerBrushId);

  spdlog::trace("[WaypointBrush] Set waypoint '{}' at ({},{},{})",
                waypointName_, pos.x, pos.y, pos.z);

  map.markChanged();
  return true;
}

bool WaypointBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  if (!tile) {
    return false;
  }

  const bool removed = map.removeWaypointAt(tile->getPosition());
  tile->setWaypointBrushId(InvalidBrushId);

  if (removed) {
    spdlog::trace("[WaypointBrush] Removed waypoint from ({},{},{})",
                  tile->getPosition().x, tile->getPosition().y,
                  tile->getPosition().z);
    map.markChanged();
  }
  return removed;
}

} // namespace MapEditor::Brushes
