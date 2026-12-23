#include "BrushController.h"
#include "BrushRegistry.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Types/GroundBrush.h"
#include "Types/WallBrush.h"
#include "Types/DoorBrush.h"
#include "Types/OptionalBorderBrush.h"
#include "Types/RawBrush.h"
#include "Services/ClientDataService.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include <algorithm>

#include "BrushResolutionInternal.h"

namespace MapEditor::Brushes {

std::optional<ResolvedBrushSelection> BrushController::selectSpecificMode(
    const Domain::Tile &tile, BrushPickMode pickMode, const Domain::Item *preferredItem) const {
  switch (pickMode) {
  case BrushPickMode::Smart:
    return std::nullopt;
  case BrushPickMode::Raw:
    return selectRawBrush(tile, preferredItem);
  case BrushPickMode::Ground:
    return selectGroundBrush(tile);
  case BrushPickMode::Doodad:
    return chooseFirst(
        selectPreferredBrushByType(BrushType::Doodad,
                                   BrushPickMode::Doodad,
                                   preferredItem),
        chooseFirst(
        makeSelection(
            findOwnedItemBrushByType(tile, registry_, BrushType::Doodad),
            BrushPickMode::Doodad),
        makeSelection(
            findItemBrushByType(tile, registry_, BrushType::Doodad),
            BrushPickMode::Doodad)));
  case BrushPickMode::Collection:
    return selectCollectionBrush(tile, preferredItem);
  case BrushPickMode::Door:
    return selectDoorBrush(tile, preferredItem);
  case BrushPickMode::Wall:
    return chooseFirst(
        selectPreferredBrushByType(BrushType::Wall, BrushPickMode::Wall, preferredItem),
        chooseFirst(
        makeSelection(
            findOwnedItemBrushByType(tile, registry_, BrushType::Wall),
            BrushPickMode::Wall),
        makeSelection(
            findItemBrushByType(tile, registry_, BrushType::Wall),
            BrushPickMode::Wall)));
  case BrushPickMode::WallDecoration:
    return chooseFirst(
        selectPreferredBrushByType(BrushType::WallDecoration,
                                   BrushPickMode::WallDecoration,
                                   preferredItem),
        chooseFirst(
        makeSelection(
            findOwnedItemBrushByType(tile, registry_, BrushType::WallDecoration),
            BrushPickMode::WallDecoration),
        makeSelection(
            findItemBrushByType(tile, registry_, BrushType::WallDecoration),
            BrushPickMode::WallDecoration)));
  case BrushPickMode::Carpet:
    return chooseFirst(
        selectPreferredBrushByType(BrushType::Carpet,
                                   BrushPickMode::Carpet,
                                   preferredItem),
        chooseFirst(
        makeSelection(
            findOwnedItemBrushByType(tile, registry_, BrushType::Carpet),
            BrushPickMode::Carpet),
        makeSelection(
            findItemBrushByType(tile, registry_, BrushType::Carpet),
            BrushPickMode::Carpet)));
  case BrushPickMode::Table:
    return chooseFirst(
        selectPreferredBrushByType(BrushType::Table, BrushPickMode::Table, preferredItem),
        chooseFirst(
        makeSelection(
            findOwnedItemBrushByType(tile, registry_, BrushType::Table),
            BrushPickMode::Table),
        makeSelection(
            findItemBrushByType(tile, registry_, BrushType::Table),
            BrushPickMode::Table)));
  case BrushPickMode::Creature:
    if (tile.getCreatureBrushId() != InvalidBrushId) {
      return selectBrushById(tile.getCreatureBrushId(),
                             BrushPickMode::Creature);
    }
    if (!registry_ || !tile.hasCreature()) {
      return std::nullopt;
    }
    return makeSelection(
        registry_->getBrushForCreature(tile.getCreature()->name),
        BrushPickMode::Creature);
  case BrushPickMode::Spawn:
    if (tile.getSpawnBrushId() != InvalidBrushId) {
      return selectBrushById(tile.getSpawnBrushId(), BrushPickMode::Spawn);
    }
    if (!tile.hasSpawn()) {
      return std::nullopt;
    }
    return makeSelection(&spawnBrush_, BrushPickMode::Spawn);
  case BrushPickMode::House:
    if (tile.getHouseBrushId() != InvalidBrushId) {
      auto selection =
          selectBrushById(tile.getHouseBrushId(), BrushPickMode::House);
      if (selection) {
        selection->houseId = tile.getHouseId();
      }
      return selection;
    }
    if (!tile.isHouseTile()) {
      return std::nullopt;
    }
    if (auto selection = makeSelection(&houseBrush_, BrushPickMode::House)) {
      selection->houseId = tile.getHouseId();
      return selection;
    }
    return std::nullopt;
  case BrushPickMode::HouseExit:
    return selectHouseExitBrush(tile);
  case BrushPickMode::Waypoint:
    return selectWaypointBrush(tile);
  case BrushPickMode::OptionalBorder:
    return selectOptionalBorderBrush(tile);
  case BrushPickMode::ProtectionZone:
    return tile.hasFlag(Domain::TileFlag::ProtectionZone)
               ? chooseFirst(
                     selectBrushById(
                         tile.getZoneBrushId(
                             Domain::TileFlag::ProtectionZone),
                         BrushPickMode::ProtectionZone),
                     selectFlagBrush(Domain::TileFlag::ProtectionZone))
               : std::nullopt;
  case BrushPickMode::NoPvp:
    return tile.hasFlag(Domain::TileFlag::NoPvp)
               ? chooseFirst(
                     selectBrushById(
                         tile.getZoneBrushId(Domain::TileFlag::NoPvp),
                         BrushPickMode::NoPvp),
                     selectFlagBrush(Domain::TileFlag::NoPvp))
               : std::nullopt;
  case BrushPickMode::NoLogout:
    return tile.hasFlag(Domain::TileFlag::NoLogout)
               ? chooseFirst(
                     selectBrushById(
                         tile.getZoneBrushId(Domain::TileFlag::NoLogout),
                         BrushPickMode::NoLogout),
                     selectFlagBrush(Domain::TileFlag::NoLogout))
               : std::nullopt;
  case BrushPickMode::PvpZone:
    return tile.hasFlag(Domain::TileFlag::PvpZone)
               ? chooseFirst(
                     selectBrushById(
                         tile.getZoneBrushId(Domain::TileFlag::PvpZone),
                         BrushPickMode::PvpZone),
                     selectFlagBrush(Domain::TileFlag::PvpZone))
               : std::nullopt;
  }

  return std::nullopt;
}

std::optional<ResolvedBrushSelection>
BrushController::resolveBrushFromTile(const Domain::Tile &tile,
                                      BrushPickMode mode,
                                      const Domain::Item *preferredItem) const {
  if (!map_) {
    return std::nullopt;
  }

  if (mode != BrushPickMode::Smart) {
    return selectSpecificMode(tile, mode, preferredItem);
  }

  if (auto selection =
          selectBrushById(tile.getCreatureBrushId(), BrushPickMode::Creature)) {
    return selection;
  }

  if (tile.getSpawnBrushId() != InvalidBrushId) {
    if (auto selection =
            selectBrushById(tile.getSpawnBrushId(), BrushPickMode::Spawn)) {
      return selection;
    }
  }

  if (registry_ && tile.hasCreature()) {
    if (auto *brush = registry_->getBrushForCreature(tile.getCreature()->name)) {
      return makeSelection(brush, BrushPickMode::Creature);
    }
  }

  if (tile.hasSpawn()) {
    return makeSelection(&spawnBrush_, BrushPickMode::Spawn);
  }

  if (auto selection = selectWaypointBrush(tile)) {
    return selection;
  }

  if (auto selection = selectHouseExitBrush(tile)) {
    return selection;
  }

  if (tile.isHouseTile()) {
    if (auto selection =
            selectBrushById(tile.getHouseBrushId(), BrushPickMode::House)) {
      selection->houseId = tile.getHouseId();
      return selection;
    }
    auto selection = makeSelection(&houseBrush_, BrushPickMode::House);
    if (selection) {
      selection->houseId = tile.getHouseId();
    }
    return selection;
  }

  if (preferredItem) {
    for (const auto candidate : {BrushType::Wall, BrushType::WallDecoration,
                                 BrushType::Doodad, BrushType::Table,
                                 BrushType::Carpet}) {
      if (auto selection =
              selectPreferredBrushByType(candidate, BrushPickMode::Smart, preferredItem)) {
        return selection;
      }
    }
  }

  for (const auto candidate : {BrushType::Wall, BrushType::WallDecoration,
                               BrushType::Doodad, BrushType::Table,
                               BrushType::Carpet}) {
    if (auto *brush = findOwnedItemBrushByType(tile, registry_, candidate)) {
      return makeSelection(brush, BrushPickMode::Smart);
    }
    if (auto *brush = findItemBrushByType(tile, registry_, candidate)) {
      return makeSelection(brush, BrushPickMode::Smart);
    }
  }

  if (auto selection = selectDoorBrush(tile, preferredItem)) {
    return selection;
  }

  if (registry_) {
    if (auto *brush = registry_->resolveBrushForTile(tile)) {
      if (brush->getType() == BrushType::Raw) {
        auto *rawBrush = static_cast<const RawBrush *>(brush);
        return ResolvedBrushSelection{
            .mode = BrushPickMode::Raw,
            .displayName = "RAW Item",
            .rawItemId = rawBrush->getItemId(),
        };
      }

      auto selection = makeSelection(brush, BrushPickMode::Smart);
      if (!selection) {
        return std::nullopt;
      }

      switch (brush->getType()) {
      case BrushType::House:
        selection->houseId = tile.getHouseId();
        break;
      case BrushType::HouseExit:
        if (tile.getHouseExitHouseId() != 0) {
          selection->houseExitHouseId = tile.getHouseExitHouseId();
        }
        break;
      case BrushType::Waypoint:
        if (const auto *waypoint = map_->getWaypointAt(tile.getPosition())) {
          selection->waypointName = waypoint->name;
        }
        break;
      default:
        break;
      }

      return selection;
    }
  }

  if (auto selection = selectOptionalBorderBrush(tile)) {
    return selection;
  }

  for (const auto flag : {Domain::TileFlag::ProtectionZone,
                          Domain::TileFlag::NoPvp,
                          Domain::TileFlag::NoLogout,
                          Domain::TileFlag::PvpZone}) {
    if (tile.hasFlag(flag)) {
      if (auto selection = selectFlagBrush(flag)) {
        return selection;
      }
    }
  }

  // Fallback to RAW Brush selection for any remaining items
  if (auto selection = selectRawBrush(tile, preferredItem)) {
    return selection;
  }

  return std::nullopt;
}

} // namespace MapEditor::Brushes
