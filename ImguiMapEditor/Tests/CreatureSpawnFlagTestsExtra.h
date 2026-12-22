#pragma once

#include <utility>

namespace CreatureSpawnFlagTestParts {

void testSpawnTintNpcRadiusAndAllFlags(
    const MapEditor::Domain::ItemType *groundType) {
  using namespace MapEditor;

  // S5: SpawnTintPass uses max(radius, npc_radius) for bounds and creature count
  {
    Domain::ChunkedMap map;
    const Domain::Position center{16, 16, 7};
    auto *centerTile = map.getOrCreateTile(center);
    centerTile->setSpawn(std::make_unique<Domain::Spawn>(
        center, 2, Domain::SpawnKind::Monster | Domain::SpawnKind::Npc, 6));
    map.getOrCreateTile({18, 16, 7})
        ->setCreature(std::make_unique<Domain::Creature>("Rat", 60, 2, false));
    map.getOrCreateTile({22, 16, 7})
        ->setCreature(std::make_unique<Domain::Creature>("Guide", 60, 2, true));
    map.getOrCreateTile({24, 16, 7})
        ->setCreature(std::make_unique<Domain::Creature>("Outside", 60, 2, true));

    Rendering::OverlayCollector collector;
    Services::ViewSettings view;
    view.show_spawns = true;
    std::vector<Domain::Chunk *> chunkBuf;

    // Viewport around center
    Rendering::SpawnTintPass::collectVisibleSpawns(
        map, 7, Rendering::VisibleBounds{15, 15, 17, 17}, collector, view, chunkBuf);
    bool foundCenter = false;
    for (const auto &entry : collector.spawn_radii) {
      if (entry.center_x == center.x && entry.center_y == center.y) {
        require(entry.radius == 6 && entry.creature_count == 2,
                "S5: SpawnTintPass must use max(radius, npc_radius)==6 and count dist-6 NPC");
        foundCenter = true;
      }
    }
    require(foundCenter, "S5: SpawnTintPass did not collect shared spawn");

    // Off-viewport center whose npc_radius (6) reaches visible x=22
    collector.clear();
    Rendering::SpawnTintPass::collectVisibleSpawns(
        map, 7, Rendering::VisibleBounds{21, 15, 25, 17}, collector, view, chunkBuf);
    bool foundOffVp = false;
    for (const auto &entry : collector.spawn_radii) {
      if (entry.center_x == center.x && entry.center_y == center.y) {
        require(entry.radius == 6 && entry.creature_count == 2,
                "S5: off-viewport SpawnTintPass radius/count mismatch for npc_radius > radius");
        foundOffVp = true;
      }
    }
    require(foundOffVp, "S5: off-viewport spawn with npc_radius=6 was missed");
  }

  // F2 + All 4 playable FlagBrushes (PZ, NoPvP, NoLogout, PvPZone)
  {
    Domain::ChunkedMap map;
    Domain::History::HistoryManager history;
    Brushes::BrushRegistry registry;
    Brushes::BrushController controller;
    controller.initialize(&map, &history, nullptr);
    controller.setBrushRegistry(&registry);

    struct FlagCase {
      Domain::TileFlag flag;
      void (Brushes::BrushController::*activate)();
      Brushes::FlagBrush *(Brushes::BrushController::*getter)();
      const char *name;
    };
    const FlagCase cases[] = {
        {Domain::TileFlag::ProtectionZone, &Brushes::BrushController::activatePZBrush,
         &Brushes::BrushController::getPZBrush, "PZ"},
        {Domain::TileFlag::NoPvp, &Brushes::BrushController::activateNoPvpBrush,
         &Brushes::BrushController::getNoPvpBrush, "NoPvP"},
        {Domain::TileFlag::NoLogout, &Brushes::BrushController::activateNoLogoutBrush,
         &Brushes::BrushController::getNoLogoutBrush, "NoLogout"},
        {Domain::TileFlag::PvpZone, &Brushes::BrushController::activatePvpZoneBrush,
         &Brushes::BrushController::getPvpZoneBrush, "PvPZone"},
    };

    for (int i = 0; i < 4; ++i) {
      const auto &fc = cases[i];
      const Domain::Position voidPos{30 + i * 2, 10, 7};
      const Domain::Position gndPos{31 + i * 2, 10, 7};
      putGround(map, gndPos, groundType);

      (controller.*fc.activate)();
      auto *brush = (controller.*fc.getter)();
      require(!brush->canDraw(map, voidPos), "FlagBrush allowed void tile");
      require(brush->canDraw(map, gndPos), "FlagBrush rejected ground tile");

      Brushes::DrawContext ctx;
      ctx.ownerBrushId = registry.getBrushId(brush);
      auto *tile = map.getTile(gndPos);
      map.clearChanges();
      brush->draw(map, tile, ctx);
      require(tile->hasFlag(fc.flag) && map.hasChanges(),
              "FlagBrush::draw failed to set flag or mark map changed");

      // F2: no-op draw with same flag & ownerBrushId must NOT bump modified state
      map.clearChanges();
      const uint32_t revAfterDraw = map.getRevision();
      brush->draw(map, tile, ctx);
      require(!map.hasChanges() && map.getRevision() == revAfterDraw,
              "F2: FlagBrush::draw no-op mutated map modified state");

      // Undraw removes flag and marks changed
      map.clearChanges();
      brush->undraw(map, tile);
      require(!tile->hasFlag(fc.flag) && map.hasChanges(),
              "FlagBrush::undraw failed to remove flag or mark changed");

      // F2: no-op undraw on unflagged tile must NOT bump modified state
      map.clearChanges();
      const uint32_t revAfterUndraw = map.getRevision();
      brush->undraw(map, tile);
      require(!map.hasChanges() && map.getRevision() == revAfterUndraw,
              "F2: FlagBrush::undraw no-op mutated map modified state");
    }
  }

  // OTBM round-trip for all 4 playable flags + Refresh
  {
    Domain::ItemDefinitionStore store;
    store.setItems({*groundType});

    Domain::ChunkedMap map;
    map.createNew(64, 64, 1098, static_cast<uint32_t>(IO::OtbmVersion::V3), 3, 57);
    const std::pair<Domain::Position, Domain::TileFlag> flagTiles[] = {
        {{10, 10, 7}, Domain::TileFlag::ProtectionZone},
        {{11, 10, 7}, Domain::TileFlag::NoPvp},
        {{12, 10, 7}, Domain::TileFlag::NoLogout},
        {{13, 10, 7}, Domain::TileFlag::PvpZone},
        {{14, 10, 7}, Domain::TileFlag::Refresh},
        {{15, 10, 7},
         Domain::TileFlag::ProtectionZone | Domain::TileFlag::NoPvp |
             Domain::TileFlag::NoLogout | Domain::TileFlag::PvpZone |
             Domain::TileFlag::Refresh},
    };
    for (const auto &[pos, flag] : flagTiles) {
      putGround(map, pos, groundType);
      map.getTile(pos)->setFlags(flag);
    }

    const auto otbmPath =
        std::filesystem::temp_directory_path() / "tme_csf_flags_roundtrip.otbm";
    const auto wRes =
        IO::OtbmWriter::write(otbmPath, map, IO::OtbmVersion::V3, &store);
    require(wRes.success, "Flag OTBM write failed");
    const auto rRes = IO::OtbmReader::read(otbmPath, &store);
    std::error_code ec;
    std::filesystem::remove(otbmPath, ec);
    require(rRes.success && rRes.map != nullptr, "Flag OTBM read failed");
    for (const auto &[pos, expectedFlag] : flagTiles) {
      const auto *rt = rRes.map->getTile(pos);
      require(rt && rt->getFlags() == expectedFlag,
              "Flag OTBM round-trip lost or altered TileFlag bits");
    }
  }
}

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
