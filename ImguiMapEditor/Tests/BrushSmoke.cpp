#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/BuiltinBrushSet.h"
#include "Brushes/Behaviors/WeightedSelection.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/EraserBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/OptionalBorderBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/WallDecorationBrush.h"
#include "Brushes/Types/BrushUtils.h"
#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Application/Coordination/MapBrushFeedbackCoordinator.h"
#include "Application/EditorSession.h"
#include "Controllers/MapInputController.h"
#include "Domain/ChunkedMap.h"
#include "Domain/House.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MapInstance.h"
#include "Domain/SelectionSettings.h"
#include "Domain/Tileset/TilesetEntry.h"
#include "IO/HouseXmlReader.h"
#include "Brushes/Xml/BrushXmlReader.h"
#include "IO/HouseXmlWriter.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/Otbm/OtbmWriter.h"
#include "IO/SpawnXmlReader.h"
#include "IO/SpawnXmlWriter.h"
#include "Brushes/Xml/TilesetXmlReader.h"
#include "Services/Brushes/BorderLookupService.h"
#include "Services/Brushes/CarpetLookupService.h"
#include "Services/Brushes/TableLookupService.h"
#include "Services/Brushes/WallLookupService.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/AutoborderScratch.h"
#include "Services/Autoborder/TileDiff.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/HotkeyRegistry.h"
#include "Services/Preview/BrushPreviewFactory.h"
#include "Services/Preview/IPreviewProvider.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Preview/RawBrushPreviewProvider.h"
#include "Services/Selection/SelectionService.h"
#include "Services/TilesetService.h"
#include "Core/KeyCodes.h"
#include "UI/Utils/BrushPreviewResolver.h"
#include "Tests/TestEntry.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>

namespace fs = std::filesystem;

#include "BrushSmokeHelpers.h"
#include "BrushSmokeGroundA.h"
#include "BrushSmokeGroundB.h"
#include "BrushSmokeGroundReal.h"
#include "BrushSmokeFeatures.h"
#include "BrushSmokeUndoDoor.h"

TME_TEST_MAIN(BrushSmoke) {
  try {
    const fs::path sourceRoot = BRUSH_SMOKE_SOURCE_DIR;
    const fs::path dataPath = sourceRoot.parent_path() / "data" / "1098";
    const fs::path tempDir =
        fs::temp_directory_path() / "imgui-mapeditor-brush-smoke";
    std::error_code cleanupError;
    fs::remove_all(tempDir, cleanupError);
    fs::create_directories(tempDir);

    require(fs::exists(dataPath / "materials.xml"),
            "data/1098/materials.xml is missing");

    MapEditor::Brushes::BrushRegistry registry;
    const auto hotkeys = MapEditor::Services::HotkeyRegistry::createDefaults();
    require(hotkeys.findByAction("BRUSH_REFRESH_CURRENT") == nullptr,
            "BRUSH_REFRESH_CURRENT (Ctrl+Space) should be removed");
    require(hotkeys.findByAction("BRUSH_TOGGLE_SELECTION_TOOL") != nullptr,
            "brush selection-toggle hotkey binding is missing");
    require(hotkeys.findByAction("BRUSH_RESTORE_LAST") == nullptr &&
                hotkeys.findByKey(MapEditor::Core::KeyCode::Q,
                                  MapEditor::Core::KeyMod::None) == nullptr,
            "BRUSH_RESTORE_LAST (Q) hotkey binding should be removed");
    require(hotkeys.findByAction("BRUSH_VARIATION_PREV") != nullptr,
            "brush variation-prev hotkey binding is missing");
    require(hotkeys.findByAction("BRUSH_VARIATION_NEXT") != nullptr,
            "brush variation-next hotkey binding is missing");
    require(hotkeys.findByAction("BRUSH_SLOT_0") == nullptr &&
                hotkeys.findByAction("BRUSH_STORE_SLOT_0") == nullptr,
            "retired brush slot hotkeys should be removed");
    require(hotkeys.findByAction("ROTATE_ITEM") == nullptr,
            "redundant ROTATE_ITEM action should be removed");
    require(hotkeys.findByKey(MapEditor::Core::KeyCode::R,
                              MapEditor::Core::KeyMod::None) == nullptr,
            "R hotkey should no longer be bound to ROTATE_ITEM");
    require(hotkeys.findByKey(MapEditor::Core::KeyCode::Z,
                              MapEditor::Core::KeyMod::None) != nullptr &&
                hotkeys.findByKey(MapEditor::Core::KeyCode::Z,
                                  MapEditor::Core::KeyMod::None)->action_id ==
                    "BRUSH_VARIATION_PREV",
            "Z hotkey must bind to BRUSH_VARIATION_PREV");
    require(hotkeys.findByKey(MapEditor::Core::KeyCode::X,
                              MapEditor::Core::KeyMod::None) != nullptr &&
                hotkeys.findByKey(MapEditor::Core::KeyCode::X,
                                  MapEditor::Core::KeyMod::None)->action_id ==
                    "BRUSH_VARIATION_NEXT",
            "X hotkey must bind to BRUSH_VARIATION_NEXT");
    requireRotateItemAtForwardBackwardAndTopDown();
    require(MapEditor::Brushes::parseDoorType("hatch window") ==
                DoorType::HatchWindow,
            "RME hatch window door spelling did not parse");
    requireBorderSelectionUsesScopedSeed();
    requireGroundBorderMissingAlignDefaultsOuter(tempDir);
    requireGroundBorderZOrderMatchesRme(tempDir);
    requireGroundFriendEnemySemanticsMatchRme(tempDir);
    requireGroundInlineOptionalBorderXml(tempDir);
    requireGroundOuterZilchMaterializesEmptyTile(tempDir);
    requireGroundClearBordersMatchesRme(tempDir);
    requireGroundTerrainPlacementUsesGroundEquivalent(tempDir);
    requireGroundSpecificCaseBorderActions(tempDir);
    requireGroundMultiTileBatchedPlacement(tempDir);
    requireGroundSequentialVsBatchedParity(tempDir);
    const auto hotkeyPath = tempDir / "hotkeys.toml";
    writeTextFile(hotkeyPath,
                  "version = \"1.0\"\n\n[bindings.edit]\nSAVE = { key = \"S\", mods = [\"Ctrl\"] }\n");
    const auto loadedHotkeys = MapEditor::Services::HotkeyRegistry::loadOrCreateDefaults(
        hotkeyPath);
    require(loadedHotkeys.findByAction("SAVE") != nullptr,
            "custom hotkey binding did not load");
    require(loadedHotkeys.findByAction("BRUSH_TOGGLE_SELECTION_TOOL") != nullptr,
            "custom hotkey load did not merge brush defaults");
    MapEditor::Services::TilesetService tilesetService(registry);
    require(tilesetService.loadMaterials(dataPath).ok,
            "materials.xml failed to load");
    require(!tilesetService.getTilesetRegistry().empty(),
            "no tilesets were registered");
    require(!tilesetService.getPaletteRegistry().empty(),
            "no palettes were registered");
    requireRealDataGroundSpecificCaseStack(registry);
    requireRealDataSandSpecificCaseReplaceItem(registry);
    requireRealDataFrozenMudSpecificCaseMatchGroup(registry);
    requireRealDataGroundOuterZilch(registry);
    requireRawBrushPlacementAndParity(registry);
    requireRawBrushAltGroundReplaceParity();
    requireRawBrushSimulatedPreviewParity();
    requireDoodadCtrlEraseOnlyRemovesSelectedDoodad();
    requireSandDuneGroundEquivalentDoesNotOuterBorder(tempDir);


    auto *creatureOthersTileset =
        tilesetService.getTilesetRegistry().getTilesetBySourceFile(
            dataPath / "tilesets/creatures/Others.xml");
    auto *rawOthersTileset =
        tilesetService.getTilesetRegistry().getTilesetBySourceFile(
            dataPath / "tilesets/raw/Others.xml");
    require(creatureOthersTileset != nullptr,
            "creature Others tileset was not registered by source file");
    require(rawOthersTileset != nullptr,
            "raw Others tileset was not registered by source file");
    require(creatureOthersTileset != rawOthersTileset,
            "same-named creature/raw tilesets were merged together");
    require(creatureOthersTileset->size() < rawOthersTileset->size(),
            "creature Others tileset unexpectedly contains raw-scale entries");

    auto *creaturePalette =
        tilesetService.getPaletteRegistry().getPalette("Creature");
    require(creaturePalette != nullptr, "Creature palette lookup failed");
    require(creaturePalette->getTilesetCount() == 1,
            "Creature palette should resolve to one tileset");
    require(creaturePalette->getTilesetAt(0) == creatureOthersTileset,
            "Creature palette did not bind to the creature Others tileset");
    require(creaturePalette->getTilesetAt(0)->size() < 1000,
            "Creature palette tileset unexpectedly contains raw-scale entries");

    size_t inspectedTilesetBrushes = 0;
    for (const auto *tilesetPtr : tilesetService.getTilesetRegistry().getAllTilesets()) {
      require(tilesetPtr != nullptr, "tileset registry contained a null tileset");
      for (const auto &entry : tilesetPtr->getEntries()) {
        if (!MapEditor::Domain::Tileset::isBrush(entry)) {
          continue;
        }

        const auto brushId = MapEditor::Domain::Tileset::getBrushId(entry);
        const auto *brush = registry.getBrushById(brushId);
        require(brush != nullptr, "tileset brush entry was null after load");
        [[maybe_unused]] const auto brushType = brush->getType();
        [[maybe_unused]] const auto &brushName = brush->getName();
        [[maybe_unused]] const auto preview = brush->getPreviewDescriptor();
        ++inspectedTilesetBrushes;
      }
    }
    require(inspectedTilesetBrushes > 0,
            "tileset post-load inspection did not visit any brush entries");

    // Verify const registry/palette/builtin lookups preserve constness and
    // Tileset::replaceEntries respects markDirty.
    {
      const auto &constTilesets = tilesetService.getTilesetRegistry();
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constTilesets.getAllTilesets())::value_type>>);
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constTilesets.getTileset(
                            creatureOthersTileset->getName()))>>);
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constTilesets.getTilesetBySourceFile(
                            dataPath / "tilesets/creatures/Others.xml"))>>);
      require(!constTilesets.getAllTilesets().empty() &&
                  constTilesets.getTileset(creatureOthersTileset->getName()) !=
                      nullptr &&
                  constTilesets.getTilesetBySourceFile(
                      dataPath / "tilesets/creatures/Others.xml") ==
                      creatureOthersTileset,
              "const TilesetRegistry lookups mismatch");

      const auto &constPalettes = tilesetService.getPaletteRegistry();
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constPalettes.getAllPalettes())::value_type>>);
      const auto *constCreaturePalette = constPalettes.getPalette("Creature");
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constCreaturePalette)>>);
      require(constCreaturePalette != nullptr &&
                  constPalettes.getAllPalettes().size() ==
                      tilesetService.getPaletteRegistry().size(),
              "const PaletteRegistry lookups mismatch");

      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constCreaturePalette->getTilesets())::value_type>>);
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constCreaturePalette->getTilesetAt(0))>>);
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constCreaturePalette->getTileset(
                            creatureOthersTileset->getName()))>>);
      require(constCreaturePalette->getTilesets().size() == 1u &&
                  constCreaturePalette->getTilesetAt(0) ==
                      creatureOthersTileset &&
                  constCreaturePalette->getTileset(
                      creatureOthersTileset->getName()) ==
                      creatureOthersTileset,
              "const Palette lookups mismatch");

      const auto &constRegistry = registry;
      const auto constAllBrushes = constRegistry.getAllBrushes();
      const auto constNamedBrushes = constRegistry.getNamedBrushes();
      require(!constAllBrushes.empty() && !constNamedBrushes.empty(),
              "const BrushRegistry enumeration must be non-empty");
      const auto *sampleBrush = constNamedBrushes.front();
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constRegistry.getBrush(sampleBrush->getName()))>>);
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constRegistry.getBrushForCreature("", false))>>);
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constRegistry.getBrushForCreatureAny(""))>>);
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constRegistry.getBrushForItem(0))>>);
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constRegistry.getBrushesForItem(0))::value_type>>);
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constRegistry.getRegisteredBrushesForItem(0))::value_type>>);
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constRegistry.getBrushById(
                            constRegistry.getBrushId(sampleBrush)))>>);
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constRegistry.getBorderBrush(0))>>);
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constRegistry.getGroundBrushesUsingBorder(0))::value_type>>);
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constAllBrushes)::value_type>>);
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constNamedBrushes)::value_type>>);
      require(constRegistry.getBrush(sampleBrush->getName()) == sampleBrush &&
                  constRegistry.getBrushById(
                      constRegistry.getBrushId(sampleBrush)) == sampleBrush &&
                  constRegistry.getBrushForCreature("__missing__", false) ==
                      nullptr &&
                  constRegistry.getBrushForCreatureAny("__missing__") ==
                      nullptr &&
                  constRegistry.getBrushForItem(0) == nullptr &&
                  constRegistry.getBrushesForItem(0).empty() &&
                  constRegistry.getRegisteredBrushesForItem(0).empty() &&
                  constRegistry.getBorderBrush(0) == nullptr &&
                  constRegistry.getGroundBrushesUsingBorder(0).empty(),
              "const BrushRegistry lookups mismatch");

      const MapEditor::Brushes::BuiltinBrushSet constBuiltins;
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constBuiltins.getDoorBrushForType(
                            DoorType::Normal))>>);
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constBuiltins.normalDoor())>>);
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constBuiltins.normalAltDoor())>>);
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constBuiltins.lockedDoor())>>);
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constBuiltins.questDoor())>>);
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constBuiltins.magicDoor())>>);
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constBuiltins.archway())>>);
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constBuiltins.window())>>);
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constBuiltins.hatchWindow())>>);
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constBuiltins.getFlagBrush(
                            MapEditor::Domain::TileFlag::ProtectionZone))>>);
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constBuiltins.pz())>>);
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constBuiltins.noPvp())>>);
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constBuiltins.noLogout())>>);
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constBuiltins.pvpZone())>>);
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constBuiltins.eraser())>>);
      static_assert(std::is_const_v<std::remove_pointer_t<
                        decltype(constBuiltins.optionalBorder())>>);
      require(constBuiltins.getDoorBrushForType(DoorType::Normal) ==
                      constBuiltins.normalDoor() &&
                  constBuiltins.getFlagBrush(
                      MapEditor::Domain::TileFlag::ProtectionZone) ==
                      constBuiltins.pz() &&
                  constBuiltins.pz() != nullptr &&
                  constBuiltins.noPvp() != nullptr &&
                  constBuiltins.noLogout() != nullptr &&
                  constBuiltins.pvpZone() != nullptr &&
                  constBuiltins.eraser() != nullptr &&
                  constBuiltins.optionalBorder() != nullptr,
              "const BuiltinBrushSet lookups mismatch");

      MapEditor::Domain::Tileset::Tileset customTileset("ReplaceEntriesTest");
      require(!customTileset.isDirty(), "new tileset should start clean");
      customTileset.replaceEntries(
          {MapEditor::Domain::Tileset::TilesetSeparator("A")}, false);
      require(!customTileset.isDirty() && customTileset.size() == 1u,
              "Tileset::replaceEntries(..., false) must not mark dirty");
      customTileset.replaceEntries(
          {MapEditor::Domain::Tileset::TilesetSeparator("B")});
      require(customTileset.isDirty() && customTileset.size() == 1u,
              "Tileset::replaceEntries(...) default must mark dirty");
    }

    MapEditor::Services::Brushes::BorderLookupService borderLookup;
    MapEditor::Services::Brushes::WallLookupService wallLookup;
    MapEditor::Services::Brushes::TableLookupService tableLookup;
    MapEditor::Services::Brushes::CarpetLookupService carpetLookup;

    const auto northOnly = MapEditor::Services::Brushes::BorderLookupService::unpack(
        borderLookup.getBorderTypes(TileNeighbor::North));
    require(northOnly.size() == 1 && northOnly.front() == EdgeType::N,
            "border lookup north edge contract mismatch");
    const auto eastOnly = MapEditor::Services::Brushes::BorderLookupService::unpack(
        borderLookup.getBorderTypes(TileNeighbor::East));
    require(eastOnly.size() == 1 && eastOnly.front() == EdgeType::E,
            "border lookup east edge contract mismatch");
    const auto northEast = MapEditor::Services::Brushes::BorderLookupService::unpack(
        borderLookup.getBorderTypes(TileNeighbor::North | TileNeighbor::East));
    require(northEast.size() == 1 && northEast.front() == EdgeType::DNE,
            "border lookup north-east diagonal contract mismatch");
    const auto southWest = MapEditor::Services::Brushes::BorderLookupService::unpack(
        borderLookup.getBorderTypes(TileNeighbor::South | TileNeighbor::West));
    require(southWest.size() == 1 && southWest.front() == EdgeType::DSW,
            "border lookup south-west diagonal contract mismatch");
    require(wallLookup.getFullType(WallNeighbor::North) == WallAlign::SouthEnd,
            "wall lookup north contract mismatch");
    require(wallLookup.getFullType(WallNeighbor::West) == WallAlign::EastEnd,
            "wall lookup west contract mismatch");
    require(wallLookup.getFullType(WallNeighbor::North | WallNeighbor::East) ==
                WallAlign::NortheastDiagonal,
            "wall lookup north-east contract mismatch");
    require(tableLookup.getTableType(TileNeighbor::North | TileNeighbor::South) ==
                TableAlign::Vertical,
            "table lookup vertical contract mismatch");
    require(tableLookup.getTableType(TileNeighbor::East | TileNeighbor::West) ==
                TableAlign::Horizontal,
            "table lookup horizontal contract mismatch");
    const auto carpetSouth = MapEditor::Services::Brushes::CarpetLookupService::unpack(
        carpetLookup.getCarpetTypes(TileNeighbor::South));
    require(carpetSouth.size() == 1 && carpetSouth.front() == EdgeType::Center,
            "carpet lookup south-only contract mismatch (D4 symmetric)");
    const auto carpetSouthWest = MapEditor::Services::Brushes::CarpetLookupService::unpack(
        carpetLookup.getCarpetTypes(TileNeighbor::South | TileNeighbor::Southwest));
    require(carpetSouthWest.size() == 1 && carpetSouthWest.front() == EdgeType::CSW,
            "carpet lookup S|SW contract mismatch (D4 symmetric)");
    const auto carpetSouthEast = MapEditor::Services::Brushes::CarpetLookupService::unpack(
        carpetLookup.getCarpetTypes(TileNeighbor::South | TileNeighbor::Southeast));
    require(carpetSouthEast.size() == 1 && carpetSouthEast.front() == EdgeType::CSE,
            "carpet lookup S|SE contract mismatch (D4 symmetric)");

    MapEditor::Brushes::BorderBlock groupedBorder;
    groupedBorder.setGroup(77);
    groupedBorder.addItem(EdgeType::N, 60000, 1);
    registry.registerBorderTemplate(9000, std::move(groupedBorder));
    const auto *borderMetadata = registry.getBorderItemMetadata(60000);
    require(borderMetadata != nullptr && borderMetadata->group == 77 &&
                borderMetadata->alignment == EdgeType::N,
            "border item metadata contract mismatch");

    {
      MapEditor::Brushes::BrushRegistry placeholderRegistry;
      MapEditor::Domain::Tileset::TilesetRegistry placeholderTilesets;
      MapEditor::Brushes::Xml::TilesetXmlReader placeholderReader(placeholderRegistry,
                                                        placeholderTilesets);
      const fs::path placeholderTilesetPath = tempDir / "placeholder_tileset.xml";
      const fs::path resolveTriggerPath = tempDir / "resolve_trigger.xml";

      writeTextFile(placeholderTilesetPath,
                    "<tileset name=\"Placeholder Test\"><brush name=\"deferred brush\"/></tileset>");
      require(placeholderReader.loadTilesetFile(placeholderTilesetPath),
              "placeholder tileset load failed");

      auto *placeholderTileset =
          placeholderTilesets.getTileset("Placeholder Test");
      require(placeholderTileset != nullptr && placeholderTileset->size() == 1,
              "placeholder tileset entry missing");
      require(MapEditor::Domain::Tileset::isBrush(
                  placeholderTileset->getEntries().front()),
              "placeholder tileset did not register a brush entry");
      const auto *placeholderEntryBrush = placeholderRegistry.getBrushById(
          MapEditor::Domain::Tileset::getBrushId(
              placeholderTileset->getEntries().front()));
      require(placeholderEntryBrush != nullptr &&
                  placeholderEntryBrush->getType() ==
                      MapEditor::Brushes::BrushType::Placeholder,
              "placeholder tileset entry was not a placeholder brush");

      auto deferredBrush = std::make_unique<MapEditor::Brushes::GroundBrush>(
          "deferred brush", 0, placeholderRegistry);
      deferredBrush->addGroundItem(101, 1);
      placeholderRegistry.addBrush(std::move(deferredBrush));

      writeTextFile(resolveTriggerPath,
                    "<tileset name=\"Resolve Trigger\"><separator name=\"x\"/></tileset>");
      require(placeholderReader.loadTilesetFile(resolveTriggerPath),
              "placeholder resolve trigger load failed");

      const auto *resolvedBrush = placeholderRegistry.getBrushById(
          MapEditor::Domain::Tileset::getBrushId(
              placeholderTileset->getEntries().front()));
      require(resolvedBrush != nullptr &&
                  resolvedBrush->getType() !=
                      MapEditor::Brushes::BrushType::Placeholder &&
                  resolvedBrush ==
                      placeholderRegistry.getBrush("deferred brush"),
              "tileset placeholder was not rebound to the real brush");
    }

    auto *groundBrush = findBrush(registry, "cave", MapBrushType::Ground);
    auto *seaBrush = findBrush(registry, "sea", MapBrushType::Ground);
    auto *sandBrush = findBrush(registry, "sand", MapBrushType::Ground);
    auto *doodadBrush = findBrush(registry, "waterfall", MapBrushType::Doodad);
    auto *wallBrush = findBrush(registry, "grass wall", MapBrushType::Wall);
    auto *doorWallBrush = findBrush(registry, "stone wall", MapBrushType::Wall);
    auto *mossyWallBrush = findBrush(registry, "mossy wall", MapBrushType::Wall);
    auto *carpetBrush = findBrush(registry, "red carpet", MapBrushType::Carpet);
    auto *tableBrush = findBrush(registry, "damaged mast2", MapBrushType::Table);
    auto *earthSoftBrush = registry.getBrush("earth");
    auto *earthHardBrush = registry.getBrush("earth (stone border)");

    require(groundBrush != nullptr, "ground brush lookup failed");
    require(seaBrush != nullptr, "sea ground brush lookup failed");
    require(sandBrush != nullptr, "sand ground brush lookup failed");
    require(doodadBrush != nullptr, "doodad brush lookup failed");
    require(wallBrush != nullptr, "wall brush lookup failed");
    require(doorWallBrush != nullptr, "door wall brush lookup failed");
    require(mossyWallBrush != nullptr, "mossy wall brush lookup failed");
    auto *doorWallTyped =
        dynamic_cast<MapEditor::Brushes::WallBrush *>(doorWallBrush);
    require(doorWallTyped != nullptr, "door wall brush cast failed");
    require(carpetBrush != nullptr, "carpet brush lookup failed");
    require(tableBrush != nullptr, "table brush lookup failed");
    require(earthSoftBrush != nullptr, "earth (soft) brush lookup failed");
    require(earthHardBrush != nullptr, "earth (hard) brush lookup failed");

    const auto cavePreview = groundBrush->getPreviewDescriptor();
    require(cavePreview.kind == MapEditor::Brushes::BrushPreviewKind::ClientItem &&
                cavePreview.numericId == 351,
            "cave preview descriptor should use client item lookid");
    const auto mossyWallPreview = mossyWallBrush->getPreviewDescriptor();
    require(mossyWallPreview.kind ==
                    MapEditor::Brushes::BrushPreviewKind::ServerItem &&
                mossyWallPreview.numericId == 1933,
            "mossy wall preview descriptor should use server item lookid");

    MapEditor::Domain::ChunkedMap map;
    map.createNew(128, 128, 1098);
    map.setHouseFile("brush-smoke-houses.xml");
    map.setSpawnFile("brush-smoke-spawns.xml");

    if (const auto variantPair = findWallVariantPair(*doorWallTyped)) {
      const MapEditor::Domain::Position variantPos{28, 20, 7};
      auto *variantTile = map.getOrCreateTile(variantPos);
      require(variantTile != nullptr, "wall variant test tile missing");
      auto variantItem =
          std::make_unique<MapEditor::Domain::Item>(variantPair->first);
      variantItem->setOwnerBrushId(registry.getBrushId(doorWallBrush));
      variantTile->addItemDirect(std::move(variantItem));

      MapEditor::Brushes::DrawContext variantContext;
      variantContext.specialAction = true;
      variantContext.ownerBrushId = registry.getBrushId(doorWallBrush);
      const auto placement =
          doorWallTyped->placeWallTile(*variantTile, variantContext);
      require(placement.changed, "wall variant special action did not apply");
      require(variantTile->getItemCount() > 0 &&
                  variantTile->getItem(variantTile->getItemCount() - 1)
                          ->getServerId() == variantPair->second,
              "wall variant special action selected the wrong item");
    }

    MapEditor::Domain::History::HistoryManager history;
    MapEditor::Services::BrushSettingsService settings;
    settings.setCarpetStackMode(false);
    MapEditor::Services::Preview::PreviewService previewService;
    MapEditor::Services::Preview::BrushPreviewFactory previewFactory;
    MapEditor::Brushes::BrushController controller;
    controller.initialize(&map, &history, nullptr);
    controller.setBrushRegistry(&registry);
    controller.setBrushSettingsService(&settings);
    controller.setPreviewFactory(&previewFactory);
    controller.setPreviewService(&previewService);

    requireUndoNeighborRebuildRestoration(dataPath);
    requireDoorPlacementWithoutScramblingAndArchCornerMatching(dataPath);
    requireDoorBrushPreviewProviderIsPureAndFlagsValidity(dataPath);

#include "BrushSmokeMainPart2.h"
#include "BrushSmokeMainPart3.h"
    fs::remove_all(tempDir, cleanupError);
    std::cout << "Brush smoke OK" << std::endl;
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "Brush smoke failed: " << ex.what() << std::endl;
    return 1;
  }
}
