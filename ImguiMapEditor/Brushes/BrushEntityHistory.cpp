#include "BrushController.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/House.h"
#include "Domain/MapBrushSessionState.h"
#include "Domain/SpawnQueries.h"
#include "Domain/Tile.h"
#include "Domain/Zones/CanaryZoneStore.h"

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
    auto returnSelection = std::move(townTempleReturnSelection_);
    townTempleReturnSelection_.reset();
    if (returnSelection.has_value() &&
        returnSelection->brush != &townTempleBrush_) {
      applyResolvedSelection(*returnSelection);
    } else {
      clearBrush();
    }
  }
}

bool BrushController::cancelTownTempleMode() {
  if (currentBrush_ != &townTempleBrush_) {
    return false;
  }
  auto returnSelection = std::move(townTempleReturnSelection_);
  townTempleReturnSelection_.reset();
  townTempleBrush_.cancelPendingPick();
  townTempleBrush_.setTownId(0);
  if (returnSelection.has_value() &&
      returnSelection->brush != &townTempleBrush_) {
    activeTool_ = Core::CanvasBaseTool::Paint;
    lastPaintOrBucketTool_ = Core::CanvasBaseTool::Paint;
    applyResolvedSelection(*returnSelection);
  } else {
    clearBrush();
  }
  return true;
}

void BrushController::resetMapScopedBrushState() {
  cancelBucketMode();
  cancelWallPushPullStroke();
  houseBrush_.setHouseId(0);
  houseExitBrush_.setHouseId(0);
  waypointBrush_.setWaypointName("");
  zoneBrush_.setZoneId(0, {});

  const bool wasTownTemple = (currentBrush_ == &townTempleBrush_);
  townTempleBrush_.cancelPendingPick();
  townTempleBrush_.setTownId(0);
  townTempleReturnSelection_.reset();

  auto scrubSelection = [this](std::optional<ResolvedBrushSelection> &sel) {
    if (!sel.has_value()) {
      return;
    }
    if (sel->brush == &townTempleBrush_ || sel->brush == &houseBrush_ ||
        sel->brush == &houseExitBrush_ || sel->brush == &waypointBrush_ ||
        sel->brush == &zoneBrush_) {
      sel.reset();
      return;
    }
    sel->houseId.reset();
    sel->houseExitHouseId.reset();
    sel->waypointName.reset();
    sel->zoneId.reset();
  };
  scrubSelection(lastBrushSelection_);

  if (wasTownTemple) {
    clearBrush();
    return;
  }
  refreshPreviewProvider();
}

void BrushController::saveMapScopedBrushState(
    Domain::MapBrushSessionState &out) const {
  const uint32_t brushHouseId =
      (currentBrush_ == &houseExitBrush_)
          ? houseExitBrush_.getHouseId()
          : (houseBrush_.getHouseId() != 0 ? houseBrush_.getHouseId()
                                           : houseExitBrush_.getHouseId());
  if (brushHouseId != 0) {
    out.house_id = brushHouseId;
  }
  if (!waypointBrush_.getWaypointName().empty()) {
    out.waypoint_name = waypointBrush_.getWaypointName();
  }
  if (zoneBrush_.getZoneId() != 0 || currentBrush_ == &zoneBrush_) {
    out.zone_id = zoneBrush_.getZoneId();
    out.zone_name =
        (map_ && out.zone_id != 0) ? map_->getZoneName(out.zone_id) : std::string{};
  }

  out.active_brush = Domain::ActiveMapScopedBrush::None;
  if (currentBrush_ == &houseBrush_) {
    out.active_brush = Domain::ActiveMapScopedBrush::House;
    out.house_exit_mode = false;
  } else if (currentBrush_ == &houseExitBrush_) {
    out.active_brush = Domain::ActiveMapScopedBrush::HouseExit;
    out.house_exit_mode = true;
  } else if (currentBrush_ == &waypointBrush_) {
    out.active_brush = Domain::ActiveMapScopedBrush::Waypoint;
  } else if (currentBrush_ == &zoneBrush_) {
    out.active_brush = Domain::ActiveMapScopedBrush::Zone;
  }
}

void BrushController::restoreMapScopedBrushState(
    const Domain::MapBrushSessionState &state, const Domain::ChunkedMap *map) {
  struct ScopedBoolGuard {
    bool &flag;
    bool prev;
    explicit ScopedBoolGuard(bool &f) noexcept : flag(f), prev(f) {
      flag = true;
    }
    ~ScopedBoolGuard() noexcept { flag = prev; }
  };
  const ScopedBoolGuard suppressActivation{suppressBrushActivatedCallback_};

  const bool wasMapScoped =
      currentBrush_ == &houseBrush_ || currentBrush_ == &houseExitBrush_ ||
      currentBrush_ == &waypointBrush_ || currentBrush_ == &zoneBrush_ ||
      currentBrush_ == &townTempleBrush_;
  const bool keepNonMapScopedBrush =
      (currentBrush_ != nullptr && !wasMapScoped);

  if (wasMapScoped && currentBrush_ != nullptr) {
    clearBrush();
  }
  resetMapScopedBrushState();

  uint32_t validHouseId = 0;
  if (map && state.house_id != 0 && map->getHouse(state.house_id) != nullptr) {
    validHouseId = state.house_id;
    houseBrush_.setHouseId(validHouseId);
    houseExitBrush_.setHouseId(validHouseId);
  }

  std::string validWaypointName;
  if (map && !state.waypoint_name.empty()) {
    if (const auto *wp = map->getWaypointByName(state.waypoint_name)) {
      validWaypointName = wp->name;
      waypointBrush_.setWaypointName(validWaypointName);
    }
  }

  bool hasValidZone = false;
  if (map && map->getFormatProfile().hasZones()) {
    if (const auto *canary = map->getCanaryZoneStore()) {
      if (state.zone_id != 0 && canary->getZones().contains(state.zone_id)) {
        zoneBrush_.setZoneId(state.zone_id, map->getZoneName(state.zone_id));
        hasValidZone = true;
      }
    } else if (map->getTfsZoneStore() != nullptr) {
      if (state.zone_id > 0 ||
          state.active_brush == Domain::ActiveMapScopedBrush::Zone) {
        zoneBrush_.setZoneId(state.zone_id,
                             state.zone_id == 0 ? "Clear Zones" : state.zone_name);
        hasValidZone = true;
      }
    }
  }

  if (keepNonMapScopedBrush) {
    return;
  }

  switch (state.active_brush) {
  case Domain::ActiveMapScopedBrush::House:
    if (validHouseId != 0) {
      setBrush(&houseBrush_);
    }
    break;
  case Domain::ActiveMapScopedBrush::HouseExit:
    if (validHouseId != 0) {
      setBrush(&houseExitBrush_);
    }
    break;
  case Domain::ActiveMapScopedBrush::Waypoint:
    if (!validWaypointName.empty()) {
      setBrush(&waypointBrush_);
    }
    break;
  case Domain::ActiveMapScopedBrush::Zone:
    if (hasValidZone) {
      setBrush(&zoneBrush_);
    }
    break;
  case Domain::ActiveMapScopedBrush::None:
    break;
  }
}

} // namespace MapEditor::Brushes
