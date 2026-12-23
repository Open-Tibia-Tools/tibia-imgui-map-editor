#include "BrushController.h"
#include "BrushRegistry.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Types/CarpetBrush.h"
#include "Types/DoodadBrush.h"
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


std::optional<ResolvedBrushSelection> BrushController::makeSelection(
    const IBrush *brush, BrushPickMode selectionMode, std::string displayName) const {
  if (!brush) {
    return std::nullopt;
  }

  if (displayName.empty()) {
    displayName = brush->getName();
  }

  int preservedVariation = 0;
  if (const auto *doodad = dynamic_cast<const DoodadBrush *>(brush)) {
    preservedVariation = static_cast<int>(doodad->getVariation());
  }

  return ResolvedBrushSelection{
      .brush = const_cast<IBrush *>(brush),
      .mode = selectionMode,
      .displayName = std::move(displayName),
      .variation = preservedVariation,
  };
}

std::optional<ResolvedBrushSelection> BrushController::selectFlagBrush(
    Domain::TileFlag flag) const {
  switch (flag) {
  case Domain::TileFlag::ProtectionZone:
    return makeSelection(&pzBrush_, BrushPickMode::ProtectionZone);
  case Domain::TileFlag::NoPvp:
    return makeSelection(&noPvpBrush_, BrushPickMode::NoPvp);
  case Domain::TileFlag::NoLogout:
    return makeSelection(&noLogoutBrush_, BrushPickMode::NoLogout);
  case Domain::TileFlag::PvpZone:
    return makeSelection(&pvpZoneBrush_, BrushPickMode::PvpZone);
  case Domain::TileFlag::Refresh:
  case Domain::TileFlag::None:
    return std::nullopt;
  }
  return std::nullopt;
}

std::optional<ResolvedBrushSelection> BrushController::selectBrushById(
    BrushId brushId, BrushPickMode selectionMode) const {
  if (!registry_ || brushId == InvalidBrushId) {
    return std::nullopt;
  }
  return makeSelection(registry_->getBrushById(brushId), selectionMode);
}

std::optional<ResolvedBrushSelection> BrushController::selectPreferredBrushByType(
    BrushType type, BrushPickMode selectionMode, const Domain::Item *preferredItem) const {
  if (!preferredItem || !registry_) {
    return std::nullopt;
  }

  if (auto selection =
          selectBrushById(preferredItem->getOwnerBrushId(), selectionMode);
      selection && matchesBrushType(selection->brush, type)) {
    if (const auto *doodad = dynamic_cast<const DoodadBrush *>(selection->brush)) {
      if (const auto varIdx =
              doodad->findVariantIndexForItem(preferredItem->getServerId())) {
        selection->variation = static_cast<int>(*varIdx);
      }
    }
    return selection;
  }

  for (auto *brush : registry_->getBrushesForItem(preferredItem->getServerId())) {
    if (matchesBrushType(brush, type)) {
      auto selection = makeSelection(brush, selectionMode);
      if (selection) {
        if (const auto *doodad =
                dynamic_cast<const DoodadBrush *>(selection->brush)) {
          if (const auto varIdx =
                  doodad->findVariantIndexForItem(preferredItem->getServerId())) {
            selection->variation = static_cast<int>(*varIdx);
          }
        }
      }
      return selection;
    }
  }

  return std::nullopt;
}

std::optional<ResolvedBrushSelection> BrushController::selectDoorBrush(
    const Domain::Tile &tile, const Domain::Item *preferredItem) const {
  if (preferredItem) {
    if (auto *doorBrush =
            getDoorBrushForType(getDoorTypeForItem(*preferredItem, registry_))) {
      return makeSelection(doorBrush, BrushPickMode::Door);
    }
  }

  for (size_t index = tile.getItemCount(); index > 0; --index) {
    const auto *item = tile.getItem(index - 1);
    if (item) {
      if (auto selection =
              selectBrushById(item->getOwnerBrushId(), BrushPickMode::Door);
          selection && selection->brush &&
          selection->brush->getType() == BrushType::Door) {
        return selection;
      }
    }
  }

  if (auto *doorBrush = getDoorBrushForType(getDoorTypeForTile(tile, registry_))) {
    return makeSelection(doorBrush, BrushPickMode::Door);
  }

  return std::nullopt;
}

std::optional<ResolvedBrushSelection> BrushController::selectGroundBrush(
    const Domain::Tile &tile) const {
  if (!registry_ || !tile.hasGround()) {
    return std::nullopt;
  }

  if (const auto *resolved =
          GroundBrush::resolveGroundBrush(*registry_, tile);
      resolved && resolved->getType() == BrushType::Ground) {
    return makeSelection(resolved, BrushPickMode::Ground);
  }

  return std::nullopt;
}

std::optional<ResolvedBrushSelection> BrushController::selectRawBrush(
    const Domain::Tile &tile, const Domain::Item *preferredItem) const {
  if (preferredItem) {
    return ResolvedBrushSelection{
        .mode = BrushPickMode::Raw,
        .displayName = "RAW Item",
        .rawItemId = preferredItem->getServerId(),
    };
  }

  if (const auto *item = getTopTileItem(tile)) {
    return ResolvedBrushSelection{
        .mode = BrushPickMode::Raw,
        .displayName = "RAW Item",
        .rawItemId = item->getServerId(),
    };
  }
  if (tile.hasGround()) {
    return ResolvedBrushSelection{
        .mode = BrushPickMode::Raw,
        .displayName = "RAW Item",
        .rawItemId = tile.getGround()->getServerId(),
    };
  }
  return std::nullopt;
}

std::optional<ResolvedBrushSelection> BrushController::selectHouseExitBrush(
    const Domain::Tile &tile) const {
  auto resolveHouseId = [this, &tile]() -> uint32_t {
    if (tile.getHouseExitHouseId() != 0) {
      return tile.getHouseExitHouseId();
    }

    if (!map_) {
      return 0;
    }

    for (const auto &[houseId, house] : map_->getHouses()) {
      if (house && house->entry_position == tile.getPosition()) {
        return houseId;
      }
    }

    return 0;
  };

  if (tile.getHouseExitBrushId() != InvalidBrushId) {
    auto selection =
        selectBrushById(tile.getHouseExitBrushId(), BrushPickMode::HouseExit);
    if (selection) {
      selection->houseExitHouseId = resolveHouseId();
    }
    return selection;
  }

  if (const auto houseId = resolveHouseId(); houseId != 0) {
    auto selection = makeSelection(&houseExitBrush_, BrushPickMode::HouseExit);
    if (selection) {
      selection->houseExitHouseId = houseId;
    }
    return selection;
  }

  return std::nullopt;
}

std::optional<ResolvedBrushSelection> BrushController::selectWaypointBrush(
    const Domain::Tile &tile) const {
  if (tile.getWaypointBrushId() != InvalidBrushId) {
    auto selection =
        selectBrushById(tile.getWaypointBrushId(), BrushPickMode::Waypoint);
    if (selection) {
      if (const auto *waypoint = map_->getWaypointAt(tile.getPosition())) {
        selection->waypointName = waypoint->name;
      }
    }
    return selection;
  }
  if (const auto *waypoint = map_->getWaypointAt(tile.getPosition())) {
    auto selection = makeSelection(&waypointBrush_, BrushPickMode::Waypoint);
    if (selection) {
      selection->waypointName = waypoint->name;
    }
    return selection;
  }
  return std::nullopt;
}

std::optional<ResolvedBrushSelection> BrushController::selectOptionalBorderBrush(
    const Domain::Tile &tile) const {
  if (auto selection = selectBrushById(tile.getOptionalBorderBrushId(),
                                       BrushPickMode::OptionalBorder)) {
    return selection;
  }

  if (!tile.hasOptionalBorder() || !registry_) {
    return std::nullopt;
  }

  return makeSelection(&optionalBorderBrush_, BrushPickMode::OptionalBorder);
}

std::optional<ResolvedBrushSelection> BrushController::selectCollectionBrush(
    const Domain::Tile &tile, const Domain::Item *preferredItem) const {
  if (auto selection = selectPreferredBrushByType(BrushType::Wall,
                                                  BrushPickMode::Collection,
                                                  preferredItem);
      selection && selection->brush && selection->brush->visibleInPalette() &&
      selection->brush->hasCollection()) {
    return selection;
  }
  if (auto selection = selectPreferredBrushByType(BrushType::Table,
                                                  BrushPickMode::Collection,
                                                  preferredItem);
      selection && selection->brush && selection->brush->visibleInPalette() &&
      selection->brush->hasCollection()) {
    return selection;
  }
  if (auto selection = selectPreferredBrushByType(BrushType::Carpet,
                                                  BrushPickMode::Collection,
                                                  preferredItem);
      selection && selection->brush && selection->brush->visibleInPalette() &&
      selection->brush->hasCollection()) {
    return selection;
  }
  if (auto selection = selectPreferredBrushByType(BrushType::Doodad,
                                                  BrushPickMode::Collection,
                                                  preferredItem);
      selection && selection->brush && selection->brush->visibleInPalette() &&
      selection->brush->hasCollection()) {
    return selection;
  }
  if (auto selection = selectPreferredBrushByType(BrushType::Raw,
                                                  BrushPickMode::Collection,
                                                  preferredItem);
      selection && selection->brush && selection->brush->visibleInPalette() &&
      selection->brush->hasCollection()) {
    return selection;
  }

  const auto selectCollectionType =
      [&](BrushType type) -> std::optional<ResolvedBrushSelection> {
    if (auto *brush =
            findOwnedItemBrushByType(tile, registry_, type, true)) {
      return makeSelection(brush, BrushPickMode::Collection);
    }
    if (auto *brush = findItemBrushByType(tile, registry_, type, true)) {
      return makeSelection(brush, BrushPickMode::Collection);
    }
    return std::nullopt;
  };

  for (const auto type : {BrushType::Wall, BrushType::Table, BrushType::Carpet,
                          BrushType::Doodad, BrushType::Raw}) {
    if (auto selection = selectCollectionType(type)) {
      return selection;
    }
  }

  if (auto selection = selectGroundBrush(tile)) {
    if (selection->brush && selection->brush->visibleInPalette() &&
        selection->brush->hasCollection()) {
      selection->mode = BrushPickMode::Collection;
      return selection;
    }
  }

  return std::nullopt;
}

} // namespace MapEditor::Brushes
