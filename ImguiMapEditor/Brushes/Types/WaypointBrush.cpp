#include "WaypointBrush.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Tile.h"
#include <cctype>
#include <optional>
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

void WaypointBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                         const DrawContext &ctx) {
  if (!tile || waypointName_.empty()) {
    return;
  }

  const Domain::Position pos = tile->getPosition();
  if (pos.x <= 0 || pos.y <= 0 || pos.z < Config::Map::MIN_FLOOR ||
      pos.z > Config::Map::MAX_FLOOR) {
    return;
  }
  if ((map.getWidth() > 0 && pos.x > static_cast<int32_t>(map.getWidth())) ||
      (map.getHeight() > 0 && pos.y > static_cast<int32_t>(map.getHeight()))) {
    return;
  }

  const auto *existing = map.getWaypointByName(waypointName_);
  if (existing && existing->position == pos &&
      existing->name == waypointName_) {
    if (tile->getWaypointBrushId() != ctx.ownerBrushId) {
      tile->setWaypointBrushId(ctx.ownerBrushId);
    }
    return;
  }

  std::optional<Domain::Position> oldPos;
  if (existing && existing->position.x > 0 && existing->position.y > 0 &&
      existing->position != pos) {
    oldPos = existing->position;
  }

  if (const auto *occupant = map.getWaypointAt(pos);
      occupant && !equalsIgnoreCaseAscii(occupant->name, waypointName_)) {
    map.removeWaypointAt(pos);
  }

  if (!map.upsertWaypoint(waypointName_, pos)) {
    return;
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
