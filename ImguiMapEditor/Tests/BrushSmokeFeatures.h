#pragma once

#include "Rendering/Tile/TileHookUtils.h"

namespace {
void requireRawBrushPlacementAndParity(MapEditor::Brushes::BrushRegistry &registry) {
  MapEditor::Services::BrushSettingsService brushSettings;
  MapEditor::Brushes::BrushController controller;
  MapEditor::Domain::History::HistoryManager history;

  MapEditor::Domain::ChunkedMap map;
  map.createNew(16, 16, 1098);
  controller.initialize(&map, &history, nullptr);
  controller.setBrushRegistry(&registry);
  controller.setBrushSettingsService(&brushSettings);

  const MapEditor::Domain::Position pos{8, 8, 7};
  auto *tile = map.getOrCreateTile(pos);

  auto makeType = [](uint16_t id, MapEditor::Domain::ItemGroup group,
                     MapEditor::Domain::ItemFlag flags = MapEditor::Domain::ItemFlag::None,
                     int8_t order = 0) {
    MapEditor::Domain::ItemType t;
    t.server_id = id;
    t.client_id = id;
    t.group = group;
    t.flags = flags;
    t.always_on_top_order = order;
    return t;
  };
  MapEditor::Domain::ItemType groundType = makeType(9001, MapEditor::Domain::ItemGroup::Ground);
  MapEditor::Domain::ItemType normalType = makeType(9002, MapEditor::Domain::ItemGroup::None);
  MapEditor::Domain::ItemType bottom1Type = makeType(9003, MapEditor::Domain::ItemGroup::None,
                                                     MapEditor::Domain::ItemFlag::AlwaysOnBottom, 1);
  MapEditor::Domain::ItemType bottom3Type = makeType(9004, MapEditor::Domain::ItemGroup::None,
                                                     MapEditor::Domain::ItemFlag::AlwaysOnBottom, 3);
  MapEditor::Domain::ItemType bottom2Type = makeType(9005, MapEditor::Domain::ItemGroup::None,
                                                     MapEditor::Domain::ItemFlag::AlwaysOnBottom, 2);
  MapEditor::Domain::ItemType hookType = makeType(
      9006, MapEditor::Domain::ItemGroup::None,
      MapEditor::Domain::ItemFlag::HookSouth | MapEditor::Domain::ItemFlag::HookEast);
  MapEditor::Domain::ItemType bottom2AltType = makeType(
      9007, MapEditor::Domain::ItemGroup::None, MapEditor::Domain::ItemFlag::AlwaysOnBottom, 2);

  auto makeRaw = [&](uint16_t id, const MapEditor::Domain::ItemType *type) {
    auto *raw = dynamic_cast<MapEditor::Brushes::RawBrush *>(registry.getOrCreateRAWBrush(id));
    require(raw != nullptr, "failed to create RAW brush for testing");
    raw->setCachedType(type);
    return raw;
  };
  auto *groundRaw = makeRaw(9001, &groundType);
  auto *normalRaw = makeRaw(9002, &normalType);
  auto *bottom1Raw = makeRaw(9003, &bottom1Type);
  auto *bottom3Raw = makeRaw(9004, &bottom3Type);
  auto *bottom2Raw = makeRaw(9005, &bottom2Type);
  auto *hookRaw = makeRaw(9006, &hookType);
  auto *bottom2AltRaw = makeRaw(9007, &bottom2AltType);

  // Test 1-2: Ground overwrites ground slot; normal item appends to tile items
  ::TestHarness::setTestBrush(controller, groundRaw);
  require(controller.applyBrush(pos) && tile->getGround() &&
              tile->getGround()->getServerId() == 9001,
          "ground raw apply failed");
  ::TestHarness::setTestBrush(controller, normalRaw);
  require(controller.applyBrush(pos) && tile->getItemCount() == 1 &&
              tile->getItem(0)->getServerId() == 9002,
          "normal raw apply failed");

  // Test 3: Always-on-bottom items sorted by top_order (3, 1, 2 -> [1, 2, 3, normal])
  for (auto *b : {bottom3Raw, bottom1Raw, bottom2Raw}) {
    ::TestHarness::setTestBrush(controller, b);
    require(controller.applyBrush(pos), "bottom raw apply failed");
  }
  require(tile->getItemCount() == 4 &&
              tile->getItem(0)->getServerId() == 9003 &&
              tile->getItem(1)->getServerId() == 9005 &&
              tile->getItem(2)->getServerId() == 9004 &&
              tile->getItem(3)->getServerId() == 9002,
          "stack order mismatch after always-on-bottom raw draws");

  // Test 4: Hook South/East item placement registers hooks on tile
  ::TestHarness::setTestBrush(controller, hookRaw);
  require(controller.applyBrush(pos), "hook raw apply failed");
  MapEditor::Rendering::ResolvedTileHooks tileHooks;
  for (const auto &it : tile->getItems()) {
    tileHooks.accumulate(it->getType());
  }
  require(tileHooks.hook_south && tileHooks.hook_east,
          "hook raw apply failed");

  // Test 5: SimOne Replace vs Alt Stacking (top_order == 2)
  brushSettings.setRawLikeSimone(true);
  ::TestHarness::setTestBrush(controller, bottom2AltRaw);
  require(controller.applyBrush(pos), "bottom2alt raw apply failed");
  require(!tileContainsItemId(*tile, 9005) && tileContainsItemId(*tile, 9007) &&
              tileContainsItemId(*tile, 9003) && tileContainsItemId(*tile, 9004),
          "rawLikeSimone must replace order 2 item 9005 with 9007 while keeping orders 1 & 3");
  {
    MapEditor::Brushes::DrawContext altCtx;
    altCtx.brushRegistry = &registry;
    altCtx.brushSettings = &brushSettings;
    altCtx.modifiers = MapEditor::Brushes::Modifiers::Alt;
    altCtx.ownerBrushId = registry.getBrushId(bottom2Raw);
    bottom2Raw->draw(map, tile, altCtx);
  }
  require(tileContainsItemId(*tile, 9007) && tileContainsItemId(*tile, 9005),
          "Alt modifier must stack order 2 items");

  // Test 6-7: RAW Erasing & Smart Pick Fallback
  groundRaw->undraw(map, tile);
  normalRaw->undraw(map, tile);
  require(tile->getGround() == nullptr && !tileContainsItemId(*tile, 9002),
          "RAW undraw failed");

  tile->removeItemsIf([](const MapEditor::Domain::Item *) { return true; });
  ::TestHarness::setTestBrush(controller, groundRaw);
  controller.applyBrush(pos);
  ::TestHarness::setTestBrush(controller, normalRaw);
  controller.applyBrush(pos);
  auto selection = controller.resolveBrushFromTile(*tile, PickMode::Smart);
  require(selection.has_value() && selection->mode == MapEditor::Brushes::BrushPickMode::Raw &&
              selection->rawItemId == 9002,
          "smart pick must resolve top RAW item (9002)");

  normalRaw->undraw(map, tile);
  selection = controller.resolveBrushFromTile(*tile, PickMode::Smart);
  require(selection.has_value() && selection->mode == MapEditor::Brushes::BrushPickMode::Raw &&
              selection->rawItemId == 9001,
          "smart pick must fall back to ground RAW item (9001)");

  // Test 8: RAW brush painting with expanded brush size
  const MapEditor::Domain::Position areaCenter{5, 5, 7};
  brushSettings.setBrushSizeX(3);
  brushSettings.setBrushSizeY(3);
  ::TestHarness::setTestBrush(controller, normalRaw);
  require(controller.applyBrush(areaCenter), "normalRaw applyBrush with size 3x3 failed");
  const auto positions = brushSettings.getBrushPositions(areaCenter);
  require(positions.size() > 1, "brush positions should expand for size 3x3");
  for (const auto &p : positions) {
    const auto *t = map.getTile(p);
    require(t != nullptr && tileContainsItemId(*t, 9002), "RAW item 9002 missing on expanded brush tile");
  }
}

void requireRawBrushAltGroundReplaceParity() {
  // Test 9: Ground-type RawBrush + Alt replaces only matching ground brush / raw id / empty
  MapEditor::Brushes::BrushRegistry altReg;
  MapEditor::Services::ClientDataService clientData;
  MapEditor::Domain::ItemType rawA; rawA.server_id = 9001; rawA.client_id = 9001; rawA.group = MapEditor::Domain::ItemGroup::Ground;
  MapEditor::Domain::ItemType rawB; rawB.server_id = 9008; rawB.client_id = 9008; rawB.group = MapEditor::Domain::ItemGroup::Ground;
  MapEditor::Domain::ItemType brushedType; brushedType.server_id = 9010; brushedType.client_id = 9010; brushedType.group = MapEditor::Domain::ItemGroup::Ground;
  clientData.getMutableItemDefinitionStore().setItems({rawA, rawB, brushedType});
  altReg.setClientDataService(&clientData);

  auto gbPtr = std::make_unique<MapEditor::Brushes::GroundBrush>("alt_cave", 9010, altReg);
  gbPtr->addGroundItem(9010, 10);
  auto *gb = gbPtr.get();
  altReg.addBrush(std::move(gbPtr));

  auto *rawBRush = dynamic_cast<MapEditor::Brushes::RawBrush *>(altReg.getOrCreateRAWBrush(9008));
  rawBRush->setCachedType(clientData.getItemTypeByServerId(9008));

  MapEditor::Domain::ChunkedMap altMap;
  altMap.createNew(16, 16, 1098);
  MapEditor::Domain::History::HistoryManager altHist;
  MapEditor::Services::BrushSettingsService altSettings;
  altSettings.setStandardSize(0);
  MapEditor::Brushes::BrushController altCtrl;
  altCtrl.initialize(&altMap, &altHist, &clientData);
  altCtrl.setBrushRegistry(&altReg);
  altCtrl.setBrushSettingsService(&altSettings);
  ::TestHarness::setTestBrush(altCtrl, rawBRush);

  auto resetAltTiles = [&]() {
    altMap.getOrCreateTile({1, 1, 7})->setGround(std::make_unique<MapEditor::Domain::Item>(9010));
    altMap.getTile({1, 1, 7})->setGroundBrushId(altReg.getBrushId(gb));
    altMap.getOrCreateTile({2, 1, 7})->setGround(std::make_unique<MapEditor::Domain::Item>(9001));
    altMap.getTile({2, 1, 7})->setGroundBrushId(MapEditor::Brushes::InvalidBrushId);
    altMap.getOrCreateTile({3, 1, 7})->removeGround();
  };

  resetAltTiles();
  altCtrl.beginStroke(MapEditor::Brushes::Modifiers::Alt, false);
  altCtrl.continueStroke({1, 1, 7});
  altCtrl.continueStroke({2, 1, 7});
  altCtrl.continueStroke({3, 1, 7});
  altCtrl.endStroke();
  require(altMap.getTile({1, 1, 7})->getGround()->getServerId() == 9008 &&
              altMap.getTile({2, 1, 7})->getGround()->getServerId() == 9001 &&
              !altMap.getTile({3, 1, 7})->hasGround(),
          "ground RawBrush+Alt starting on brushed ground must replace only that brush");

  resetAltTiles();
  altCtrl.beginStroke(MapEditor::Brushes::Modifiers::Alt, false);
  altCtrl.continueStroke({2, 1, 7});
  altCtrl.continueStroke({1, 1, 7});
  altCtrl.continueStroke({3, 1, 7});
  altCtrl.endStroke();
  require(altMap.getTile({2, 1, 7})->getGround()->getServerId() == 9008 &&
              altMap.getTile({1, 1, 7})->getGround()->getServerId() == 9010 &&
              !altMap.getTile({3, 1, 7})->hasGround(),
          "ground RawBrush+Alt starting on raw ground must replace only matching raw ground");

  resetAltTiles();
  altCtrl.beginStroke(MapEditor::Brushes::Modifiers::Alt, false);
  altCtrl.continueStroke({3, 1, 7});
  altCtrl.continueStroke({1, 1, 7});
  altCtrl.continueStroke({2, 1, 7});
  altCtrl.endStroke();
  require(altMap.getTile({3, 1, 7})->getGround()->getServerId() == 9008 &&
              altMap.getTile({1, 1, 7})->getGround()->getServerId() == 9010 &&
              altMap.getTile({2, 1, 7})->getGround()->getServerId() == 9001,
          "ground RawBrush+Alt starting on empty must replace only empty tiles");

  resetAltTiles();
  altSettings.setBrushSizeAxes(3, 1);
  MapEditor::Services::Preview::RawBrushPreviewProvider rawPreview(
      9008, 1, &altSettings, &altMap, &altReg, &clientData);
  rawPreview.updateCursorPosition({2, 1, 7});
  rawPreview.updateModifiers(MapEditor::Brushes::Modifiers::Alt);
  rawPreview.prepare();
  const auto &filtered = rawPreview.getTiles();
  require(filtered.size() == 1 && filtered.front().relativePosition == MapEditor::Domain::Position{0, 0, 0},
          "RawBrushPreviewProvider with Alt must filter preview tiles to matching raw ground");
}

void requireRawBrushSimulatedPreviewParity() {
  // Test 10: RawBrushPreviewProvider simulated placement (4793 under 4464, rawLikeSimone,
  // Ctrl-erase, revisions, and elevated-tile full-stack parity)
  MapEditor::Services::ClientDataService simCd;
  auto makeSim = [](uint16_t id, MapEditor::Domain::ItemGroup group,
                    MapEditor::Domain::ItemFlag flags = MapEditor::Domain::ItemFlag::None,
                    int8_t order = 0, uint16_t elev = 0) {
    MapEditor::Domain::ItemType t;
    t.server_id = id; t.client_id = id; t.group = group;
    t.flags = flags; t.always_on_top_order = order; t.elevation = elev;
    return t;
  };
  const auto kMtnFlags = MapEditor::Domain::ItemFlag::AlwaysOnBottom |
                         MapEditor::Domain::ItemFlag::Unpassable;
  simCd.getMutableItemDefinitionStore().setItems({
      makeSim(100, MapEditor::Domain::ItemGroup::Ground),
      makeSim(4793, MapEditor::Domain::ItemGroup::None, MapEditor::Domain::ItemFlag::AlwaysOnBottom, 1),
      makeSim(4464, MapEditor::Domain::ItemGroup::None, kMtnFlags, 2),
      makeSim(4465, MapEditor::Domain::ItemGroup::None, kMtnFlags, 2),
      makeSim(2006, MapEditor::Domain::ItemGroup::Fluid),
      makeSim(2595, MapEditor::Domain::ItemGroup::None, MapEditor::Domain::ItemFlag::HasElevation, 0, 8),
      makeSim(2013, MapEditor::Domain::ItemGroup::None),
  });

  MapEditor::Brushes::BrushRegistry simReg;
  simReg.setClientDataService(&simCd);
  MapEditor::Services::BrushSettingsService simSettings;
  simSettings.setStandardSize(0);
  simSettings.setRawLikeSimone(true);

  MapEditor::Domain::ChunkedMap simMap;
  simMap.createNew(16, 16, 1525);
  auto makeTyped = [&](uint16_t id, uint16_t sub = 0) {
    auto item = std::make_unique<MapEditor::Domain::Item>(id, sub);
    if (const auto *t = simCd.getItemTypeByServerId(id)) {
      item->setType(t);
      item->setClientId(t->client_id);
    }
    return item;
  };

  simMap.getOrCreateTile({5, 5, 7})->addItem(makeTyped(4464));
  auto *t65 = simMap.getOrCreateTile({6, 5, 7});
  t65->setGround(makeTyped(100)); t65->addItem(makeTyped(4464)); t65->addItem(makeTyped(4793));
  auto *t85 = simMap.getOrCreateTile({8, 5, 7});
  t85->addItem(makeTyped(4464)); t85->addItem(makeTyped(2006, 7));
  auto *t95 = simMap.getOrCreateTile({9, 5, 7});
  t95->setGround(makeTyped(100)); t95->addItem(makeTyped(2595)); // elevated parcel
  auto *t105 = simMap.getOrCreateTile({10, 5, 7});
  t105->setGround(makeTyped(100)); t105->addItem(makeTyped(2013)); // flat normal item

  auto previewIds = [](const MapEditor::Services::Preview::PreviewTileData &pt) {
    std::vector<uint32_t> ids;
    ids.reserve(pt.items.size());
    for (const auto &it : pt.items) ids.push_back(it.itemId);
    return ids;
  };

  // 10a-c. RAW 4793 (order=1) over [4464], empty tile, and fluid container subtype preservation
  MapEditor::Services::Preview::RawBrushPreviewProvider borderPreview(
      4793, 1, &simSettings, &simMap, &simReg, &simCd);
  const uint64_t rev0 = borderPreview.getContentRevision();
  borderPreview.updateCursorPosition({5, 5, 7});
  borderPreview.prepare();
  const auto &tiles55 = borderPreview.getTiles();
  const uint64_t rev1 = borderPreview.getContentRevision();
  require(rev1 > rev0 && tiles55.size() == 1 && tiles55[0].replace_map_hooks &&
              previewIds(tiles55[0]) == std::vector<uint32_t>({4793u, 4464u}),
          "RAW 4793 over [4464] must bump revision and simulate [4793, 4464]");

  borderPreview.updateCursorPosition({7, 5, 7});
  borderPreview.prepare();
  const auto &tiles75 = borderPreview.getTiles();
  require(borderPreview.getContentRevision() > rev1 && tiles75.size() == 1 &&
              !tiles75[0].replace_map_hooks &&
              previewIds(tiles75[0]) == std::vector<uint32_t>({4793u}),
          "RAW 4793 over empty tile must use bare single-item preview");

  borderPreview.updateCursorPosition({8, 5, 7});
  borderPreview.prepare();
  const auto &tiles85 = borderPreview.getTiles();
  require(tiles85.size() == 1 && tiles85[0].replace_map_hooks &&
              previewIds(tiles85[0]) == std::vector<uint32_t>({4793u, 4464u, 2006u}) &&
              tiles85[0].items[2].explicit_subtype.has_value() &&
              *tiles85[0].items[2].explicit_subtype == 7u,
          "RAW simulated preview must preserve explicit_subtype on existing fluid items");

  // 10d. rawLikeSimone order==2 replacement, Alt bypass, and settings revision invalidation
  MapEditor::Services::Preview::RawBrushPreviewProvider mtnPreview(
      4465, 1, &simSettings, &simMap, &simReg, &simCd);
  mtnPreview.updateCursorPosition({6, 5, 7});
  mtnPreview.prepare();
  const auto &simoneTiles = mtnPreview.getTiles();
  require(simoneTiles.size() == 1 && simoneTiles[0].replace_map_hooks &&
              previewIds(simoneTiles[0]) == std::vector<uint32_t>({100u, 4793u, 4465u}),
          "RAW 4465 with rawLikeSimone must preview replacing order==2 4464 while keeping 4793");

  mtnPreview.updateModifiers(MapEditor::Brushes::Modifiers::Alt);
  mtnPreview.prepare();
  const auto &altBypassTiles = mtnPreview.getTiles();
  require(altBypassTiles.size() == 1 && !altBypassTiles[0].replace_map_hooks &&
              previewIds(altBypassTiles[0]) == std::vector<uint32_t>({4465u}),
          "RAW 4465 with Alt must bypass rawLikeSimone");

  mtnPreview.updateModifiers(0);
  mtnPreview.prepare();
  require(previewIds(mtnPreview.getTiles()[0]) == std::vector<uint32_t>({100u, 4793u, 4465u}),
          "Releasing Alt must re-enable rawLikeSimone preview");
  simSettings.setRawLikeSimone(false);
  mtnPreview.prepare();
  const auto &noSimoneTiles = mtnPreview.getTiles();
  require(noSimoneTiles.size() == 1 && !noSimoneTiles[0].replace_map_hooks &&
              previewIds(noSimoneTiles[0]) == std::vector<uint32_t>({4465u}),
          "Disabling rawLikeSimone must invalidate RawBrushPreviewProvider");

  // 10e. Ctrl erase preview on matching vs non-matching tile
  borderPreview.updateCursorPosition({6, 5, 7});
  borderPreview.updateModifiers(MapEditor::Brushes::Modifiers::Ctrl);
  borderPreview.prepare();
  const auto &eraseHit = borderPreview.getTiles();
  require(eraseHit.size() == 1 && eraseHit[0].is_erase_preview &&
              eraseHit[0].replace_map_hooks && eraseHit[0].zone_color == 0x55FF4444u &&
              previewIds(eraseHit[0]) == std::vector<uint32_t>({100u, 4464u}),
          "RAW Ctrl-erase preview on matching tile must strip 4793 and set erase flags");

  borderPreview.updateCursorPosition({5, 5, 7});
  borderPreview.prepare();
  const auto &eraseMiss = borderPreview.getTiles();
  require(eraseMiss.size() == 1 && !eraseMiss[0].is_erase_preview &&
              eraseMiss[0].items.empty() && eraseMiss[0].zone_color == 0x55FF4444u,
          "RAW Ctrl-erase preview on non-matching tile must show tint only");

  // 10f. Elevated-tile parity: hovering a normal RAW item over a tile with a hasElevation() item
  // must emit the full simulated stack (replace_map_hooks=true) so elevation does not collapse to 0px.
  MapEditor::Services::Preview::RawBrushPreviewProvider cupPreview(
      2013, 1, &simSettings, &simMap, &simReg, &simCd);
  cupPreview.updateCursorPosition({9, 5, 7});
  cupPreview.prepare();
  const auto &elevatedTiles = cupPreview.getTiles();
  require(elevatedTiles.size() == 1 && elevatedTiles[0].replace_map_hooks &&
              previewIds(elevatedTiles[0]) == std::vector<uint32_t>({100u, 2595u, 2013u}),
          "RAW normal item over elevated tile must emit full simulated stack with elevated item first");

  cupPreview.updateCursorPosition({10, 5, 7});
  cupPreview.prepare();
  const auto &flatTiles = cupPreview.getTiles();
  require(flatTiles.size() == 1 && !flatTiles[0].replace_map_hooks &&
              previewIds(flatTiles[0]) == std::vector<uint32_t>({2013u}),
          "RAW normal item over non-elevated normal tile must keep single-item fast path");
}

void requireRotateItemAtForwardBackwardAndTopDown() {
  MapEditor::Services::ClientDataService clientData;
  auto makeRot = [](uint16_t id, uint16_t next) {
    MapEditor::Domain::ItemType t;
    t.server_id = id;
    t.client_id = id + 1000;
    t.rotateTo = next;
    if (next != 0) t.flags = MapEditor::Domain::ItemFlag::Rotatable;
    return t;
  };
  clientData.getMutableItemDefinitionStore().setItems({
      makeRot(700, 701),
      makeRot(701, 702),
      makeRot(702, 703),
      makeRot(703, 700),
      makeRot(750, 0),
  });
  MapEditor::Domain::ChunkedMap map;
  map.createNew(16, 16, 1098);
  MapEditor::Domain::History::HistoryManager history;
  MapEditor::Brushes::BrushRegistry reg;
  MapEditor::Brushes::BrushController ctrl;
  ctrl.initialize(&map, &history, &clientData);
  ctrl.setBrushRegistry(&reg);

  const MapEditor::Domain::Position pos{4, 4, 7};
  auto *tile = map.getOrCreateTile(pos);
  auto rotItem = std::make_unique<MapEditor::Domain::Item>(700);
  rotItem->setType(clientData.getItemTypeByServerId(700));
  auto staticTop = std::make_unique<MapEditor::Domain::Item>(750);
  staticTop->setType(clientData.getItemTypeByServerId(750));
  tile->addItemDirect(std::move(rotItem));
  tile->addItemDirect(std::move(staticTop));

  require(ctrl.rotateItemAt(pos, nullptr, false) && tile->getItem(0)->getServerId() == 701,
          "rotateItemAt must skip non-rotatable top item and rotate forward (700->701)");
  require(ctrl.rotateItemAt(pos, nullptr, true) && tile->getItem(0)->getServerId() == 700,
          "rotateItemAt backwards must restore 701->700");
  require(ctrl.rotateItemAt(pos, nullptr, true) && tile->getItem(0)->getServerId() == 703,
          "rotateItemAt backwards must wrap 700->703");
}

void requireDoodadCtrlEraseOnlyRemovesSelectedDoodad() {
  MapEditor::Brushes::BrushRegistry registry;
  MapEditor::Services::BrushSettingsService brushSettings;
  require(brushSettings.getDoodadBrushEraseLike(),
          "doodadBrushEraseLike must default to true");
  brushSettings.setDoodadBrushEraseLike(true);

  auto grassPtr = std::make_unique<MapEditor::Brushes::DoodadBrush>(
      "grass turfs", 400, registry, false);
  MapEditor::Brushes::DoodadAlternative grassAlternative;
  grassAlternative.addSingleItem({.itemId = 400, .chance = 1});
  grassPtr->addAlternative(std::move(grassAlternative));
  auto *grassBrush = grassPtr.get();
  registry.addBrush(std::move(grassPtr));

  auto firePtr = std::make_unique<MapEditor::Brushes::DoodadBrush>(
      "fire", 500, registry, false);
  MapEditor::Brushes::DoodadAlternative fireAlternative;
  fireAlternative.addSingleItem({.itemId = 500, .chance = 1});
  firePtr->addAlternative(std::move(fireAlternative));
  auto *fireBrush = firePtr.get();
  registry.addBrush(std::move(firePtr));

  MapEditor::Domain::ChunkedMap map;
  map.createNew(16, 16, 1098);
  MapEditor::Domain::History::HistoryManager history;
  MapEditor::Brushes::BrushController controller;
  controller.initialize(&map, &history, nullptr);
  controller.setBrushRegistry(&registry);
  controller.setBrushSettingsService(&brushSettings);

  const MapEditor::Domain::Position pos{8, 8, 7};
  map.getOrCreateTile(pos)->setGround(std::make_unique<MapEditor::Domain::Item>(100));
  ::TestHarness::setTestBrush(controller, fireBrush);
  require(controller.applyBrush(pos), "fire doodad paint failed");
  ::TestHarness::setTestBrush(controller, grassBrush);
  require(controller.applyBrush(pos), "grass doodad paint failed");

  auto *tile = map.getTile(pos);
  require(tile != nullptr, "doodad erase fixture tile missing");
  require(tileContainsItemId(*tile, 400), "grass doodad was not placed");
  require(tileContainsItemId(*tile, 500), "fire doodad was not placed");

  require(controller.eraseBrush(pos, MapEditor::Brushes::Modifiers::Ctrl),
          "grass doodad ctrl erase did not mutate");
  require(!tileContainsItemId(*tile, 400),
          "ctrl erase left the selected grass doodad");
  require(tileContainsItemId(*tile, 500),
          "ctrl erase removed a different fire doodad");

  tile->removeItemsIf([](const MapEditor::Domain::Item *) { return true; });
  auto legacyGrassItem = std::make_unique<MapEditor::Domain::Item>(400);
  tile->addItemDirect(std::move(legacyGrassItem));

  auto fireOwnedSameId = std::make_unique<MapEditor::Domain::Item>(400);
  fireOwnedSameId->setOwnerBrushId(registry.getBrushId(fireBrush));
  tile->addItemDirect(std::move(fireOwnedSameId));

  require(countItemId(*tile, 400) == 2,
          "legacy doodad erase fixture did not stack two same-id items");
  ::TestHarness::setTestBrush(controller, grassBrush);
  require(controller.eraseBrush(pos, MapEditor::Brushes::Modifiers::Ctrl),
          "legacy grass doodad ctrl erase did not mutate");
  require(countItemId(*tile, 400) == 1,
          "ctrl erase did not remove exactly one legacy matching item");
  require(tile->getItemCount() == 1 &&
              tile->getItem(0)->getOwnerBrushId() == registry.getBrushId(fireBrush),
          "ctrl erase removed a same-id item owned by a different doodad");
}

void requireSandDuneGroundEquivalentDoesNotOuterBorder(const fs::path &tempDir) {
  const fs::path brushPath = tempDir / "sand_dune_ground_equivalent.xml";
  writeTextFile(
      brushPath,
      R"xml(<brushes>
  <brush name="test-grass" type="ground" lookid="100" z-order="10">
    <item id="100" />
    <border align="inner" to="none">
      <borderitem edge="n" id="895" />
      <borderitem edge="e" id="895" />
      <borderitem edge="s" id="895" />
      <borderitem edge="w" id="895" />
    </border>
  </brush>
  <brush name="test-sand" type="ground" lookid="231" z-order="20">
    <item id="231" />
    <item id="8317" chance="0" />
    <border align="outer" to="none">
      <borderitem edge="n" id="894" />
      <borderitem edge="e" id="894" />
      <borderitem edge="s" id="894" />
      <borderitem edge="w" id="894" />
      <specific>
        <conditions>
          <match_item id="894" />
        </conditions>
        <actions>
          <replace_item id="894" with="8317" />
        </actions>
      </specific>
    </border>
  </brush>
</brushes>)xml");

  MapEditor::Brushes::BrushRegistry localRegistry;
  MapEditor::Brushes::Xml::BrushXmlReader reader({&localRegistry});
  require(reader.loadFile(brushPath), "sand dune fixture brush XML failed");

  auto *sandBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
      localRegistry.getBrush("test-sand"));
  auto *grassBrush = dynamic_cast<MapEditor::Brushes::GroundBrush *>(
      localRegistry.getBrush("test-grass"));
  require(sandBrush != nullptr && grassBrush != nullptr,
          "sand dune fixture brushes did not load");

  MapEditor::Domain::ChunkedMap map;
  map.createNew(16, 16, 1098);
  const MapEditor::Domain::Position center{8, 8, 7};
  for (int dy = -2; dy <= 2; ++dy) {
    for (int dx = -2; dx <= 2; ++dx) {
      if (dx == 0 && dy == 0) {
        continue;
      }
      paintGround(map, localRegistry, *grassBrush,
                  {center.x + dx, center.y + dy, center.z});
    }
  }

  auto *duneTile = map.getOrCreateTile(center);
  duneTile->setGround(std::make_unique<MapEditor::Domain::Item>(8317));
  duneTile->setGroundBrushId(MapEditor::Brushes::InvalidBrushId);

  require(MapEditor::Brushes::GroundBrush::resolveGroundBrush(localRegistry,
                                                              *duneTile) ==
              nullptr,
          "sand dune ground-equivalent id resolved as a real sand ground brush");

  sandBrush->rebuildAround(map, center);
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      const MapEditor::Domain::Position pos{center.x + dx, center.y + dy,
                                            center.z};
      const auto *tile = map.getTile(pos);
      require(!tile || !tileContainsItemId(*tile, 894),
              "sand dune ground-equivalent id created outer border rock 894");
      require(!tile || !tileContainsItemId(*tile, 895),
              "sand dune ground-equivalent id created inner grass border");
    }
  }
}

} // namespace
