#pragma once

    for (const auto *brush : {static_cast<const MapEditor::Brushes::IBrush *>(
                                  controller.getSpawnBrush()),
                              static_cast<const MapEditor::Brushes::IBrush *>(
                                  controller.getHouseBrush()),
                              static_cast<const MapEditor::Brushes::IBrush *>(
                                  controller.getHouseExitBrush()),
                              static_cast<const MapEditor::Brushes::IBrush *>(
                                  controller.getWaypointBrush()),
                              static_cast<const MapEditor::Brushes::IBrush *>(
                                  controller.getOptionalBorderBrush()),
                              static_cast<const MapEditor::Brushes::IBrush *>(
                                  controller.getEraserBrush()),
                              static_cast<const MapEditor::Brushes::IBrush *>(
                                  controller.getPZBrush())}) {
      const auto resolvedPreview =
          MapEditor::UI::Utils::ResolveBrushPreview(brush, nullptr, nullptr);
      require(!resolvedPreview.fallbackLabel.empty(),
              "symbolic preview fallback label should not be empty");
    }

    settings.setStandardSize(2);
    ::TestHarness::setTestBrush(controller, groundBrush);
    previewService.updateCursor({40, 40, 7});
    previewService.prepare();
    require(previewService.hasPreview(), "ground brush preview is inactive");
    require(previewService.getPreviewTiles().size() ==
                settings.getCachedOffsets().size(),
            "ground preview does not expand with brush settings");

    settings.setStandardSize(0);
    previewService.regenerate();

    const MapEditor::Domain::Position cavePos{20, 20, 7};
    require(controller.applyBrush(cavePos), "ground brush paint failed");
    auto *caveTile = map.getTile(cavePos);
    require(caveTile != nullptr && caveTile->hasGround(),
            "ground brush did not create ground");
    require(::TestHarness::selectTestBrushFromTile(controller, *caveTile, PickMode::Ground),
            "ground brush reselection failed");
    require(controller.getCurrentBrush() == groundBrush,
            "ground reselection chose the wrong brush");
    ::TestHarness::setTestBrush(controller, wallBrush);
    const auto caveResolution =
        controller.resolveBrushFromTile(*caveTile, PickMode::Ground);
    require(caveResolution.has_value() && caveResolution->brush == groundBrush,
            "ground resolver did not identify the cave brush");
    require(controller.getCurrentBrush() == wallBrush,
            "non-mutating ground resolver changed the active brush");

    auto stackedBorderItem = std::make_unique<MapEditor::Domain::Item>(60000);
    stackedBorderItem->setOwnerBrushId(registry.getBrushId(sandBrush));
    caveTile->addItemDirect(std::move(stackedBorderItem));
    const auto stackedGroundResolution =
        controller.resolveBrushFromTile(*caveTile, PickMode::Ground);
    require(stackedGroundResolution.has_value() &&
                stackedGroundResolution->brush == groundBrush,
            "ground resolver was confused by border stack ownership");
    require(controller.resolveBrushFromTile(*caveTile, PickMode::Ground).has_value(),
            "context menu should offer ground brush selection on bordered ground");

    MapEditor::AppLogic::CanvasModeCoordinator smokeMode(controller);
    require(smokeMode.toggleSelectionTool(),
            "spacebar-style toggle should switch to selection mode");
    require(!controller.hasBrush(),
            "selection mode toggle did not clear the active brush");
    require(smokeMode.toggleSelectionTool(),
            "spacebar-style toggle should restore the last brush");
    require(controller.getCurrentBrush() == wallBrush,
            "selection mode toggle did not restore the previous brush");
      clearTileBrushOwnership(*caveTile);
      const auto legacyGroundResolution =
          controller.resolveBrushFromTile(*caveTile, PickMode::Ground);
      require(legacyGroundResolution.has_value() &&
                  legacyGroundResolution->brush == groundBrush,
              "legacy ground selection fallback failed");

      auto contextMap = std::make_unique<MapEditor::Domain::ChunkedMap>();
      contextMap->createNew(32, 32, 1098);
      const MapEditor::Domain::Position contextPos{6, 6, 7};
      auto contextTile = std::make_unique<MapEditor::Domain::Tile>(contextPos);
      contextTile->setGround(std::make_unique<MapEditor::Domain::Item>(101));
      auto contextTopItem = std::make_unique<MapEditor::Domain::Item>(202);
      auto *contextTopItemPtr = contextTopItem.get();
      contextTile->addItem(std::move(contextTopItem));
      contextMap->setTile(contextPos, std::move(contextTile));

      auto contextDocument =
          std::make_unique<MapEditor::Domain::MapInstance>(std::move(contextMap));
      MapEditor::AppLogic::EditorSession contextSession(
          std::move(contextDocument), 1);
      MapEditor::Domain::SelectionSettings selectionSettings;
      MapEditor::Controllers::MapInputController inputController(
          selectionSettings, nullptr,
          std::make_unique<MapEditor::AppLogic::MapBrushFeedbackCoordinator>());
      MapEditor::Domain::History::HistoryManager contextHistory;
      MapEditor::Brushes::BrushController contextBrushController;
      contextBrushController.initialize(contextSession.getMap(), &contextHistory,
                                       nullptr);
      contextBrushController.setBrushRegistry(&registry);
      ::TestHarness::setTestBrush(contextBrushController, groundBrush);
      MapEditor::AppLogic::CanvasModeCoordinator contextMode(
          contextBrushController);
      inputController.setBrushController(&contextBrushController);
      inputController.setModeCoordinator(&contextMode);

      bool itemPropertiesOpenedWithBrush = false;
      inputController.setOpenPropertyTargetCallback(
          [&itemPropertiesOpenedWithBrush](
              const MapEditor::Services::Properties::PropertyTarget &) {
            itemPropertiesOpenedWithBrush = true;
          });
      inputController.onDoubleClick(contextPos, {0.0f, 0.0f},
                                    &contextSession);
      require(!itemPropertiesOpenedWithBrush,
              "double click should not open item properties while brush mode is active");

      inputController.onRightClick(contextPos, 0, {0.0f, 0.0f}, &contextSession);
      require(!contextBrushController.hasBrush(),
              "right click should toggle out of brush mode before opening context");
      const auto contextEntries =
          contextSession.getSelectionService().getEntriesAt(contextPos);
      const auto *resolvedContextTile = contextSession.getMap()->getTile(contextPos);
      require(contextEntries.size() == 1 &&
                  contextEntries.front().getType() ==
                      MapEditor::Domain::Selection::EntityType::Item &&
                  contextEntries.front().getStackIndex() == 0 &&
                  contextEntries.front().item_id == 202 &&
                  resolvedContextTile != nullptr &&
                  resolvedContextTile->getItem(contextEntries.front().getStackIndex()) ==
                      contextTopItemPtr,
              "right click did not select the top item as context");

      contextSession.getSelectionService().selectTile(contextSession.getMap(),
                                                      contextPos);
      const auto preservedCount =
          contextSession.getSelectionService().getEntriesAt(contextPos).size();
      inputController.onRightClick(contextPos, 0, {0.0f, 0.0f}, &contextSession);
      require(contextSession.getSelectionService().getEntriesAt(contextPos).size() ==
                  preservedCount,
              "right click should preserve existing selection on the clicked tile");

      const MapEditor::Domain::Position emptyContextPos{7, 7, 7};
      inputController.onRightClick(emptyContextPos, 0, {0.0f, 0.0f},
                                   &contextSession);
      require(contextSession.getSelectionService().isEmpty(),
              "right click on empty space should clear stale selection context");

      const MapEditor::Domain::Position seaPos{20, 22, 7};
    const MapEditor::Domain::Position sandPos{21, 22, 7};
    ::TestHarness::setTestBrush(controller, seaBrush);
    require(controller.applyBrush(seaPos), "sea ground paint failed");
    ::TestHarness::setTestBrush(controller, sandBrush);
    require(controller.applyBrush(sandPos), "sand ground paint failed");
    const auto *seaTile = map.getTile(seaPos);
    const auto *sandTile = map.getTile(sandPos);
    require(seaTile != nullptr && sandTile != nullptr, "terrain tiles were not created");
    require(seaTile->getItemCount() > 0 || sandTile->getItemCount() > 0,
            "terrain/autoborder interaction did not create border items");

    const MapEditor::Domain::Position optionalPos{22, 20, 7};
    const MapEditor::Domain::Position optionalNeighborPos{22, 19, 7};
    const MapEditor::Domain::Position optionalVoidPos{23, 19, 7};
    const MapEditor::Domain::Position isolatedPos{25, 25, 7};
    auto *optionalGroundBrush =
        findBrush(registry, "mountain", MapBrushType::Ground);
    require(optionalGroundBrush != nullptr &&
                dynamic_cast<MapEditor::Brushes::GroundBrush *>(optionalGroundBrush)
                    ->hasOptionalBorderRule(),
            "optional-border ground brush (mountain) lookup failed");

    ::TestHarness::setTestBrush(controller, controller.getOptionalBorderBrush());
    require(!controller.getOptionalBorderBrush()->canDraw(map, isolatedPos),
            "optional border canDraw must return false with no optional neighbor");

    ::TestHarness::setTestBrush(controller, optionalGroundBrush);
    require(controller.applyBrush(optionalNeighborPos),
            "optional-border neighbor ground paint failed");
    require(!controller.getOptionalBorderBrush()->canDraw(map, optionalNeighborPos),
            "optional border canDraw must return false on self-optional ground");
    require(controller.getOptionalBorderBrush()->canDraw(map, optionalVoidPos),
            "optional border canDraw must return true on void adjacent to optional ground");
    {
      auto optProvider = previewFactory.createProvider(
          controller.getOptionalBorderBrush(), &settings, &map, &registry);
      require(optProvider != nullptr && optProvider->isActive(),
              "optional border preview provider missing");
      optProvider->updateCursorPosition(optionalVoidPos);
      optProvider->prepare();
      require(!optProvider->getTiles().empty(),
              "optional border AutoborderBrushPreviewProvider must emit preview tiles");
    }

    ::TestHarness::setTestBrush(controller, groundBrush);
    require(controller.applyBrush(optionalPos),
            "optional-border center ground paint failed");
    auto *optionalTile = map.getTile(optionalPos);
    require(optionalTile != nullptr && optionalTile->hasGround(),
            "optional-border test tile has no ground");
    ::TestHarness::setTestBrush(controller, controller.getOptionalBorderBrush());
    require(controller.applyBrush(optionalPos),
            "optional border brush application failed");
    require(optionalTile->hasOptionalBorder(),
            "optional border state was not stored on tile");
    require(::TestHarness::selectTestBrushFromTile(controller, *optionalTile,
                                           PickMode::OptionalBorder),
            "optional border reselection failed");

    const MapEditor::Domain::Position rawPos{24, 20, 7};
    auto *rawBrush = registry.getOrCreateRAWBrush(2160);
    require(rawBrush != nullptr, "raw brush creation failed");
    ::TestHarness::setTestBrush(controller, rawBrush);
    require(controller.applyBrush(rawPos), "raw brush paint failed");
    auto *rawTile = map.getTile(rawPos);
    require(rawTile != nullptr && rawTile->getItemCount() > 0,
            "raw brush did not place an item");
    require(::TestHarness::selectTestBrushFromTile(controller, *rawTile, PickMode::Raw),
            "raw brush reselection failed");
    require(controller.getCurrentItemId().has_value() &&
                controller.getCurrentItemId().value() == 2160,
            "raw brush reselection did not preserve the item id");
    require(controller.resolveBrushFromTile(*rawTile, PickMode::Wall) ==
                std::nullopt,
            "raw tile should not resolve as a wall brush");

    const auto verifyEarthBorder =
        [&](const MapEditor::Domain::Position &center,
            std::initializer_list<MapEditor::Domain::Position> softNeighbors,
            std::string_view label) {
          ::TestHarness::setTestBrush(controller, earthHardBrush);
          require(controller.applyBrush(center), "earth (hard) paint failed");
          ::TestHarness::setTestBrush(controller, earthSoftBrush);
          for (const auto &neighborPos : softNeighbors) {
            require(controller.applyBrush(neighborPos),
                    "earth (soft) paint failed");
          }

          const auto *tile = map.getTile(center);
          require(tile != nullptr, "earth parity tile missing");

          bool hasEarthBorderId21 = false;
          for (const auto &item : tile->getItems()) {
            if (!item) continue;
            auto id = item->getServerId();
            if (id == 5631 || id == 5632 || id == 5637 || id == 5638 ||
                id == 5633 || id == 5634 || id == 5635 || id == 5636 ||
                id == 5647 || id == 5649 || id == 5650 || id == 5651) {
              hasEarthBorderId21 = true;
              break;
            }
          }

          require(!hasEarthBorderId21,
                  std::string(label)
                      .append(" hard earth should skip border against friend soft earth"));
        };

    verifyEarthBorder({60, 20, 7}, {{60, 19, 7}}, "earth north edge (friend)");
    verifyEarthBorder({64, 20, 7}, {{65, 20, 7}}, "earth east edge (friend)");
    verifyEarthBorder({66, 24, 7}, {{66, 25, 7}}, "earth south edge (friend)");
    verifyEarthBorder({62, 24, 7}, {{61, 24, 7}}, "earth west edge (friend)");
    verifyEarthBorder({68, 20, 7}, {{68, 19, 7}, {69, 20, 7}},
                      "earth north-east diagonal (friend)");
    verifyEarthBorder({72, 20, 7}, {{72, 19, 7}, {71, 20, 7}},
                      "earth north-west diagonal (friend)");
    verifyEarthBorder({68, 24, 7}, {{69, 24, 7}, {68, 25, 7}},
                      "earth south-east diagonal (friend)");
    verifyEarthBorder({72, 24, 7}, {{71, 24, 7}, {72, 25, 7}},
                      "earth south-west diagonal (friend)");

    auto doodadProvider = previewFactory.createProvider(doodadBrush, &settings);
    require(doodadProvider != nullptr && doodadProvider->isActive(),
            "doodad preview provider was not created");
    doodadProvider->updateCursorPosition({50, 20, 7});
    doodadProvider->prepare();
    const auto &doodadPreviewTiles = doodadProvider->getTiles();
    require(!doodadPreviewTiles.empty(), "doodad preview is empty");
    require(doodadPreviewTiles.size() > 1 ||
                doodadPreviewTiles.front().relativePosition.x != 0 ||
                doodadPreviewTiles.front().relativePosition.y != 0 ||
                doodadPreviewTiles.front().relativePosition.z != 0,
            "doodad preview did not expose a composite/offset footprint");

    const MapEditor::Domain::Position doodadPos{50, 20, 7};
    const auto doodadTileCountBefore = countTiles(map);
    ::TestHarness::setTestBrush(controller, doodadBrush);
    require(controller.applyBrush(doodadPos), "doodad brush paint failed");
    require(countTiles(map) >= doodadTileCountBefore,
            "doodad paint unexpectedly removed tiles");
    const auto doodadPaintedPos = findTileWithItemsNear(map, doodadPos, 2);
    require(doodadPaintedPos.has_value(),
            "doodad placement did not affect the map");
    auto *doodadTile = map.getTile(*doodadPaintedPos);
    require(doodadTile != nullptr, "doodad tile lookup failed");
    require(::TestHarness::selectTestBrushFromTile(controller, *doodadTile, PickMode::Doodad),
            "doodad brush reselection failed");
    clearTileBrushOwnership(*doodadTile);
    require(controller.resolveBrushFromTile(*doodadTile, PickMode::Doodad)
                .has_value(),
            "legacy doodad selection fallback failed");

    const MapEditor::Domain::Position wallLeftPos{30, 20, 7};
    const MapEditor::Domain::Position wallCenterPos{31, 20, 7};
    const MapEditor::Domain::Position wallRightPos{32, 20, 7};
    ::TestHarness::setTestBrush(controller, groundBrush);
    require(controller.applyBrush(wallLeftPos),
            "left wall ground paint failed");
    ::TestHarness::setTestBrush(controller, groundBrush);
    require(controller.applyBrush(wallCenterPos),
            "center wall ground paint failed");
    ::TestHarness::setTestBrush(controller, groundBrush);
    require(controller.applyBrush(wallRightPos),
            "right wall ground paint failed");
    ::TestHarness::setTestBrush(controller, doorWallBrush);
    require(controller.applyBrush(wallLeftPos), "left wall brush paint failed");
    require(controller.applyBrush(wallCenterPos),
            "center wall brush paint failed");
    require(controller.applyBrush(wallRightPos),
            "right wall brush paint failed");
    auto *wallTile = map.getTile(wallCenterPos);
    require(wallTile != nullptr && wallTile->getItemCount() > 0,
            "wall brush did not place wall items");
    const auto wallItemBeforeDoor =
        wallTile->getItem(wallTile->getItemCount() - 1)->getServerId();
    const auto specialClickItemIndex =
        findFirstOwnedItemIndex(*wallTile, *doorWallBrush);
    require(specialClickItemIndex.has_value(),
            "single-tile wall special click found no owned wall item");
    const auto specialClickItemBefore =
        wallTile->getItem(*specialClickItemIndex)->getServerId();
    const auto expectedSpecialClickItem =
        doorWallTyped->findNextWallVariant(specialClickItemBefore);
    ::TestHarness::setTestBrush(controller, doorWallBrush);
    require(controller.applyBrush(wallCenterPos, MapEditor::Brushes::Modifiers::Alt),
            "single-tile wall special click failed");
    wallTile = map.getTile(wallCenterPos);
    require(wallTile != nullptr, "wall tile missing after special click");
    require(wallTile->getItemCount() > *specialClickItemIndex,
            "wall special click changed the expected stack shape");
    if (expectedSpecialClickItem) {
      require(wallTile->getItem(*specialClickItemIndex)->getServerId() ==
                  *expectedSpecialClickItem,
              "single-tile wall special click selected the wrong variant");
    }
    ::TestHarness::setTestBrush(controller, controller.getMagicDoorBrush());
    require(controller.applyBrush(wallCenterPos), "door brush paint failed");
    require(wallTile->getItemCount() > 0,
            "door brush left the wall tile without any wall items");
    const auto wallItemAfterDoor =
        wallTile->getItem(wallTile->getItemCount() - 1)->getServerId();
    require(wallItemAfterDoor != wallItemBeforeDoor,
            "door brush did not alter the wall tile contents");
    require(tileContainsItemId(*wallTile, 6265),
            "door brush did not place the expected magic door item");
    require(controller.canSwitchDoorAt(wallCenterPos),
            "switch door controller did not identify the placed door");
    require(controller.switchDoorAt(wallCenterPos), "switch door controller failed");
    require(!tileContainsItemId(*wallTile, 6265),
            "switch door controller did not change the active door variant");
    require(::TestHarness::selectTestBrushFromTile(controller, *wallTile, PickMode::Door),
            "door brush reselection failed");
    require(controller.getCurrentBrush() != nullptr &&
                controller.getCurrentBrush()->getType() == MapBrushType::Door,
            "door reselection did not activate a door brush");
    clearTileBrushOwnership(*wallTile);
    require(controller.resolveBrushFromTile(*wallTile, PickMode::Door)
                .has_value(),
            "legacy door selection fallback failed");
    require(controller.eraseBrush(wallCenterPos), "door brush erase failed");
    require(!tileContainsItemId(*wallTile, 6265),
            "door brush erase left the magic door item behind");
    require(tileContainsItemId(*wallTile, wallItemBeforeDoor),
            "door brush erase did not restore the wallized base wall item");
    require(!controller.resolveBrushFromTile(*wallTile, PickMode::Door)
                 .has_value(),
            "door selection fallback still identified a removed door");

    const MapEditor::Domain::Position decoLeftPos{44, 24, 7};
