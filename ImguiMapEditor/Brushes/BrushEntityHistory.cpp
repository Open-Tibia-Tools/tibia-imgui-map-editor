#include "BrushController.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/House.h"
#include "Domain/SpawnQueries.h"
#include "Domain/Tile.h"

namespace MapEditor::Brushes {

void BrushController::recordSpecialBrushBefore(const Domain::Position &pos,
                                               bool eraseMode) {
  if (!map_ || !historyManager_ || !currentBrush_) {
    return;
  }

  switch (currentBrush_->getType()) {
  case BrushType::House: {
    const uint32_t houseId = houseBrush_.getHouseId();
    if (!eraseMode && houseId != 0 && !map_->getHouse(houseId)) {
      historyManager_->recordHouseBefore(map_, houseId);
    }
    break;
  }
  case BrushType::HouseExit: {
    const Domain::Tile *tile = map_->getTile(pos);
    const uint32_t targetId =
        (eraseMode && houseExitBrush_.getHouseId() == 0 && tile)
            ? tile->getHouseExitHouseId()
            : houseExitBrush_.getHouseId();
    if (targetId != 0) {
      historyManager_->recordHouseExitBefore(map_, targetId);
      if (!eraseMode) {
        if (const auto *house = map_->getHouse(targetId);
            house && house->entry_position.x > 0 &&
            house->entry_position.y > 0 && house->entry_position != pos) {
          historyManager_->recordTileBefore(
              house->entry_position, map_->getTile(house->entry_position));
        }
      }
    }
    break;
  }
  case BrushType::Waypoint: {
    if (eraseMode) {
      if (const auto *wp = map_->getWaypointAt(pos)) {
        historyManager_->recordWaypointBefore(map_, wp->name);
      }
    } else {
      const std::string &wpName = waypointBrush_.getWaypointName();
      if (!wpName.empty()) {
        historyManager_->recordWaypointBefore(map_, wpName);
        if (const auto *existing = map_->getWaypointByName(wpName)) {
          if (existing->name != wpName) {
            historyManager_->recordWaypointBefore(map_, existing->name);
          }
          if (existing->position.x > 0 && existing->position.y > 0 &&
              existing->position != pos) {
            historyManager_->recordTileBefore(existing->position,
                                              map_->getTile(existing->position));
          }
        }
        if (const auto *occupant = map_->getWaypointAt(pos)) {
          historyManager_->recordWaypointBefore(map_, occupant->name);
        }
      }
    }
    break;
  }
  case BrushType::TownTemple: {
    const uint32_t townId = townTempleBrush_.getTownId();
    if (!eraseMode && !townTempleBrush_.isPickMode() && townId != 0) {
      historyManager_->recordTownBefore(map_, townId);
    }
    break;
  }
  case BrushType::Zone: {
    historyManager_->recordZonePositionBefore(map_, pos);
    break;
  }
  case BrushType::Creature: {
    if (!eraseMode) {
      if (const auto *cb = dynamic_cast<const CreatureBrush *>(currentBrush_)) {
        Domain::forEachCoveringSpawn(
            *map_, pos, Config::Spawn::MAX_RADIUS, cb->isNpc(),
            [&](const Domain::Tile *spawnTile, const Domain::Spawn *) {
              if (spawnTile && spawnTile->getPosition() != pos) {
                historyManager_->recordTileBefore(spawnTile->getPosition(),
                                                  spawnTile);
              }
            });
      }
    }
    break;
  }
  default:
    break;
  }
}

void BrushController::finishSpecialBrushAfter(bool /*mutated*/) {
  if (currentBrush_ != &townTempleBrush_) {
    return;
  }
  bool shouldRestore = false;
  if (townTempleBrush_.consumeCompletion(shouldRestore) && shouldRestore) {
    if (previousBrushSelection_.has_value() &&
        previousBrushSelection_->brush != &townTempleBrush_) {
      applyResolvedSelection(*previousBrushSelection_);
    } else {
      clearBrush();
    }
  }
}

} // namespace MapEditor::Brushes
