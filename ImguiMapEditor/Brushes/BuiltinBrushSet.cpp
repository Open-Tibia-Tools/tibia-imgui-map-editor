#include "BuiltinBrushSet.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "Domain/MapBrushSessionState.h"
#include "Domain/SpawnQueries.h"
#include "Domain/Zones/CanaryZoneStore.h"

namespace MapEditor::Brushes {

void BuiltinBrushSet::detachFromRegistry(BrushRegistry *registry) {
  if (!registry) {
    return;
  }
  forEachBuiltin(
      [registry](IBrush *brush) { registry->unregisterExternalBrush(brush); });
}

void BuiltinBrushSet::resetDoorBrushes() noexcept {
  normalDoorBrush_.reset();
  normalAltDoorBrush_.reset();
  lockedDoorBrush_.reset();
  questDoorBrush_.reset();
  magicDoorBrush_.reset();
  archwayBrush_.reset();
  windowBrush_.reset();
  hatchWindowBrush_.reset();
}

void BuiltinBrushSet::onRegistryDestroyed() noexcept {
  optionalBorderBrush_.setBrushRegistry(nullptr);
  eraserBrush_.setBrushRegistry(nullptr);
  resetDoorBrushes();
}

void BuiltinBrushSet::bindRegistry(BrushRegistry *previousRegistry,
                                   BrushRegistry *newRegistry) {
  detachFromRegistry(previousRegistry);
  resetDoorBrushes();

  optionalBorderBrush_.setBrushRegistry(newRegistry);
  eraserBrush_.setBrushRegistry(newRegistry);
  if (!newRegistry) {
    return;
  }

  normalDoorBrush_ = std::make_unique<DoorBrush>("Normal Door", 0,
                                                 DoorType::Normal, *newRegistry);
  normalAltDoorBrush_ = std::make_unique<DoorBrush>(
      "Normal Alt Door", 0, DoorType::NormalAlt, *newRegistry);
  lockedDoorBrush_ = std::make_unique<DoorBrush>("Locked Door", 0,
                                                 DoorType::Locked, *newRegistry);
  questDoorBrush_ =
      std::make_unique<DoorBrush>("Quest Door", 0, DoorType::Quest, *newRegistry);
  magicDoorBrush_ =
      std::make_unique<DoorBrush>("Magic Door", 0, DoorType::Magic, *newRegistry);
  archwayBrush_ =
      std::make_unique<DoorBrush>("Archway", 0, DoorType::Archway, *newRegistry);
  windowBrush_ =
      std::make_unique<DoorBrush>("Window", 0, DoorType::Window, *newRegistry);
  hatchWindowBrush_ = std::make_unique<DoorBrush>(
      "Hatch Window", 0, DoorType::HatchWindow, *newRegistry);

  forEachBuiltin([newRegistry](IBrush *brush) {
    newRegistry->registerExternalBrush(brush);
  });
}

void BuiltinBrushSet::setBrushSettingsService(
    Services::BrushSettingsService *service) {
  spawnBrush_.setSettingsService(service);
  eraserBrush_.setSettingsService(service);
}

void BuiltinBrushSet::setZoneToolRegistry(
    Services::ZoneToolRegistry *registry) {
  zoneBrush_.setZoneToolRegistry(registry);
}

void BuiltinBrushSet::syncEraserContext(
    const BrushRegistry *registry,
    const Services::BrushSettingsService *settings) {
  eraserBrush_.setBrushRegistry(registry);
  eraserBrush_.setSettingsService(settings);
}

bool BuiltinBrushSet::owns(const IBrush *brush) const noexcept {
  if (!brush) {
    return false;
  }
  bool matched = false;
  forEachBuiltin([brush, &matched](const IBrush *candidate) {
    if (candidate == brush) {
      matched = true;
    }
  });
  return matched;
}

IBrush *BuiltinBrushSet::findMutable(const IBrush *brush) noexcept {
  if (!brush) {
    return nullptr;
  }
  IBrush *found = nullptr;
  forEachBuiltin([brush, &found](IBrush *candidate) {
    if (candidate == brush) {
      found = candidate;
    }
  });
  return found;
}

DoorBrush *BuiltinBrushSet::getDoorBrushForType(DoorType type) const noexcept {
  switch (type) {
  case DoorType::Normal:
    return normalDoorBrush_.get();
  case DoorType::NormalAlt:
    return normalAltDoorBrush_ ? normalAltDoorBrush_.get()
                               : normalDoorBrush_.get();
  case DoorType::Locked:
    return lockedDoorBrush_.get();
  case DoorType::Quest:
    return questDoorBrush_.get();
  case DoorType::Magic:
    return magicDoorBrush_.get();
  case DoorType::Archway:
    return archwayBrush_.get();
  case DoorType::Window:
    return windowBrush_.get();
  case DoorType::HatchWindow:
    return hatchWindowBrush_ ? hatchWindowBrush_.get() : windowBrush_.get();
  case DoorType::Undefined:
    return nullptr;
  }
  return nullptr;
}

FlagBrush *BuiltinBrushSet::getFlagBrush(Domain::TileFlag flag) noexcept {
  switch (flag) {
  case Domain::TileFlag::ProtectionZone:
    return &pzBrush_;
  case Domain::TileFlag::NoPvp:
    return &noPvpBrush_;
  case Domain::TileFlag::NoLogout:
    return &noLogoutBrush_;
  case Domain::TileFlag::PvpZone:
    return &pvpZoneBrush_;
  case Domain::TileFlag::Refresh:
  case Domain::TileFlag::None:
    return nullptr;
  }
  return nullptr;
}

void BuiltinBrushSet::resetMapScopedValues() {
  houseBrush_.setHouseId(0);
  houseExitBrush_.setHouseId(0);
  waypointBrush_.setWaypointName("");
  zoneBrush_.setZoneId(0, {});
  townTempleBrush_.cancelPendingPick();
  townTempleBrush_.setTownId(0);
}

void BuiltinBrushSet::saveMapScopedState(
    const IBrush *activeBrush, const Domain::ChunkedMap *map,
    Domain::MapBrushSessionState &out) const {
  const uint32_t brushHouseId =
      (activeBrush == &houseExitBrush_)
          ? houseExitBrush_.getHouseId()
          : (houseBrush_.getHouseId() != 0 ? houseBrush_.getHouseId()
                                           : houseExitBrush_.getHouseId());
  if (brushHouseId != 0) {
    out.house_id = brushHouseId;
  }
  if (!waypointBrush_.getWaypointName().empty()) {
    out.waypoint_name = waypointBrush_.getWaypointName();
  }
  if (zoneBrush_.getZoneId() != 0 || activeBrush == &zoneBrush_) {
    out.zone_id = zoneBrush_.getZoneId();
    out.zone_name = (map && out.zone_id != 0) ? map->getZoneName(out.zone_id)
                                              : std::string{};
  }

  out.active_brush = Domain::ActiveMapScopedBrush::None;
  if (activeBrush == &houseBrush_) {
    out.active_brush = Domain::ActiveMapScopedBrush::House;
    out.house_exit_mode = false;
  } else if (activeBrush == &houseExitBrush_) {
    out.active_brush = Domain::ActiveMapScopedBrush::HouseExit;
    out.house_exit_mode = true;
  } else if (activeBrush == &waypointBrush_) {
    out.active_brush = Domain::ActiveMapScopedBrush::Waypoint;
  } else if (activeBrush == &zoneBrush_) {
    out.active_brush = Domain::ActiveMapScopedBrush::Zone;
  }
}

IBrush *BuiltinBrushSet::restoreMapScopedValues(
    const Domain::MapBrushSessionState &state, const Domain::ChunkedMap *map) {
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
        zoneBrush_.setZoneId(
            state.zone_id, state.zone_id == 0 ? "Clear Zones" : state.zone_name);
        hasValidZone = true;
      }
    }
  }

  switch (state.active_brush) {
  case Domain::ActiveMapScopedBrush::House:
    return validHouseId != 0 ? &houseBrush_ : nullptr;
  case Domain::ActiveMapScopedBrush::HouseExit:
    return validHouseId != 0 ? &houseExitBrush_ : nullptr;
  case Domain::ActiveMapScopedBrush::Waypoint:
    return !validWaypointName.empty() ? &waypointBrush_ : nullptr;
  case Domain::ActiveMapScopedBrush::Zone:
    return hasValidZone ? &zoneBrush_ : nullptr;
  case Domain::ActiveMapScopedBrush::None:
    return nullptr;
  }
  return nullptr;
}

void BuiltinBrushSet::recordSpecialBrushHistoryBefore(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const IBrush *brush, const Domain::Position &pos, bool eraseMode) const {
  if (!brush) {
    return;
  }
  switch (brush->getType()) {
  case BrushType::House: {
    const uint32_t houseId = houseBrush_.getHouseId();
    if (!eraseMode && houseId != 0 && !map.getHouse(houseId)) {
      history.recordHouseBefore(&map, houseId);
    }
    break;
  }
  case BrushType::HouseExit: {
    const Domain::Tile *tile = map.getTile(pos);
    const uint32_t targetId =
        (eraseMode && houseExitBrush_.getHouseId() == 0 && tile)
            ? tile->getHouseExitHouseId()
            : houseExitBrush_.getHouseId();
    if (targetId != 0) {
      history.recordHouseExitBefore(&map, targetId);
      if (!eraseMode) {
        if (const auto *house = map.getHouse(targetId);
            house && house->entry_position.x > 0 &&
            house->entry_position.y > 0 && house->entry_position != pos) {
          history.recordTileBefore(house->entry_position,
                                   map.getTile(house->entry_position));
        }
      }
    }
    break;
  }
  case BrushType::Waypoint: {
    if (eraseMode) {
      if (const auto *wp = map.getWaypointAt(pos)) {
        history.recordWaypointBefore(&map, wp->name);
      }
    } else if (const auto &wpName = waypointBrush_.getWaypointName();
               !wpName.empty()) {
      history.recordWaypointBefore(&map, wpName);
      if (const auto *existing = map.getWaypointByName(wpName)) {
        if (existing->name != wpName) {
          history.recordWaypointBefore(&map, existing->name);
        }
        if (existing->position.x > 0 && existing->position.y > 0 &&
            existing->position != pos) {
          history.recordTileBefore(existing->position,
                                   map.getTile(existing->position));
        }
      }
      if (const auto *occupant = map.getWaypointAt(pos)) {
        history.recordWaypointBefore(&map, occupant->name);
      }
    }
    break;
  }
  case BrushType::TownTemple: {
    const uint32_t townId = townTempleBrush_.getTownId();
    if (!eraseMode && !townTempleBrush_.isPickMode() && townId != 0) {
      history.recordTownBefore(&map, townId);
    }
    break;
  }
  case BrushType::Zone:
    history.recordZonePositionBefore(&map, pos);
    break;
  case BrushType::Creature:
    if (!eraseMode) {
      if (const auto *cb = dynamic_cast<const CreatureBrush *>(brush)) {
        Domain::forEachCoveringSpawn(
            map, pos, Config::Spawn::MAX_RADIUS, cb->isNpc(),
            [&](const Domain::Tile *spawnTile, const Domain::Spawn *) {
              if (spawnTile && spawnTile->getPosition() != pos) {
                history.recordTileBefore(spawnTile->getPosition(), spawnTile);
              }
            });
      }
    }
    break;
  default:
    break;
  }
}

} // namespace MapEditor::Brushes
