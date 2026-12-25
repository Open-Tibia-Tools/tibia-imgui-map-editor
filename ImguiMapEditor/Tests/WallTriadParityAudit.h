#pragma once

#include <algorithm>
#include <vector>

namespace WallTriadParity {

inline void testAuditGapRegressions() {
  using Services::Preview::AutoborderBrushPreviewProvider;
  using Services::Preview::PreviewTileData;

  // Gap #1 & #2: AutoborderBrushPreviewProvider single-tile Alt preview
  // and explicit PreviewTileData::replace_map_hooks semantics.
  {
    BrushRegistry reg;
    auto wbPtr = makeFullWall("audit_wall", 8000, reg);
    wbPtr->addWallItem(WallAlign::Horizontal, 8099, 0); // chance=0 ALT variant
    wbPtr->addDoorItem(
        WallAlign::Horizontal,
        makeDoor(WallAlign::Horizontal, DoorType::Normal, 8100, false));
    wbPtr->addDoorItem(
        WallAlign::Horizontal,
        makeDoor(WallAlign::Horizontal, DoorType::Normal, 8101, true));
    auto *wb = wbPtr.get();
    reg.addBrush(std::move(wbPtr));

    ChunkedMap map;
    map.createNew(32, 32, 1098);
    const Position pDoor{10, 10, 7};
    const Position pWall{14, 10, 7};
    map.getOrCreateTile(pDoor)->addItemDirect(makeOwned(reg, *wb, 8100));
    map.getOrCreateTile(pWall)->addItemDirect(makeOwned(reg, *wb, 8006));

    Services::BrushSettingsService settings;
    settings.setBrushSizeAxes(1, 1);
    settings.setAutoBorder(true);
    settings.setPreviewBorder(true);

    PreviewTileData plain;
    plain.zone_color = 0xFF0000FFu;
    require(!plain.replace_map_hooks,
            "Gap #2: default PreviewTileData with zone_color must keep "
            "replace_map_hooks == false");

    AutoborderBrushPreviewProvider preview(wb, &settings, &map, &reg, nullptr);
    preview.updateModifiers(Modifiers::Alt);
    preview.updateCursorPosition(pDoor);
    const auto &doorTiles = preview.getTiles();
    auto findTile = [&](const std::vector<PreviewTileData> &tiles,
                        const Position &rel) -> const PreviewTileData * {
      for (const auto &t : tiles) {
        if (t.relativePosition == rel) {
          return &t;
        }
      }
      return nullptr;
    };
    const auto *doorPreview = findTile(doorTiles, Position{0, 0, 0});
    require(doorPreview != nullptr && !doorPreview->items.empty() &&
                doorPreview->items.front().itemId == 8101,
            "Gap #1: Alt single-tile preview on closed door must show open "
            "door 8101");
    require(doorPreview->replace_map_hooks,
            "Gap #2: AutoborderBrushPreviewProvider diff tile must set "
            "replace_map_hooks == true");

    preview.updateCursorPosition(pWall);
    const auto *wallPreview = findTile(preview.getTiles(), Position{0, 0, 0});
    require(wallPreview != nullptr && !wallPreview->items.empty() &&
                wallPreview->items.front().itemId == 8099,
            "Gap #1: Alt single-tile preview on wall must cycle to chance=0 "
            "variant 8099");

    // Verify auto-border OFF direct-draw preview also sets replace_map_hooks.
    settings.setAutoBorder(false);
    preview.invalidate();
    preview.updateModifiers(0);
    preview.updateCursorPosition(Position{20, 10, 7});
    const auto *directPreview = findTile(preview.getTiles(), Position{0, 0, 0});
    require(directPreview != nullptr && directPreview->replace_map_hooks,
            "Gap #2: direct-draw preview tile must set "
            "replace_map_hooks == true");
  }

  // Gap #3: WallHollowStroke with empty WallBrush (Size > 1) must be a no-op.
  {
    BrushRegistry reg;
    auto emptyPtr = std::make_unique<WallBrush>("empty_hollow", 0, reg);
    auto *emptyWall = emptyPtr.get();
    reg.addBrush(std::move(emptyPtr));

    ChunkedMap map;
    map.createNew(32, 32, 1098);
    map.clearChanges();
    const uint32_t revBefore = map.getRevision();
    HistoryManager hist;
    Services::BrushSettingsService settings;
    settings.setBrushSizeAxes(3, 3);
    settings.setAutoBorder(true);

    BrushController ctrl;
    ctrl.initialize(&map, &hist, nullptr);
    ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&settings);
    ::TestHarness::setTestBrush(ctrl, emptyWall);

    ctrl.beginStroke();
    ctrl.continueStroke({10, 10, 7});
    ctrl.continueStroke({12, 10, 7});
    const bool committed = ctrl.endStroke();

    require(!committed,
            "Gap #3: empty WallBrush hollow union drag must return false");
    require(!map.hasChanges() && map.getRevision() == revBefore,
            "Gap #3: empty WallBrush hollow union drag must not dirty map");
    require(!hist.canUndo(),
            "Gap #3: empty WallBrush hollow union drag must not push undo");
    require(map.getTile({10, 10, 7}) == nullptr,
            "Gap #3: empty WallBrush hollow union drag must not leave empty "
            "tiles");
  }

  // Gap #4: HouseBrush AUTO_ASSIGN_DOORID assigns only real non-decoration
  // doors, skipping WallDecoration "any door" overlays and archways.
  {
    BrushRegistry reg;
    auto wbPtr = makeFullWall("hb_wall", 8200, reg);
    wbPtr->addDoorItem(
        WallAlign::Horizontal,
        makeDoor(WallAlign::Horizontal, DoorType::Normal, 8250, false));
    wbPtr->addDoorItem(
        WallAlign::Horizontal,
        makeDoor(WallAlign::Horizontal, DoorType::Archway, 8260, false));
    auto decoPtr = std::make_unique<WallDecorationBrush>("hb_deco", 8270, reg);
    decoPtr->addDoorItem(
        WallAlign::Horizontal,
        makeDoor(WallAlign::Horizontal, DoorType::Normal, 8271, false));
    auto *wb = wbPtr.get();
    auto *deco = decoPtr.get();
    reg.addBrush(std::move(wbPtr));
    reg.addBrush(std::move(decoPtr));

    ItemType doorType;
    doorType.item_type = ItemTypeEnum::Door;

    ChunkedMap map;
    map.createNew(32, 32, 1098);
    const Position p{10, 10, 7};
    auto *tile = map.getOrCreateTile(p);
    auto baseDoor = makeOwned(reg, *wb, 8250);
    baseDoor->setType(&doorType);
    auto decoDoor = makeOwned(reg, *deco, 8271);
    decoDoor->setType(&doorType);
    auto archway = makeOwned(reg, *wb, 8260);
    archway->setType(&doorType);
    auto *baseDoorPtr = baseDoor.get();
    auto *decoDoorPtr = decoDoor.get();
    auto *archwayPtr = archway.get();
    tile->addItemDirect(std::move(baseDoor));
    tile->addItemDirect(std::move(decoDoor));
    tile->addItemDirect(std::move(archway));

    Services::BrushSettingsService settings;
    settings.setAutoAssignDoorId(true);
    DrawContext ctx;
    ctx.brushRegistry = &reg;
    ctx.brushSettings = &settings;

    HouseBrush hb;
    hb.setHouseId(1);
    hb.draw(map, tile, ctx);

    require(baseDoorPtr->getDoorId() == 1,
            "Gap #4: base real door must receive doorId 1");
    require(decoDoorPtr->getDoorId() == 0,
            "Gap #4: WallDecoration door overlay must not receive doorId");
    require(archwayPtr->getDoorId() == 0,
            "Gap #4: archway item must not receive doorId");
  }

  // Gap #5: canRotateItemAt delegates door check to canSwitchDoorAt.
  {
    BrushRegistry reg;
    auto wbPtr = makeFullWall("rot_wall", 8300, reg);
    wbPtr->addDoorItem(
        WallAlign::Horizontal,
        makeDoor(WallAlign::Horizontal, DoorType::Archway, 8310, false));
    wbPtr->addDoorItem(
        WallAlign::Horizontal,
        makeDoor(WallAlign::Horizontal, DoorType::Normal, 8320, false));
    wbPtr->addDoorItem(
        WallAlign::Horizontal,
        makeDoor(WallAlign::Horizontal, DoorType::Normal, 8321, true));
    auto *wb = wbPtr.get();
    reg.addBrush(std::move(wbPtr));

    ChunkedMap map;
    map.createNew(32, 32, 1098);
    HistoryManager hist;
    BrushController ctrl;
    ctrl.initialize(&map, &hist, nullptr);
    ctrl.setBrushRegistry(&reg);

    const Position pArch{10, 10, 7};
    const Position pDoor{12, 10, 7};
    map.getOrCreateTile(pArch)->addItemDirect(makeOwned(reg, *wb, 8310));
    map.getOrCreateTile(pDoor)->addItemDirect(makeOwned(reg, *wb, 8320));

    require(!ctrl.canRotateItemAt(pArch),
            "Gap #5: canRotateItemAt must return false on closed-only archway");
    require(!ctrl.rotateItemAt(pArch),
            "Gap #5: rotateItemAt must return false on closed-only archway");
    require(ctrl.canRotateItemAt(pDoor),
            "Gap #5: canRotateItemAt must return true on toggleable door");
  }

  // Gap #6: DoorBrush erase notifies the full 3x3 neighborhood.
  {
    BrushRegistry reg;
    auto wbPtr = makeFullWall("hate_erase_wall", 8400, reg);
    DoorNode hateDoor =
        makeDoor(WallAlign::Horizontal, DoorType::Normal, 8450, false, true);
    wbPtr->addDoorItem(WallAlign::Horizontal, hateDoor);
    wbPtr->addWallHateMeItem(8450);
    auto *wb = wbPtr.get();
    reg.addBrush(std::move(wbPtr));

    ChunkedMap map;
    map.createNew(32, 32, 1098);
    HistoryManager hist;
    BrushController ctrl;
    ctrl.initialize(&map, &hist, nullptr);
    ctrl.setBrushRegistry(&reg);

    std::vector<Position> notified;
    ctrl.setTilesMutatedCallback([&](const std::vector<Position> &positions) {
      notified.insert(notified.end(), positions.begin(), positions.end());
    });

    const Position p{10, 10, 7};
    const Position nb{11, 10, 7};
    map.getOrCreateTile(p)->addItemDirect(makeOwned(reg, *wb, 8450));
    map.getOrCreateTile(nb)->addItemDirect(makeOwned(reg, *wb, 8406));

    ::TestHarness::setTestBrush(ctrl, ctrl.getNormalDoorBrush());
    require(ctrl.eraseBrush(p),
            "Gap #6: erasing WallHateMe door must succeed");
    require(notified.size() == 9,
            "Gap #6: DoorBrush erase must notify all 9 tiles of 3x3 "
            "neighborhood");
    require(std::find(notified.begin(), notified.end(), nb) != notified.end(),
            "Gap #6: DoorBrush erase notification must include neighbor nb");
  }

  // Gap #7: placeWallTile specialAction skips non-toggleable door / 1-variant
  // wall and operates on the second wall item on multi-wall tiles.
  {
    BrushRegistry reg;
    auto wbAPtr = std::make_unique<WallBrush>("multi_a", 8500, reg);
    wbAPtr->addWallItem(WallAlign::Horizontal, 8506, 10);
    wbAPtr->addDoorItem(
        WallAlign::Horizontal,
        makeDoor(WallAlign::Horizontal, DoorType::Archway, 8510, false));
    auto wbBPtr = std::make_unique<WallBrush>("multi_b", 8600, reg);
    wbBPtr->addWallItem(WallAlign::Horizontal, 8606, 10);
    wbBPtr->addWallItem(WallAlign::Horizontal, 8607, 0);
    wbBPtr->addDoorItem(
        WallAlign::Horizontal,
        makeDoor(WallAlign::Horizontal, DoorType::Normal, 8620, false));
    wbBPtr->addDoorItem(
        WallAlign::Horizontal,
        makeDoor(WallAlign::Horizontal, DoorType::Normal, 8621, true));
    auto *wbA = wbAPtr.get();
    auto *wbB = wbBPtr.get();
    reg.addBrush(std::move(wbAPtr));
    reg.addBrush(std::move(wbBPtr));

    DrawContext altCtx;
    altCtx.specialAction = true;
    altCtx.modifiers = Modifiers::Alt;
    altCtx.brushRegistry = &reg;

    Tile doorTile(Position{10, 10, 7});
    doorTile.addItemDirect(makeOwned(reg, *wbA, 8510));
    doorTile.addItemDirect(makeOwned(reg, *wbB, 8620));
    const auto doorRes = wbA->placeWallTile(doorTile, altCtx);
    require(doorRes.changed && hasId(&doorTile, 8510) &&
                hasId(&doorTile, 8621),
            "Gap #7: specialAction must skip closed-only archway and toggle "
            "second door");

    Tile wallTile(Position{11, 10, 7});
    wallTile.addItemDirect(makeOwned(reg, *wbA, 8506));
    wallTile.addItemDirect(makeOwned(reg, *wbB, 8606));
    const auto wallRes = wbA->placeWallTile(wallTile, altCtx);
    require(wallRes.changed && hasId(&wallTile, 8506) &&
                hasId(&wallTile, 8607),
            "Gap #7: specialAction must skip 1-variant wall and cycle second "
            "wall");
  }

  // Minor: resolveDoorTarget prefers item->getOwnerBrushId() over registry
  // lookup order when two WallBrushes share the same door server ID.
  {
    BrushRegistry reg;
    auto wb1Ptr = makeFullWall("shared_1", 8700, reg);
    auto wb2Ptr = makeFullWall("shared_2", 8800, reg);
    wb1Ptr->addDoorItem(
        WallAlign::Horizontal,
        makeDoor(WallAlign::Horizontal, DoorType::Normal, 8801, false));
    wb2Ptr->addDoorItem(
        WallAlign::Horizontal,
        makeDoor(WallAlign::Horizontal, DoorType::Normal, 8801, false));
    auto *wb2 = wb2Ptr.get();
    reg.addBrush(std::move(wb1Ptr));
    reg.addBrush(std::move(wb2Ptr));

    Tile tile(Position{10, 10, 7});
    tile.addItemDirect(makeOwned(reg, *wb2, 8801));
    const auto resolved = resolveDoorTarget(&tile, &reg, nullptr);
    require(resolved.wallBrush == wb2,
            "Minor: resolveDoorTarget must prefer item->getOwnerBrushId()");
  }

  // Review P2 #13: 3-step WallHollowStroke (Size=3) snapshots full 3x3 affected
  // neighborhood so an adjacent chance=0 wall variant survives carve-back.
  {
    BrushRegistry reg;
    auto wbPtr = makeFullWall("hollow_var_wall", 9000, reg);
    wbPtr->addWallItem(WallAlign::WestT, 9099, 0); // matches N|E|S neighbors after Step 3 carve-back
    auto *wb = wbPtr.get();
    reg.addBrush(std::move(wbPtr));

    ChunkedMap map;
    map.createNew(32, 32, 1098);
    const Position pVar{12, 10, 7};
    map.getOrCreateTile(pVar)->addItemDirect(makeOwned(reg, *wb, 9099));

    HistoryManager hist;
    Services::BrushSettingsService settings;
    settings.setBrushSizeAxes(3, 3);
    settings.setAutoBorder(true);

    BrushController ctrl;
    ctrl.initialize(&map, &hist, nullptr);
    ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&settings);
    ::TestHarness::setTestBrush(ctrl, wb);

    ctrl.beginStroke();
    ctrl.continueStroke({10, 10, 7}); // Step 1: border {11,10} neighbors pVar -> rebuilds pVar
    ctrl.continueStroke({11, 10, 7}); // Step 2: border moves onto pVar (diff.added)
    ctrl.continueStroke({12, 10, 7}); // Step 3: carves pVar into diff.removed
    require(ctrl.endStroke(), "Review P2 #13: 3-step hollow stroke must commit");
    require(hasId(map.getTile(pVar), 9099),
            "Review P2 #13: preStrokeTiles must preserve chance=0 variant 9099 "
            "before Step 1 rebuildTiles mutates it");
  }

  // Review P2 #14: MapEditingService::moveItems + on_borderize_tiles keeps
  // realigned wall selected and rejects border / differing-owner wall replacements.
  {
    BrushRegistry reg;
    auto wbPtr = makeFullWall("mv_wall", 9100, reg);
    auto wbBPtr = makeFullWall("mv_wall_b", 9200, reg);
    auto decoPtr = std::make_unique<WallDecorationBrush>("mv_deco", 9300, reg);
    decoPtr->addWallItem(WallAlign::Horizontal, 9306, 10);
    auto *wb = wbPtr.get();
    auto *wbB = wbBPtr.get();
    auto *deco = decoPtr.get();
    reg.addBrush(std::move(wbPtr));
    reg.addBrush(std::move(wbBPtr));
    reg.addBrush(std::move(decoPtr));

    ItemType borderType;
    borderType.flags = ItemFlag::AlwaysOnBottom;
    borderType.always_on_top_order = 1;

    ChunkedMap map;
    map.createNew(32, 32, 1098);
    const Position src{10, 10, 7}, dst{12, 10, 7};
    map.getOrCreateTile(src)->addItemDirect(makeOwned(reg, *wb, 9106));
    map.getOrCreateTile({12, 11, 7})->addItemDirect(makeOwned(reg, *wb, 9100));

    Services::Selection::SelectionService sel;
    sel.addEntity(Domain::Selection::SelectionEntry::forItem(src, 0, 9106));
    HistoryManager hist;
    Services::MapEditingService editor;
    Services::MapEditingService::MoveOptions opts;
    opts.brush_registry = &reg;
    opts.borderize_drag = true;
    opts.borderize_drag_threshold = 10;
    opts.on_borderize_tiles = [&](const std::vector<Position> &) {
      if (auto *t = map.getTile(dst)) {
        if (auto *it = t->getItem(0)) it->setServerId(9104);
      }
    };
    require(editor.moveItems(&map, sel, hist, 2, 0, 0, opts),
            "Review P2 #14: moveItems must succeed");
    auto entries = sel.getAllEntries();
    require(entries.size() == 1 && entries[0].id.position == dst &&
                entries[0].item_id == 9104,
            "Review P2 #14: realigned wall must remain selected after move");

    // Replacing a moved WallDecoration with an AlwaysOnBottom border (same ptr)
    // must NOT select the border; differing owner or unowned replacement must NOT re-select.
    auto runReplaceCase = [&](ChunkedMap &m, std::unique_ptr<Item> item,
                              uint16_t oldSid, auto &&mutate) {
      m.createNew(32, 32, 1098);
      m.getOrCreateTile(src)->addItemDirect(std::move(item));
      sel.clear();
      sel.addEntity(Domain::Selection::SelectionEntry::forItem(src, 0, oldSid));
      opts.on_borderize_tiles = [&](const std::vector<Position> &) {
        if (auto *t = m.getTile(dst)) if (auto *it = t->getItem(0)) mutate(*it);
      };
      return editor.moveItems(&m, sel, hist, 2, 0, 0, opts);
    };
    ChunkedMap bMap, wMap, uMap, oMap;
    require(runReplaceCase(bMap, makeOwned(reg, *deco, 9306), 9306,
                [&](Item &it) { it.setServerId(4500); it.setType(&borderType); it.setOwnerBrushId(InvalidBrushId); }) &&
                sel.getAllEntries().empty(),
            "Review P2 #14: border replacement at same pointer must not be re-selected");
    require(runReplaceCase(wMap, makeOwned(reg, *wb, 9106), 9106,
                [&](Item &it) { it.setServerId(9206); it.setOwnerBrushId(reg.getBrushId(wbB)); }) &&
                sel.getAllEntries().empty(),
            "Review P2 #14: differing owner_brush_id wall must not be re-selected");
    require(runReplaceCase(uMap, makeOwned(reg, *wb, 9106), 9106,
                [](Item &it) { it.setServerId(9206); it.setOwnerBrushId(InvalidBrushId); }) &&
                sel.getAllEntries().empty(),
            "Review P2 #14: owned wall replaced by unowned wall must not be re-selected");
    require(runReplaceCase(oMap, std::make_unique<Item>(9106), 9106,
                [](Item &it) { it.setServerId(9104); }),
            "Review P2 #14: unowned wall moveItems must succeed");
    entries = sel.getAllEntries();
    require(entries.size() == 1 && entries[0].id.position == dst && entries[0].item_id == 9104,
            "Review P2 #14: unowned wall realigned in-place must stay selected");
  }

  // Review P2 #7 & P3: Rendering::ResolvedTileHooks priority & ground fallback.
  {
    Services::ClientDataService cds;
    cds.registerWallHookFallback(5001, 1u); // south
    cds.registerWallHookFallback(5002, 2u); // east

    ItemType plain, hookSouth, hookEast;
    hookSouth.flags = ItemFlag::HookSouth;
    hookEast.flags = ItemFlag::HookEast;

    Rendering::ResolvedTileHooks h1;
    h1.accumulate(&plain, 5002, &cds);
    h1.accumulate(&plain, 5001, &cds);
    h1.finalize();
    require(h1.hook_south && !h1.hook_east,
            "ResolvedTileHooks: fallback 1u (south) must beat 2u (east)");

    Rendering::ResolvedTileHooks h2;
    h2.accumulate(&plain, 5001, &cds);
    h2.accumulate(&hookEast, 5002, &cds);
    h2.finalize();
    require(!h2.hook_south && h2.hook_east,
            "ResolvedTileHooks: explicit DAT HookEast must override fallback 1u");

    Rendering::ResolvedTileHooks h3;
    h3.accumulate(&plain, 5002, &cds);
    h3.finalize();
    require(!h3.hook_south && h3.hook_east,
            "ResolvedTileHooks: ground/slot fallback 2u must resolve east hook");
  }
}

} // namespace WallTriadParity
