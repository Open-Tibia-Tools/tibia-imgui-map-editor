#pragma once

    const MapEditor::Domain::Position decoCenterPos{45, 24, 7};
    const MapEditor::Domain::Position decoRightPos{46, 24, 7};
    for (const auto &pos :
         std::array{decoLeftPos, decoCenterPos, decoRightPos}) {
      controller.setBrush(groundBrush);
      require(controller.applyBrush(pos),
              "wall decoration support ground paint failed");
      controller.setBrush(doorWallBrush);
      require(controller.applyBrush(pos), "wall decoration base wall paint failed");
    }

    controller.setBrush(mossyWallBrush);
    require(controller.applyBrush(decoCenterPos),
            "wall decoration brush paint failed");
    auto *decoTile = map.getTile(decoCenterPos);
    require(decoTile != nullptr && decoTile->getItemCount() > 1,
            "wall decoration brush did not stack over the base wall");
    const auto decorationCountBeforeRebuild =
        countOwnedItems(*decoTile, *mossyWallBrush);
    require(decorationCountBeforeRebuild > 0,
            "wall decoration brush did not place an owned decoration item");

    controller.setBrush(doorWallBrush);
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
      controller.setBrush(groundBrush);
      require(controller.applyBrush({centerPos.x - 1, centerPos.y, centerPos.z}),
              "normal door left support ground paint failed");
      controller.setBrush(groundBrush);
      require(controller.applyBrush(centerPos),
              "normal door center ground paint failed");
      controller.setBrush(groundBrush);
      require(controller.applyBrush({centerPos.x + 1, centerPos.y, centerPos.z}),
              "normal door right support ground paint failed");
      controller.setBrush(doorWallBrush);
      require(controller.applyBrush({centerPos.x - 1, centerPos.y, centerPos.z}),
              "normal door left wall paint failed");
      require(controller.applyBrush(centerPos), "normal door center wall paint failed");
      require(controller.applyBrush({centerPos.x + 1, centerPos.y, centerPos.z}),
              "normal door right wall paint failed");
    }

    controller.activateNormalDoorBrush();
    require(controller.applyBrush(normalDoorCenters[0]),
            "normal door paint without shift failed");
    const auto *normalDoorTile = map.getTile(normalDoorCenters[0]);
    require(normalDoorTile != nullptr && normalDoorTile->getItemCount() > 0,
            "normal door tile lookup failed");
    const auto normalDoorId =
        normalDoorTile->getItem(normalDoorTile->getItemCount() - 1)->getServerId();

    controller.activateLockedDoorBrush();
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
    controller.setBrush(groundBrush);
    require(controller.applyBrush(carpetPos), "carpet test ground paint failed");
    controller.setBrush(carpetBrush);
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
    controller.setBrush(groundBrush);
    require(controller.applyBrush(tableSupportPos),
            "table support ground paint failed");
    controller.setBrush(groundBrush);
    require(controller.applyBrush(tablePos), "table test ground paint failed");
    controller.setBrush(tableBrush);
    require(controller.applyBrush(tableSupportPos),
            "table support brush paint failed");
    require(controller.applyBrush(tablePos), "table brush paint failed");
    require(map.getTile(tableSupportPos) != nullptr &&
                map.getTile(tableSupportPos)->getItemCount() > 0,
            "table support brush did not place aligned items");
    require(map.getTile(tablePos) != nullptr &&
                map.getTile(tablePos)->getItemCount() > 0,
            "table brush did not place aligned items");
    require(controller.selectBrushFromTile(*map.getTile(tablePos), PickMode::Table),
            "table brush reselection failed");
    clearTileBrushOwnership(*map.getTile(tablePos));
    require(controller.resolveBrushFromTile(*map.getTile(tablePos),
                                            PickMode::Table)
                .has_value(),
            "legacy table selection fallback failed");

    const MapEditor::Domain::Position rotatePos{38, 20, 7};
    controller.setBrush(groundBrush);
    require(controller.applyBrush(rotatePos), "rotate test ground paint failed");
    auto *rotatableRawBrush =
        dynamic_cast<MapEditor::Brushes::RawBrush *>(registry.getOrCreateRAWBrush(1650));
    require(rotatableRawBrush != nullptr, "rotatable raw brush creation failed");
    MapEditor::Domain::ItemType rotatableType;
    rotatableType.server_id = 1650;
    rotatableType.client_id = 1650;
    rotatableType.rotateTo = 1651;
    rotatableRawBrush->setCachedType(&rotatableType);
    controller.setBrush(rotatableRawBrush);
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
    controller.activateHouseBrush();
    require(controller.applyBrush(housePos), "house brush paint failed");
    auto *houseTile = map.getTile(housePos);
    require(houseTile != nullptr && houseTile->getHouseId() == 42,
            "house brush did not assign the house id");
    auto *house = map.getHouse(42);
    require(house != nullptr, "house metadata was not created");
    house->town_id = 1;
    require(controller.selectBrushFromTile(*houseTile, PickMode::House),
            "house brush reselection failed");
    require(controller.getHouseBrush()->getHouseId() == 42,
            "house brush reselection lost the selected house id");

    const MapEditor::Domain::Position houseExitPos{41, 20, 7};
    controller.setBrush(groundBrush);
    require(controller.applyBrush(houseExitPos),
            "house exit ground paint failed");
    controller.getHouseExitBrush()->setHouseId(42);
    controller.activateHouseExitBrush();
    require(controller.applyBrush(houseExitPos), "house exit paint failed");
    require(map.getHouse(42)->entry_position == houseExitPos,
            "house exit position was not stored");
    auto *houseExitTile = map.getTile(houseExitPos);
    require(houseExitTile != nullptr, "house exit tile does not exist");
    require(controller.selectBrushFromTile(*houseExitTile, PickMode::HouseExit),
            "house exit brush reselection failed");
    require(controller.getHouseExitBrush()->getHouseId() == 42,
            "house exit reselection lost the owning house id");

    const MapEditor::Domain::Position waypointPos{42, 20, 7};
    controller.getWaypointBrush()->setWaypointName("smoke-waypoint");
    controller.activateWaypointBrush();
    require(controller.applyBrush(waypointPos), "waypoint brush paint failed");
    require(map.getWaypointAt(waypointPos) != nullptr,
            "waypoint metadata was not stored");
    auto *waypointTile = map.getTile(waypointPos);
    require(waypointTile != nullptr, "waypoint tile does not exist");
    require(controller.selectBrushFromTile(*waypointTile, PickMode::Waypoint),
            "waypoint brush reselection failed");
    require(controller.getWaypointBrush()->getWaypointName() == "smoke-waypoint",
            "waypoint reselection lost the waypoint name");

    const MapEditor::Domain::Position spawnPos{43, 20, 7};
    controller.activateSpawnBrush();
    require(controller.applyBrush(spawnPos), "spawn brush paint failed");
    auto *spawnTile = map.getTile(spawnPos);
    require(spawnTile != nullptr && spawnTile->hasSpawn(),
            "spawn metadata was not stored");
    require(controller.selectBrushFromTile(*spawnTile, PickMode::Spawn),
            "spawn brush reselection failed");
    require(controller.getCurrentBrush() != nullptr &&
                controller.getCurrentBrush()->getType() == MapBrushType::Spawn,
            "spawn reselection did not activate the spawn brush");

    const MapEditor::Domain::Position zonePos{44, 20, 7};
    controller.activatePZBrush();
    require(controller.applyBrush(zonePos), "zone brush paint failed");
    auto *zoneTile = map.getTile(zonePos);
    require(zoneTile != nullptr &&
                zoneTile->hasFlag(MapEditor::Domain::TileFlag::ProtectionZone),
            "zone flag was not stored");
    require(controller.selectBrushFromTile(*zoneTile, PickMode::ProtectionZone),
            "zone brush reselection failed");
    clearTileBrushOwnership(*zoneTile);
    require(controller.resolveBrushFromTile(*zoneTile, PickMode::ProtectionZone)
                .has_value(),
            "legacy zone selection fallback failed");

    const MapEditor::Domain::Position erasePos{45, 20, 7};
    controller.setBrush(groundBrush);
    require(controller.applyBrush(erasePos), "eraser test ground paint failed");
    controller.setBrush(rawBrush);
    require(controller.applyBrush(erasePos), "eraser test raw paint failed");
    controller.activateSpawnBrush();
    require(controller.applyBrush(erasePos), "eraser test spawn paint failed");
    controller.activatePZBrush();
    require(controller.applyBrush(erasePos), "eraser test zone paint failed");
    controller.getWaypointBrush()->setWaypointName("erase-me");
    controller.activateWaypointBrush();
    require(controller.applyBrush(erasePos), "eraser test waypoint paint failed");
    controller.getHouseBrush()->setHouseId(99);
    controller.activateHouseBrush();
    require(controller.applyBrush(erasePos), "eraser test house paint failed");
    auto *eraseTile = map.getTile(erasePos);
    require(eraseTile != nullptr, "eraser test tile missing");

    // Manually add a border item to verify it is preserved by the eraser
    auto borderItem = std::make_unique<MapEditor::Domain::Item>(9003);
    static MapEditor::Domain::ItemType borderType;
    borderType.server_id = 9003;
    borderType.client_id = 9003;
    borderType.flags = MapEditor::Domain::ItemFlag::AlwaysOnBottom;
    borderType.always_on_top_order = 1;
    borderItem->setType(&borderType);
    eraseTile->addItem(std::move(borderItem));

    controller.activateEraserBrush();
    require(controller.applyBrush(erasePos), "eraser brush paint failed");
    require(eraseTile->getGround() != nullptr && eraseTile->getItemCount() == 1 &&
                eraseTile->getItem(0)->getServerId() == 9003 &&
                !eraseTile->hasSpawn() &&
                !eraseTile->hasFlag(MapEditor::Domain::TileFlag::ProtectionZone) &&
                eraseTile->getHouseId() == 0 &&
                map.getWaypointAt(erasePos) == nullptr,
            "eraser brush did not clear painted tile state while preserving borders");
    eraseTile->clearItems();
    auto smartRes = controller.resolveBrushFromTile(*eraseTile, PickMode::Smart);
    require(smartRes.has_value() && smartRes->brush == groundBrush,
            "erased tile should resolve to ground brush");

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
    require(MapEditor::IO::SpawnXmlWriter::write(spawnsXml, map),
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

