#pragma once

namespace CreatureSpawnFlagTestParts {

void testFlagBrushClustersAndCleanup(
    const MapEditor::Domain::ItemType *groundType) {
  using namespace MapEditor;
  Domain::ChunkedMap map;
  Domain::History::HistoryManager history;
  Brushes::BrushRegistry registry;
  Brushes::BrushController controller;
  controller.initialize(&map, &history, nullptr);
  controller.setBrushRegistry(&registry);

  const Domain::Position voidPos{10, 10, 7};
  const Domain::Position groundPos{11, 10, 7};
  putGround(map, groundPos, groundType);

  controller.activatePZBrush();
  require(!controller.getPZBrush()->canDraw(map, voidPos),
          "FlagBrush allowed void tile");
  require(controller.getPZBrush()->canDraw(map, groundPos),
          "FlagBrush rejected ground tile");
  require(!controller.applyBrush(voidPos), "FlagBrush applied on void tile");
  require(controller.applyBrush(groundPos), "FlagBrush failed on ground tile");
  require(map.getTile(groundPos)->hasFlag(Domain::TileFlag::ProtectionZone),
          "PZ flag missing");

  // undraw works even without ground
  auto *voidTile = map.getOrCreateTile(voidPos);
  voidTile->addFlag(Domain::TileFlag::ProtectionZone);
  controller.getPZBrush()->undraw(map, voidTile);
  require(!voidTile->hasFlag(Domain::TileFlag::ProtectionZone),
          "FlagBrush::undraw required ground");

  // cleanInvalidZones clears BOTH opaque data and flags on groundless tiles only
  auto opaqueState = std::make_unique<Domain::InvalidZoneState>();
  opaqueState->unknownMapFlags = 0x100u;
  opaqueState->opaqueAttributes.push_back({0x7Fu, {1, 2, 3}});
  map.getTile(groundPos)->setOpaqueData(std::move(opaqueState));
  voidTile->addFlag(Domain::TileFlag::NoLogout);
  voidTile->addFlag(Domain::TileFlag::PvpZone);
  const auto cleanRes = Services::MapCleanupService::cleanInvalidZones(map);
  require(cleanRes.items_removed == 3,
          "cleanInvalidZones removed unexpected count");
  require(!map.getTile(groundPos)->hasOpaqueData() &&
              !voidTile->hasFlag(Domain::TileFlag::NoLogout) &&
              map.getTile(groundPos)->hasFlag(Domain::TileFlag::ProtectionZone),
          "cleanInvalidZones did not clear opaque data / preserve ground flags");

  // ClientDataService::addMissingCreatureType creates non-colliding placeholder
  Services::ClientDataService missingCd;
  auto *phMon = missingCd.addMissingCreatureType("UnknownFoo", false);
  auto *phNpc = missingCd.addMissingCreatureType("UnknownFoo", true);
  require(phMon && phNpc && phMon != phNpc &&
              missingCd.getCreatureType("UnknownFoo", false) == phMon &&
              missingCd.getCreatureType("UnknownFoo", true) == phNpc,
          "addMissingCreatureType failed or collided between monster and NPC");

  // TileFlagClusters PoI + overlapping flag collision offsets
  Utils::TileFlagClusters finder;
  std::vector<Utils::VisibleFlagTile> vis;
  const uint8_t bothMask = Utils::kFlagMaskPz | Utils::kFlagMaskNoPvp;
  for (int y = 0; y < 4; ++y) {
    for (int x = 0; x < 4; ++x) {
      vis.push_back({x, y, bothMask});
    }
  }
  const auto &badges = finder.findClusters(7, {0, 0, 4, 4}, vis);
  require(badges.size() == 2, "expected 2 overlapping flag cluster badges");
  require(badges[0].offset_y != badges[1].offset_y ||
              badges[0].offset_x != badges[1].offset_x,
          "overlapping flag cluster badges were not separated");
}

void testHouseExitParity(const MapEditor::Domain::ItemType *groundType,
                         const MapEditor::Domain::ItemType *blockingType) {
  using namespace MapEditor;
  Domain::ChunkedMap map;
  Domain::History::HistoryManager history;
  Brushes::BrushRegistry registry;
  Brushes::BrushController controller;
  controller.initialize(&map, &history, nullptr);
  controller.setBrushRegistry(&registry);

  map.addHouse(std::make_unique<Domain::House>(1));
  map.addHouse(std::make_unique<Domain::House>(2));

  const Domain::Position exitPos{50, 50, 7};
  const Domain::Position movedPos{51, 50, 7};
  const Domain::Position blockPos{52, 50, 7};
  const Domain::Position houseTilePos{53, 50, 7};
  putGround(map, exitPos, groundType);
  putGround(map, movedPos, groundType);
  putGround(map, blockPos, groundType);
  auto wallItem = std::make_unique<Domain::Item>(blockingType->server_id);
  wallItem->setType(blockingType);
  map.getTile(blockPos)->addItem(std::move(wallItem));
  putGround(map, houseTilePos, groundType);
  map.getTile(houseTilePos)->setHouseId(1);

  controller.getHouseExitBrush()->setHouseId(0);
  require(controller.getHouseExitBrush()->diagnoseDraw(map, exitPos) ==
              Brushes::HouseExitRejectReason::NoHouseSelected,
          "diagnoseDraw missed NoHouseSelected");
  controller.getHouseExitBrush()->setHouseId(1);
  require(controller.getHouseExitBrush()->diagnoseDraw(map, {99, 99, 7}) ==
              Brushes::HouseExitRejectReason::NoGround,
          "diagnoseDraw missed NoGround");
  require(controller.getHouseExitBrush()->diagnoseDraw(map, houseTilePos) ==
              Brushes::HouseExitRejectReason::InsideHouse,
          "diagnoseDraw missed InsideHouse");
  require(controller.getHouseExitBrush()->diagnoseDraw(map, blockPos) ==
              Brushes::HouseExitRejectReason::BlockingTile,
          "diagnoseDraw missed BlockingTile");
  require(controller.getHouseExitBrush()->diagnoseDraw(map, exitPos) ==
              Brushes::HouseExitRejectReason::None,
          "diagnoseDraw rejected valid exit tile");

  // ZoneBrushPreviewProvider marks invalid tiles for HouseExitBrush
  Services::Preview::BrushPreviewFactory previewFactory;
  auto exitPreview = previewFactory.createProvider(
      controller.getHouseExitBrush(), nullptr, &map, &registry, nullptr);
  require(exitPreview != nullptr, "HouseExitBrush preview missing");
  exitPreview->updateCursorPosition(blockPos);
  require(!exitPreview->getTiles().empty() &&
              exitPreview->getTiles()[0].is_invalid,
          "HouseExitBrush preview did not mark blocking tile invalid");
  exitPreview->updateCursorPosition(exitPos);
  require(!exitPreview->getTiles().empty() &&
              !exitPreview->getTiles()[0].is_invalid,
          "HouseExitBrush preview falsely marked valid tile invalid");

  controller.activateHouseExitBrush();
  require(!controller.getHouseExitBrush()->canDraw(map, blockPos),
          "HouseExitBrush allowed blocking tile");
  require(controller.applyBrush(exitPos), "House 1 exit paint failed");

  controller.getHouseExitBrush()->setHouseId(2);
  require(controller.applyBrush(exitPos), "House 2 shared exit paint failed");
  require(map.getTile(exitPos)->getHouseExitIds().size() == 2,
          "Shared exit tile lost first house ID");

  // Move house 1 exit -> house 2 stays on exitPos
  controller.getHouseExitBrush()->setHouseId(1);
  require(controller.applyBrush(movedPos), "House 1 move exit failed");
  require(map.getTile(exitPos)->hasHouseExit(2) &&
              !map.getTile(exitPos)->hasHouseExit(1) &&
              map.getTile(exitPos)->getHouseExitBrushId() !=
                  Brushes::InvalidBrushId,
          "Moving House 1 exit corrupted House 2 exit state");

  // Undo restores House 1 exit back to shared exitPos
  history.undo(&map, nullptr);
  require(map.getTile(exitPos)->hasHouseExit(1) &&
              map.getTile(exitPos)->hasHouseExit(2) &&
              !map.getTile(movedPos)->hasHouseExit(1),
          "Undo did not restore multi-house exit IDs");

  // Removing House 2 clears only House 2; House 1 remains
  controller.getHouseExitBrush()->setHouseId(2);
  require(controller.eraseBrush(exitPos), "House 2 exit undraw failed");
  require(map.getTile(exitPos)->hasHouseExit(1) &&
              !map.getTile(exitPos)->hasHouseExit(2),
          "Erasing House 2 exit wiped House 1 exit");

  // Smart-pick on house tile without exit must NOT return a house exit
  require(!controller
               .resolveBrushFromTile(*map.getTile(houseTilePos),
                                     Brushes::BrushPickMode::HouseExit)
               .has_value(),
          "HouseExit smart-pick falsely matched plain house tile");

  // Non-draggable stroke guard: dragging HouseExitBrush only paints first tile
  controller.getHouseExitBrush()->setHouseId(2);
  controller.beginStroke(0, false);
  controller.continueStroke(exitPos);
  controller.continueStroke(movedPos);
  controller.endStroke();
  require(map.getTile(exitPos)->hasHouseExit(2) &&
              !map.getTile(movedPos)->hasHouseExit(2),
          "Non-draggable HouseExitBrush painted second tile during drag");
}

} // namespace CreatureSpawnFlagTestParts
