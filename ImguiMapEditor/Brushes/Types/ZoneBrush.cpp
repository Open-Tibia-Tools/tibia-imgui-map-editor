#include "ZoneBrush.h"

#include "Domain/ChunkedMap.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Tile.h"
#include "Services/Zones/IZoneToolBehavior.h"
#include "Services/Zones/ZoneToolRegistry.h"

namespace MapEditor::Brushes {

void ZoneBrush::setZoneId(uint16_t zoneId, std::string label) {
  activeZoneId_ = zoneId;
  if (!label.empty()) {
    name_ = "Zone: " + std::move(label);
  } else if (zoneId == 0) {
    name_ = "Zone (Clear)";
  } else {
    name_ = "Zone " + std::to_string(zoneId);
  }
}

bool ZoneBrush::hasVoidUndrawTarget(const Domain::ChunkedMap &map,
                                    const Domain::Position &pos) const noexcept {
  const auto *store = map.getZoneStore();
  return store != nullptr && store->hasDataAt(pos);
}

bool ZoneBrush::canDraw(const Domain::ChunkedMap &map,
                        const Domain::Position &pos) const {
  if (!toolRegistry_) {
    return false;
  }
  const auto &sys = map.getFormatProfile().zone_system_id;
  if (sys.empty()) {
    return false;
  }
  auto *tool = toolRegistry_->find(sys);
  if (!tool) {
    return false;
  }
  tool->setActiveZoneId(activeZoneId_);
  return tool->canDraw(map, pos);
}

bool ZoneBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                     const DrawContext &ctx) {
  return applyToTile(map, tile, ctx);
}

bool ZoneBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  return eraseFromTile(map, tile);
}

bool ZoneBrush::applyToTile(Domain::ChunkedMap &map, Domain::Tile *tile,
                            const DrawContext & /*ctx*/) const {
  if (!toolRegistry_ || !tile) {
    return false;
  }
  const auto &sys = map.getFormatProfile().zone_system_id;
  auto *tool = toolRegistry_->find(sys);
  if (!tool) {
    return false;
  }
  tool->setActiveZoneId(activeZoneId_);
  return tool->draw(map, tile->getPosition(), nullptr);
}

bool ZoneBrush::eraseFromTile(Domain::ChunkedMap &map,
                              Domain::Tile *tile) const {
  if (!toolRegistry_ || !tile) {
    return false;
  }
  const auto &sys = map.getFormatProfile().zone_system_id;
  auto *tool = toolRegistry_->find(sys);
  if (!tool) {
    return false;
  }
  tool->setActiveZoneId(activeZoneId_);
  return tool->undraw(map, tile->getPosition(), nullptr);
}

} // namespace MapEditor::Brushes
