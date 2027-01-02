#pragma once

    const MapEditor::Domain::Position decoCenterPos{45, 24, 7};
    const MapEditor::Domain::Position decoRightPos{46, 24, 7};
    for (const auto &pos :
         std::array{decoLeftPos, decoCenterPos, decoRightPos}) {
      ::TestHarness::setTestBrush(controller, groundBrush);
      require(controller.applyBrush(pos),
              "wall decoration support ground paint failed");
      ::TestHarness::setTestBrush(controller, doorWallBrush);
      require(controller.applyBrush(pos), "wall decoration base wall paint failed");
    }

    ::TestHarness::setTestBrush(controller, mossyWallBrush);
    require(controller.applyBrush(decoCenterPos),
            "wall decoration brush paint failed");
    auto *decoTile = map.getTile(decoCenterPos);
    require(decoTile != nullptr && decoTile->getItemCount() > 1,
            "wall decoration brush did not stack over the base wall");
    const auto decorationCountBeforeRebuild =
        countOwnedItems(*decoTile, *mossyWallBrush);
    require(decorationCountBeforeRebuild > 0,
            "wall decoration brush did not place an owned decoration item");

    ::TestHarness::setTestBrush(controller, doorWallBrush);
    require(controller.eraseBrush(decoLeftPos),
            "wall decoration neighbor erase failed");
    decoTile = map.getTile(decoCenterPos);
    require(decoTile != nullptr, "wall decoration tile missing after rebuild");
    const auto decorationCountAfterRebuild =
        countOwnedItems(*decoTile, *mossyWallBrush);
    require(decorationCountAfterRebuild == decorationCountBeforeRebuild,
            "wall rebuild collapsed the stacked wall decoration");

    const std::array normalDoorCenters{
        MapEditor::Domain::Position{47, 20, 7},
        MapEditor::Domain::Position{51, 20, 7},
    };
    for (const auto &centerPos : normalDoorCenters) {
      ::TestHarness::setTestBrush(controller, groundBrush);
      require(controller.applyBrush({centerPos.x - 1, centerPos.y, centerPos.z}),
              "normal door left support ground paint failed");
      ::TestHarness::setTestBrush(controller, groundBrush);
      require(controller.applyBrush(centerPos),
              "normal door center ground paint failed");
      ::TestHarness::setTestBrush(controller, groundBrush);
      require(controller.applyBrush({centerPos.x + 1, centerPos.y, centerPos.z}),
              "normal door right support ground paint failed");
      ::TestHarness::setTestBrush(controller, doorWallBrush);
      require(controller.applyBrush({centerPos.x - 1, centerPos.y, centerPos.z}),
              "normal door left wall paint failed");
      require(controller.applyBrush(centerPos), "normal door center wall paint failed");
      require(controller.applyBrush({centerPos.x + 1, centerPos.y, centerPos.z}),
              "normal door right wall paint failed");
    }

    ::TestHarness::setTestBrush(controller, controller.getNormalDoorBrush());
    require(controller.applyBrush(normalDoorCenters[0]),
            "normal door paint without shift failed");
    const auto *normalDoorTile = map.getTile(normalDoorCenters[0]);
    require(normalDoorTile != nullptr && normalDoorTile->getItemCount() > 0,
            "normal door tile lookup failed");
    const auto normalDoorId =
        normalDoorTile->getItem(normalDoorTile->getItemCount() - 1)->getServerId();

    ::TestHarness::setTestBrush(controller, controller.getLockedDoorBrush());
    require(controller.applyBrush(normalDoorCenters[1]),
            "locked door paint failed");
    const auto *lockedDoorTile = map.getTile(normalDoorCenters[1]);
    require(lockedDoorTile != nullptr && lockedDoorTile->getItemCount() > 0,
            "locked door tile lookup failed");
    const auto lockedDoorId =
        lockedDoorTile->getItem(lockedDoorTile->getItemCount() - 1)->getServerId();
    require(normalDoorId != lockedDoorId,
            "locked door brush did not choose a different variant");

    const MapEditor::Domain::Position carpetPos{34, 20, 7};
    ::TestHarness::setTestBrush(controller, groundBrush);
    require(controller.applyBrush(carpetPos), "carpet test ground paint failed");
    ::TestHarness::setTestBrush(controller, carpetBrush);
    require(controller.applyBrush(carpetPos), "carpet brush paint failed");
    require(map.getTile(carpetPos) != nullptr &&
                map.getTile(carpetPos)->getItemCount() > 0,
            "carpet brush did not place aligned items");
    clearTileBrushOwnership(*map.getTile(carpetPos));
    require(controller.resolveBrushFromTile(*map.getTile(carpetPos),
                                            PickMode::Carpet)
                .has_value(),
            "legacy carpet selection fallback failed");

    const MapEditor::Domain::Position tableSupportPos{36, 20, 7};
    const MapEditor::Domain::Position tablePos{37, 20, 7};
    ::TestHarness::setTestBrush(controller, groundBrush);
    require(controller.applyBrush(tableSupportPos),
            "table support ground paint failed");
    ::TestHarness::setTestBrush(controller, groundBrush);
    require(controller.applyBrush(tablePos), "table test ground paint failed");
    ::TestHarness::setTestBrush(controller, tableBrush);
    require(controller.applyBrush(tableSupportPos),
            "table support brush paint failed");
    require(controller.applyBrush(tablePos), "table brush paint failed");
    require(map.getTile(tableSupportPos) != nullptr &&
                map.getTile(tableSupportPos)->getItemCount() > 0,
            "table support brush did not place aligned items");
    require(map.getTile(tablePos) != nullptr &&
                map.getTile(tablePos)->getItemCount() > 0,
            "table brush did not place aligned items");
    require(::TestHarness::selectTestBrushFromTile(controller, *map.getTile(tablePos), PickMode::Table),
            "table brush reselection failed");
    clearTileBrushOwnership(*map.getTile(tablePos));
    require(controller.resolveBrushFromTile(*map.getTile(tablePos),
                                            PickMode::Table)
                .has_value(),
            "legacy table selection fallback failed");

    const MapEditor::Domain::Position rotatePos{38, 20, 7};
    ::TestHarness::setTestBrush(controller, groundBrush);
    require(controller.applyBrush(rotatePos), "rotate test ground paint failed");
    auto *rotatableRawBrush =
        dynamic_cast<MapEditor::Brushes::RawBrush *>(registry.getOrCreateRAWBrush(1650));
    require(rotatableRawBrush != nullptr, "rotatable raw brush creation failed");
    MapEditor::Domain::ItemType rotatableType;
    rotatableType.server_id = 1650;
    rotatableType.client_id = 1650;
    rotatableType.rotateTo = 1651;
    rotatableRawBrush->setCachedType(&rotatableType);
    ::TestHarness::setTestBrush(controller, rotatableRawBrush);
    require(controller.applyBrush(rotatePos), "rotatable raw brush paint failed");
    auto *rotateTile = map.getTile(rotatePos);
    require(rotateTile != nullptr && tileContainsItemId(*rotateTile, 1650),
            "rotatable raw brush did not place the expected item");
    require(controller.canRotateItemAt(rotatePos),
            "rotate controller did not identify rotatable item");
    require(controller.rotateItemAt(rotatePos), "rotate controller failed");
    require(tileContainsItemId(*rotateTile, 1651),
            "rotate controller did not advance item to rotateTo target");

    MapEditor::Services::Selection::SelectionService selection;
    selection.selectTile(&map, cavePos);
    require(!selection.getEntriesAt(cavePos).empty(),
            "selection did not include the painted tile entries");
    selection.selectTile(&map, rawPos);
    require(selection.getPositions().size() >= 2,
            "selection did not preserve multi-tile selection");

    const MapEditor::Domain::Position housePos{40, 20, 7};
    controller.getHouseBrush()->setHouseId(42);
    ::TestHarness::setTestBrush(controller, controller.getHouseBrush());
    require(controller.applyBrush(housePos), "house brush paint failed");
    auto *houseTile = map.getTile(housePos);
    require(houseTile != nullptr && houseTile->getHouseId() == 42,
            "house brush did not assign the house id");
    auto *house = map.getMutableHouse(42);
    require(house != nullptr, "house metadata was not created");
    house->town_id = 1;
    require(::TestHarness::selectTestBrushFromTile(controller, *houseTile, PickMode::House),
            "house brush reselection failed");
    require(controller.getHouseBrush()->getHouseId() == 42,
            "house brush reselection lost the selected house id");

    const MapEditor::Domain::Position houseExitPos{41, 20, 7};
    ::TestHarness::setTestBrush(controller, groundBrush);
    require(controller.applyBrush(houseExitPos),
            "house exit ground paint failed");
    controller.getHouseExitBrush()->setHouseId(42);
    ::TestHarness::setTestBrush(controller, controller.getHouseExitBrush());
    require(controller.applyBrush(houseExitPos), "house exit paint failed");
    require(map.getHouse(42)->entry_position == houseExitPos,
            "house exit position was not stored");
    auto *houseExitTile = map.getTile(houseExitPos);
    require(houseExitTile != nullptr, "house exit tile does not exist");
    require(::TestHarness::selectTestBrushFromTile(controller, *houseExitTile, PickMode::HouseExit),
            "house exit brush reselection failed");
    require(controller.getHouseExitBrush()->getHouseId() == 42,
            "house exit reselection lost the owning house id");

    const MapEditor::Domain::Position waypointPos{42, 20, 7};
    ::TestHarness::setTestBrush(controller, groundBrush);
    require(controller.applyBrush(waypointPos),
            "waypoint ground paint failed");
    controller.getWaypointBrush()->setWaypointName("smoke-waypoint");
    ::TestHarness::setTestBrush(controller, controller.getWaypointBrush());
    require(controller.applyBrush(waypointPos), "waypoint brush paint failed");
    require(map.getWaypointAt(waypointPos) != nullptr,
            "waypoint metadata was not stored");
    auto *waypointTile = map.getTile(waypointPos);
    require(waypointTile != nullptr, "waypoint tile does not exist");
    require(::TestHarness::selectTestBrushFromTile(controller, *waypointTile, PickMode::Waypoint),
            "waypoint brush reselection failed");
    require(controller.getWaypointBrush()->getWaypointName() == "smoke-waypoint",
            "waypoint reselection lost the waypoint name");

    const MapEditor::Domain::Position spawnPos{43, 20, 7};
    ::TestHarness::setTestBrush(controller, controller.getSpawnBrush());
    require(controller.applyBrush(spawnPos), "spawn brush paint failed");
    auto *spawnTile = map.getTile(spawnPos);
    require(spawnTile != nullptr && spawnTile->hasSpawn(),
            "spawn metadata was not stored");
    require(::TestHarness::selectTestBrushFromTile(controller, *spawnTile, PickMode::Spawn),
            "spawn brush reselection failed");
    require(controller.getCurrentBrush() != nullptr &&
                controller.getCurrentBrush()->getType() == MapBrushType::Spawn,
            "spawn reselection did not activate the spawn brush");

    const MapEditor::Domain::Position zonePos{44, 20, 7};
    ::TestHarness::setTestBrush(controller, groundBrush);
    require(controller.applyBrush(zonePos), "zone test ground paint failed");
    ::TestHarness::setTestBrush(controller, controller.getPZBrush());
    require(controller.applyBrush(zonePos), "zone brush paint failed");
    auto *zoneTile = map.getTile(zonePos);
    require(zoneTile != nullptr &&
                zoneTile->hasFlag(MapEditor::Domain::TileFlag::ProtectionZone),
            "zone flag was not stored");
    require(::TestHarness::selectTestBrushFromTile(controller, *zoneTile, PickMode::ProtectionZone),
            "zone brush reselection failed");
    clearTileBrushOwnership(*zoneTile);
    require(controller.resolveBrushFromTile(*zoneTile, PickMode::ProtectionZone)
                .has_value(),
            "legacy zone selection fallback failed");

    const MapEditor::Domain::Position erasePos{45, 20, 7};
    ::TestHarness::setTestBrush(controller, groundBrush);
    require(controller.applyBrush(erasePos), "eraser test ground paint failed");
    ::TestHarness::setTestBrush(controller, rawBrush);
    require(controller.applyBrush(erasePos), "eraser test raw paint failed");
    ::TestHarness::setTestBrush(controller, controller.getSpawnBrush());
    require(controller.applyBrush(erasePos), "eraser test spawn paint failed");
    ::TestHarness::setTestBrush(controller, controller.getPZBrush());
    require(controller.applyBrush(erasePos), "eraser test zone paint failed");
    controller.getWaypointBrush()->setWaypointName("erase-me");
    ::TestHarness::setTestBrush(controller, controller.getWaypointBrush());
    require(controller.applyBrush(erasePos), "eraser test waypoint paint failed");
    controller.getHouseBrush()->setHouseId(99);
    ::TestHarness::setTestBrush(controller, controller.getHouseBrush());
    require(controller.applyBrush(erasePos), "eraser test house paint failed");
    auto *eraseTile = map.getTile(erasePos);
    require(eraseTile != nullptr, "eraser test tile missing");
    eraseTile->addHouseExitId(99);
    eraseTile->setCreature(std::make_unique<MapEditor::Domain::Creature>("Rat"));

    map.setZoneStore(std::make_unique<MapEditor::Domain::CanaryZoneStore>());
    auto *canaryZones = map.getCanaryZoneStore();
    require(canaryZones != nullptr, "canary zone store setup failed");
    canaryZones->addZone(7, "eraser-zone");
    canaryZones->addZoneId(erasePos, 7);
    require(map.getZoneStore()->hasDataAt(erasePos), "zone store entry missing");

    // Complex item (actionId != 0) must be preserved when leaveUniqueItems=true
    auto complexItem = std::make_unique<MapEditor::Domain::Item>(9002);
    complexItem->setActionId(100);
    eraseTile->addItem(std::move(complexItem));

    // Use a real registered border item from a loaded GroundBrush
    uint16_t registeredBorderId = 0;
    if (auto *sandGb = dynamic_cast<MapEditor::Brushes::GroundBrush *>(sandBrush)) {
      for (const auto &rule : sandGb->getBorderRules()) {
        for (size_t e = 0; e < 14 && registeredBorderId == 0; ++e) {
          registeredBorderId = static_cast<uint16_t>(
              rule.block.getPrimaryItem(static_cast<EdgeType>(e)));
        }
        if (registeredBorderId != 0) break;
      }
    }
    require(registeredBorderId != 0 && registry.isRegisteredBorderItem(registeredBorderId),
            "failed to locate a registered border item for eraser test");
    eraseTile->addItem(std::make_unique<MapEditor::Domain::Item>(registeredBorderId));

    // Normal EraserBrush::draw() preserves ground, complex item, registered border,
    // and ALL metadata/zone store data.
    settings.setEraserLeaveUniqueItems(true);
    ::TestHarness::setTestBrush(controller, controller.getEraserBrush());
    {
      MapEditor::Brushes::DrawContext eraserCtx;
      eraserCtx.brushRegistry = &registry;
      eraserCtx.brushSettings = &settings;
      controller.getEraserBrush()->draw(map, eraseTile, eraserCtx);
    }
    require(eraseTile->getGround() != nullptr, "normal erase must preserve ground");
    require(!tileContainsItemId(*eraseTile, 2160), "normal erase must remove plain RAW item");
    require(tileContainsItemId(*eraseTile, 9002), "normal erase must preserve complex item");
    require(tileContainsItemId(*eraseTile, registeredBorderId),
            "normal erase must preserve registered border item");
    require(eraseTile->hasSpawn() && eraseTile->hasCreature() &&
                eraseTile->hasFlag(MapEditor::Domain::TileFlag::ProtectionZone) &&
                eraseTile->getHouseId() == 99 && eraseTile->getHouseExitHouseId() == 99 &&
                map.getWaypointAt(erasePos) != nullptr &&
                map.getZoneStore()->hasDataAt(erasePos),
            "normal erase must preserve spawn/creature/flags/house/exit/waypoint/zones");

    // Ctrl super-undraw removes plain border AND plain ground, preserving complex & metadata.
    require(controller.eraseBrush(erasePos), "eraser brush super-undraw failed");
    require(eraseTile->getGround() == nullptr, "super-undraw must remove plain ground");
    require(!tileContainsItemId(*eraseTile, registeredBorderId),
            "super-undraw must remove plain border item");
    require(tileContainsItemId(*eraseTile, 9002), "super-undraw must preserve complex item");
    require(eraseTile->hasSpawn() && eraseTile->hasCreature() &&
                eraseTile->hasFlag(MapEditor::Domain::TileFlag::ProtectionZone) &&
                eraseTile->getHouseId() == 99 && eraseTile->getHouseExitHouseId() == 99 &&
                map.getWaypointAt(erasePos) != nullptr &&
                map.getZoneStore()->hasDataAt(erasePos),
            "super-undraw must preserve spawn/creature/flags/house/exit/waypoint/zones");

    // EraserResolver must rebuild adjacent WallBrush when erasing via AutoborderEngine.
    {
      const MapEditor::Domain::Position wA{10, 40, 7};
      const MapEditor::Domain::Position wB{9, 40, 7};
      ::TestHarness::setTestBrush(controller, groundBrush);
      require(controller.applyBrush(wA) && controller.applyBrush(wB), "eraser resolver ground failed");
      ::TestHarness::setTestBrush(controller, doorWallBrush);
      require(controller.applyBrush(wA) && controller.applyBrush(wB), "eraser resolver walls failed");
      const uint16_t horizBefore = map.getTile(wA)->getItem(0)->getServerId();
      MapEditor::Services::Autoborder::AutoborderEngine eraserEngine;
      MapEditor::Services::Autoborder::PlacementIntent eraseIntent;
      eraseIntent.brush = controller.getEraserBrush();
      eraseIntent.mode = MapEditor::Services::Autoborder::PlacementMode::Draw;
      eraseIntent.positions = {wB};
      eraseIntent.context.brushRegistry = &registry;
      eraseIntent.context.brushSettings = &settings;
      MapEditor::Services::Autoborder::AutoborderScratch scratch;
      MapEditor::Services::Autoborder::TileDiffList diffs;
      eraserEngine.planInto(map, eraseIntent, scratch, diffs, false);
      require(!diffs.empty(), "EraserResolver plan must emit diffs");
      MapEditor::Services::Autoborder::applyTileDiffs(map, std::move(diffs));
      const auto *afterWall = map.getTile(wA);
      require(afterWall && afterWall->getItemCount() > 0 &&
                  afterWall->getItem(0)->getServerId() != horizBefore,
              "EraserResolver did not rebuild surviving neighbor wall");
    }

    // Phase 1 RawBrush + TilesetXmlReader validation tests
    {
      MapEditor::Domain::ChunkedMap rawMap;
      rawMap.createNew(16, 16, 1098);
      MapEditor::Domain::History::HistoryManager rawHist;
      MapEditor::Services::BrushSettingsService rawSettings;
      rawSettings.setStandardSize(0);
      MapEditor::Brushes::BrushController rawCtrl;
      rawCtrl.initialize(&rawMap, &rawHist, nullptr);
      rawCtrl.setBrushRegistry(&registry);
      rawCtrl.setBrushSettingsService(&rawSettings);

      const MapEditor::Domain::Position rPos{4, 4, 7};
      ::TestHarness::setTestBrush(rawCtrl, groundBrush);
      require(rawCtrl.applyBrush(rPos), "raw reset fixture ground failed");
      require(rawMap.getTile(rPos)->getGroundBrushId() != MapEditor::Brushes::InvalidBrushId,
              "fixture ground must have valid groundBrushId");
      auto *rawGnd = dynamic_cast<MapEditor::Brushes::RawBrush *>(registry.getOrCreateRAWBrush(9101));
      MapEditor::Domain::ItemType rawGndType;
      rawGndType.server_id = 9101;
      rawGndType.client_id = 9101;
      rawGndType.group = MapEditor::Domain::ItemGroup::Ground;
      rawGnd->setCachedType(&rawGndType);
      ::TestHarness::setTestBrush(rawCtrl, rawGnd);
      require(rawCtrl.applyBrush(rPos), "raw ground overwrite failed");
      require(rawMap.getTile(rPos)->getGroundBrushId() == MapEditor::Brushes::InvalidBrushId,
              "replacing brushed ground with RAW ground must reset groundBrushId");

      // rawLikeSimone == false stacks top_order == 2 items
      auto *b2a = dynamic_cast<MapEditor::Brushes::RawBrush *>(registry.getOrCreateRAWBrush(9102));
      auto *b2b = dynamic_cast<MapEditor::Brushes::RawBrush *>(registry.getOrCreateRAWBrush(9103));
      MapEditor::Domain::ItemType b2tA, b2tB;
      b2tA.server_id = 9102; b2tA.client_id = 9102;
      b2tA.flags = MapEditor::Domain::ItemFlag::AlwaysOnBottom; b2tA.always_on_top_order = 2;
      b2tB.server_id = 9103; b2tB.client_id = 9103;
      b2tB.flags = MapEditor::Domain::ItemFlag::AlwaysOnBottom; b2tB.always_on_top_order = 2;
      b2a->setCachedType(&b2tA); b2b->setCachedType(&b2tB);
      rawSettings.setRawLikeSimone(false);
      ::TestHarness::setTestBrush(rawCtrl, b2a);
      require(rawCtrl.applyBrush(rPos), "b2a apply failed");
      ::TestHarness::setTestBrush(rawCtrl, b2b);
      require(rawCtrl.applyBrush(rPos), "b2b apply failed");
      require(tileContainsItemId(*rawMap.getTile(rPos), 9102) &&
                  tileContainsItemId(*rawMap.getTile(rPos), 9103),
              "rawLikeSimone=false must stack order-2 items");

      // Multi-tile erase with empty center still erases occupied outer tile
      const MapEditor::Domain::Position emptyCenter{10, 10, 7};
      const MapEditor::Domain::Position occupiedOuter{11, 10, 7};
      auto *rawPlain = dynamic_cast<MapEditor::Brushes::RawBrush *>(registry.getOrCreateRAWBrush(9104));
      MapEditor::Domain::ItemType rawPlainType;
      rawPlainType.server_id = 9104; rawPlainType.client_id = 9104;
      rawPlain->setCachedType(&rawPlainType);
      ::TestHarness::setTestBrush(rawCtrl, rawPlain);
      rawSettings.setStandardSize(0);
      require(rawCtrl.applyBrush(occupiedOuter), "outer raw paint failed");
      rawSettings.setStandardSize(2);
      require(rawCtrl.eraseBrush(emptyCenter), "multi-tile erase with null center must erase outer tile");
      const auto *outerAfterErase = rawMap.getTile(occupiedOuter);
      require(!outerAfterErase || !tileContainsItemId(*outerAfterErase, 9104),
              "occupied outer tile was not erased when center was empty");

      // No-op undraw does not mark map changed
      const uint32_t rawRevBefore = rawMap.getRevision();
      rawPlain->undraw(rawMap, rawMap.getTile(rPos));
      require(rawMap.getRevision() == rawRevBefore,
              "RawBrush::undraw no-op must not mark map changed");

      // TilesetXmlReader swaps inverted fromid > toid (Redux parity), deduplicates,
      // and rejects id > 65535
      MapEditor::Brushes::BrushRegistry badReg;
      MapEditor::Domain::Tileset::TilesetRegistry badTs;
      MapEditor::Brushes::Xml::TilesetXmlReader badReader(badReg, badTs);
      const fs::path badPath = tempDir / "bad_ranges.xml";
      writeTextFile(badPath,
                    "<tileset name=\"BadRanges\">"
                    "<item fromid=\"502\" toid=\"500\"/><item id=\"501\"/><item id=\"70000\"/><item id=\"1000\"/>"
                    "</tileset>");
      require(badReader.loadTilesetFile(badPath), "bad_ranges tileset load failed");
      auto *loadedBad = badTs.getTileset("BadRanges");
      require(loadedBad != nullptr && loadedBad->size() == 4,
              "TilesetXmlReader must swap inverted ranges, deduplicate, and reject id>65535");
    }

    const fs::path housesXml = tempDir / "houses.xml";
    require(MapEditor::IO::HouseXmlWriter::write(housesXml, map),
            "houses.xml write failed");
    MapEditor::Domain::ChunkedMap houseRoundTrip;
    const auto houseRead = MapEditor::IO::HouseXmlReader::read(housesXml, houseRoundTrip);
    require(houseRead.success, "houses.xml read failed");
    const auto *roundTripHouse = houseRoundTrip.getHouse(42);
    require(roundTripHouse != nullptr &&
                roundTripHouse->entry_position == houseExitPos,
            "house entry position was not preserved");

    const fs::path spawnsXml = tempDir / "spawns.xml";
    require(MapEditor::IO::SpawnXmlWriter::write(
                spawnsXml, map, MapEditor::IO::SpawnWriteOptions{})
                .success,
            "spawns.xml write failed");
    MapEditor::Domain::ChunkedMap spawnRoundTrip;
    const auto spawnRead = MapEditor::IO::SpawnXmlReader::read(spawnsXml, spawnRoundTrip);
    require(spawnRead.success, "spawns.xml read failed");
    const auto *roundTripSpawnTile = spawnRoundTrip.getTile(spawnPos);
    require(roundTripSpawnTile != nullptr && roundTripSpawnTile->hasSpawn(),
            "spawn state was not preserved");

    const fs::path otbmPath = tempDir / "brush-smoke.otbm";
    const auto writeResult = MapEditor::IO::OtbmWriter::write(
        otbmPath, map, MapEditor::IO::OtbmVersion::V3);
    require(writeResult.success, "OTBM write failed");
    const auto readResult = MapEditor::IO::OtbmReader::read(otbmPath);
    require(readResult.success && readResult.map != nullptr,
            "OTBM read failed");
    const auto *roundTripWaypoint = readResult.map->getWaypointAt(waypointPos);
    require(roundTripWaypoint != nullptr &&
                roundTripWaypoint->name == "smoke-waypoint",
            "waypoint OTBM round-trip failed");
    const auto *roundTripHouseTile = readResult.map->getTile(housePos);
    require(roundTripHouseTile != nullptr &&
                roundTripHouseTile->getHouseId() == 42,
            "house tile OTBM round-trip failed");

