#pragma once

#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/DoorBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/WallDecorationBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include "Tests/TestBrushModeHelper.h"
#include <algorithm>
#include <memory>
#include <vector>

namespace {

inline void requireWallBrushCoreCases() {
  using namespace MapEditor;
  using namespace MapEditor::Brushes;
  using namespace MapEditor::Domain;

  // 1. Untouchable wall preserved during neighbor rebuild (synthetic brush)
  {
    BrushRegistry reg;
    auto wbPtr = std::make_unique<WallBrush>("synth_wall", 100, reg);
    wbPtr->addWallItem(WallAlign::Horizontal, 100, 10);
    wbPtr->addWallItem(WallAlign::Vertical, 101, 10);
    wbPtr->addWallItem(WallAlign::Untouchable, 199, 10);
    wbPtr->addWallHateMeItem(888);
    auto *wb = wbPtr.get();
    reg.addBrush(std::move(wbPtr));

    ChunkedMap map;
    map.createNew(32, 32, 1098);
    const Position p1{10, 10, 7};
    const Position p2{11, 10, 7};
    map.getOrCreateTile(p1)->addItemDirect(makeOwnedItem(reg, *wb, 199));
    map.getOrCreateTile(p2)->addItemDirect(makeOwnedItem(reg, *wb, 100));
    wb->rebuildAround(map, p2);
    require(tileContainsItemId(*map.getTile(p1), 199),
            "Untouchable wall item must be preserved during rebuild");

    // 2. WallHateMe breaks neighbor connection via registry item-level check
    require(reg.isWallHateMeItem(888), "WallHateMe must register at item level in BrushRegistry");
    auto wb2Ptr = std::make_unique<WallBrush>("other_wall", 200, reg);
    wb2Ptr->addWallItem(WallAlign::Pole, 203, 10);
    wb2Ptr->addWallItem(WallAlign::Vertical, 200, 10);
    wb2Ptr->addWallItem(WallAlign::Horizontal, 201, 10);
    wb2Ptr->addWallItem(WallAlign::WestEnd, 202, 10);
    wb2Ptr->addFriendName("synth_wall");
    auto *wb2 = wb2Ptr.get();
    reg.addBrush(std::move(wb2Ptr));

    const Position h1{20, 20, 7};
    const Position h2{21, 20, 7};
    map.getOrCreateTile(h1)->addItemDirect(makeOwnedItem(reg, *wb2, 201));
    map.getOrCreateTile(h2)->addItemDirect(makeOwnedItem(reg, *wb2, 201));
    wb2->rebuildTile(map, h1);
    require(tileContainsItemId(*map.getTile(h1), 202),
            "Friend wall without hate-me item should connect to WestEnd (202)");
    map.getTile(h2)->addItemDirect(std::make_unique<Item>(888));
    wb2->rebuildTile(map, h1);
    require(tileContainsItemId(*map.getTile(h1), 203),
            "WallHateMe item must break wall connection");
  }

  // 3. WallDecorationBrush: no wildcard, no rebuild, resolver/preview, no-op dirty guard, door-missing deco kept
  {
    BrushRegistry reg;
    auto basePtr = std::make_unique<WallBrush>("base_wall", 300, reg);
    basePtr->addWallItem(WallAlign::Horizontal, 300, 10);
    basePtr->addWallItem(WallAlign::Vertical, 301, 10);
    DoorNode dClosed;
    dClosed.type = DoorType::Normal;
    dClosed.isOpen = false;
    dClosed.isLocked = false;
    dClosed.alignment = WallAlign::Horizontal;
    dClosed.items.push_back(350);
    DoorNode dOpen;
    dOpen.type = DoorType::Normal;
    dOpen.isOpen = true;
    dOpen.isLocked = false;
    dOpen.alignment = WallAlign::Horizontal;
    dOpen.items.push_back(351);
    DoorNode dLocked;
    dLocked.type = DoorType::Normal;
    dLocked.isOpen = false;
    dLocked.isLocked = true;
    dLocked.alignment = WallAlign::Horizontal;
    dLocked.items.push_back(352);
    // Register locked BEFORE unlocked to catch lock-rank regressions (P0).
    basePtr->addDoorItem(WallAlign::Horizontal, dLocked);
    basePtr->addDoorItem(WallAlign::Horizontal, dClosed);
    basePtr->addDoorItem(WallAlign::Horizontal, dOpen);
    auto *base = basePtr.get();
    reg.addBrush(std::move(basePtr));

    auto decoPtr = std::make_unique<WallDecorationBrush>("moss", 400, reg);
    decoPtr->addWallItem(WallAlign::Horizontal, 400, 10);
    decoPtr->addWallItem(WallAlign::Vertical, 401, 10);
    auto *deco = decoPtr.get();
    reg.addBrush(std::move(decoPtr));

    require(!base->connectsTo(deco),
            "WallDecorationBrush must NOT be a wildcard in connectsTo()");

    // collectOwnedItemIds includes door IDs
    std::vector<uint16_t> owned;
    base->collectOwnedItemIds(owned);
    require(std::find(owned.begin(), owned.end(), 350) != owned.end() &&
                std::find(owned.begin(), owned.end(), 351) != owned.end() &&
                std::find(owned.begin(), owned.end(), 352) != owned.end(),
            "WallBrush::collectOwnedItemIds must include door IDs");

    // selectDoorItem lock rank via getDoorItemForAlign
    const auto openDoor = base->getDoorItemForAlign(WallAlign::Horizontal, DoorType::Normal, true, false);
    const auto closedUnlocked = base->getDoorItemForAlign(WallAlign::Horizontal, DoorType::Normal, false, false);
    const auto closedLocked = base->getDoorItemForAlign(WallAlign::Horizontal, DoorType::Normal, false, true);
    require(openDoor && openDoor->getItem() == 351, "open door rank mismatch");
    require(closedUnlocked && closedUnlocked->getItem() == 350, "closed unlocked door rank mismatch");
    require(closedLocked && closedLocked->getItem() == 352, "closed locked door rank mismatch");

    ChunkedMap map;
    map.createNew(32, 32, 1098);
    const Position pos{8, 8, 7};
    auto *tile = map.getOrCreateTile(pos);
    tile->addItemDirect(makeOwnedItem(reg, *base, 300));
    tile->addItemDirect(makeOwnedItem(reg, *deco, 400));

    // WallDecorationBrush::rebuildTile/rebuildAround are no-ops
    const uint32_t revBeforeRebuild = map.getRevision();
    deco->rebuildTile(map, pos);
    deco->rebuildAround(map, pos);
    require(map.getRevision() == revBeforeRebuild,
            "WallDecorationBrush rebuildTile/rebuildAround must be no-ops");

    // No-op undraw on tile without deco does not dirty map
    const Position emptyPos{9, 9, 7};
    map.getOrCreateTile(emptyPos);
    const uint32_t revBeforeUndraw = map.getRevision();
    deco->undraw(map, map.getTile(emptyPos));
    require(map.getRevision() == revBeforeUndraw,
            "WallDecorationBrush::undraw no-op must not mark map changed");

    // Unmatched decoration is preserved when applying/switching/removing door
    require(base->applyDoor(map, *tile, DoorType::Normal, false, false, InvalidBrushId, false),
            "applyDoor failed on decorated wall");
    require(tileContainsItemId(*tile, 350) && tileContainsItemId(*tile, 400),
            "unmatched wall decoration must be preserved when applying door");
    require(tile->getItem(0)->getOwnerBrushId() == reg.getBrushId(base),
            "applyDoor must preserve base wall ownerBrushId");
    require(base->switchDoor(map, *tile, tile->getItem(0), false),
            "switchDoor failed");
    require(tileContainsItemId(*tile, 351) && tileContainsItemId(*tile, 400),
            "unmatched wall decoration must be preserved when switching door");
    require(base->removeDoor(map, *tile, tile->getItem(0)),
            "removeDoor failed");
    require(tileContainsItemId(*tile, 300) && tileContainsItemId(*tile, 400),
            "unmatched wall decoration must be preserved when removing door");

    // WallDecorationResolver + AutoborderBrushPreviewProvider
    Services::BrushSettingsService settings;
    settings.setStandardSize(0);
    Services::Preview::AutoborderBrushPreviewProvider preview(deco, &settings, &map, &reg, nullptr);
    const Position previewPos{12, 12, 7};
    map.getOrCreateTile(previewPos)->addItemDirect(makeOwnedItem(reg, *base, 300));
    preview.updateCursorPosition(previewPos);
    preview.prepare();
    require(!preview.getTiles().empty(),
            "WallDecorationBrush preview provider must emit tiles via WallDecorationResolver");

    // Bug #1: WallDecorationBrush on empty tile (no base wall) emits fallback preview item
    const Position offWallPos{13, 12, 7};
    preview.updateCursorPosition(offWallPos);
    preview.prepare();
    const auto &offWallTiles = preview.getTiles();
    require(!offWallTiles.empty() && !offWallTiles.front().items.empty() &&
                offWallTiles.front().items.front().itemId == deco->getPreviewItemId(),
            "WallDecorationBrush preview on empty tile must emit fallback preview item");

    // Bug #7: Already-painted wall / ground preview must emit fallback footprint tiles (0 diffs)
    const Position paintedWallPos{14, 12, 7};
    map.getOrCreateTile(paintedWallPos)->addItemDirect(makeOwnedItem(reg, *base, 300));
    Services::Preview::AutoborderBrushPreviewProvider wallPreview(base, &settings, &map, &reg, nullptr);
    wallPreview.updateCursorPosition(paintedWallPos);
    wallPreview.prepare();
    require(!wallPreview.getTiles().empty() && !wallPreview.getTiles().front().items.empty(),
            "WallBrush preview on already-painted tile must emit fallback footprint tiles");

    auto groundPtr = std::make_unique<GroundBrush>("fb_ground", 500, reg);
    groundPtr->addGroundItem(500, 10);
    auto *fbGround = groundPtr.get();
    reg.addBrush(std::move(groundPtr));
    const Position paintedGroundPos{14, 13, 7};
    fbGround->draw(map, map.getOrCreateTile(paintedGroundPos),
                   {.brushRegistry = &reg, .ownerBrushId = reg.getBrushId(fbGround)});
    Services::Preview::AutoborderBrushPreviewProvider groundPreview(fbGround, &settings, &map, &reg, nullptr);
    groundPreview.updateCursorPosition(paintedGroundPos);
    groundPreview.prepare();
    require(!groundPreview.getTiles().empty() && !groundPreview.getTiles().front().items.empty() &&
                groundPreview.getTiles().front().items.front().itemId == 500,
            "GroundBrush preview on already-painted tile must emit fallback footprint tiles");

    // Stacked secondary base wall preserved during rebuildTile
    const Position stackPos{15, 15, 7};
    auto *stackTile = map.getOrCreateTile(stackPos);
    stackTile->addItemDirect(makeOwnedItem(reg, *base, 300));
    stackTile->addItemDirect(makeOwnedItem(reg, *base, 300));
    base->rebuildTile(map, stackPos);
    require(stackTile->getItemCount() == 2,
            "rebuildTile must preserve stacked secondary base walls");

    // DoorBrush: Alt toggle & AUTO_ASSIGN_DOORID inside house + no-op undo guard
    HistoryManager history;
    BrushController ctrl;
    ctrl.initialize(&map, &history, nullptr);
    ctrl.setBrushRegistry(&reg);
    ctrl.setBrushSettingsService(&settings);
    settings.setAutoAssignDoorId(true);

    auto house = std::make_unique<House>(10);
    house->name = "DoorHouse";
    const Position hPos1{20, 10, 7};
    const Position hPos2{21, 10, 7};
    house->tiles.push_back(hPos1);
    house->tiles.push_back(hPos2);
    map.addHouse(std::move(house));
    auto *ht1 = map.getOrCreateTile(hPos1);
    ht1->setHouseId(10);
    ht1->addItemDirect(makeOwnedItem(reg, *base, 300));
    auto *ht2 = map.getOrCreateTile(hPos2);
    ht2->setHouseId(10);
    ht2->addItemDirect(makeOwnedItem(reg, *base, 300));

    ::TestHarness::setTestBrush(ctrl, ctrl.getNormalDoorBrush());
    require(ctrl.applyBrush(hPos1), "door apply on house tile 1 failed");
    require(ht1->getItem(0)->getDoorId() == 1, "AUTO_ASSIGN_DOORID should assign doorId 1");
    require(ctrl.applyBrush(hPos2), "door apply on house tile 2 failed");
    require(ht2->getItem(0)->getDoorId() == 2, "AUTO_ASSIGN_DOORID should assign doorId 2");

    // Alt click toggles existing door closed <-> open
    require(ctrl.applyBrush(hPos1, 0x0004), "Alt door click should toggle door");
    require(tileContainsItemId(*ht1, 351), "Alt door click on closed door should open it");
    require(ctrl.applyBrush(hPos1, 0x0004), "second Alt door click should toggle back");
    require(tileContainsItemId(*ht1, 350), "second Alt door click on open door should close it");

    // No-op door draw on empty tile & erase on plain wall must NOT record undo
    history.clear();
    require(!ctrl.applyBrush({25, 25, 7}), "door draw on empty tile must return false");
    require(!history.canUndo(), "no-op door draw must not record undo");
    const Position plainWallPos{26, 26, 7};
    map.getOrCreateTile(plainWallPos)->addItemDirect(makeOwnedItem(reg, *base, 300));
    require(!ctrl.eraseBrush(plainWallPos), "door erase on plain wall must return false");
    require(!history.canUndo(), "no-op door erase must not record undo");

    // 4. P2-03: Tier-safe wall decoration insertion & wall tier-morph rebuild
    Services::ClientDataService tierCd;
    ItemType wallType{}, wallOrder1{}, commonDecoType{}, onTopDecoType{},
        sameTierDecoType{};
    wallType.server_id = wallType.client_id = 300;
    wallType.flags = ItemFlag::AlwaysOnBottom;
    wallType.always_on_top_order = 2;
    wallOrder1.server_id = wallOrder1.client_id = 301;
    wallOrder1.flags = ItemFlag::AlwaysOnBottom;
    wallOrder1.always_on_top_order = 1;
    commonDecoType.server_id = commonDecoType.client_id = 400; // Order 0 common
    onTopDecoType.server_id = onTopDecoType.client_id = 402;
    onTopDecoType.flags = ItemFlag::OnTop;
    sameTierDecoType.server_id = sameTierDecoType.client_id = 403;
    sameTierDecoType.flags = ItemFlag::AlwaysOnBottom;
    sameTierDecoType.always_on_top_order = 2;
    tierCd.getMutableItemDefinitionStore().setItems(
        {wallType, wallOrder1, commonDecoType, onTopDecoType, sameTierDecoType});
    reg.setClientDataService(&tierCd);

    auto commonDecoPtr = std::make_unique<WallDecorationBrush>("common_deco", 400, reg);
    commonDecoPtr->addWallItem(WallAlign::Horizontal, 400, 10);
    auto *commonDeco = commonDecoPtr.get();
    reg.addBrush(std::move(commonDecoPtr));

    auto onTopDecoPtr = std::make_unique<WallDecorationBrush>("ontop_deco", 402, reg);
    onTopDecoPtr->addWallItem(WallAlign::Horizontal, 402, 10);
    auto *onTopDeco = onTopDecoPtr.get();
    reg.addBrush(std::move(onTopDecoPtr));

    auto sameTierDecoPtr = std::make_unique<WallDecorationBrush>("same_deco", 403, reg);
    sameTierDecoPtr->addWallItem(WallAlign::Horizontal, 403, 10);
    auto *sameTierDeco = sameTierDecoPtr.get();
    reg.addBrush(std::move(sameTierDecoPtr));

    auto makeTypedWall = [&](uint16_t sid) {
      auto it = makeOwnedItem(reg, *base, sid);
      it->setType(tierCd.getItemTypeByServerId(sid));
      return it;
    };

    // Common (order 0) & OnTop (order 3) decorations must NEVER split isOnBottom prefix
    const Position tierPos{28, 28, 7};
    auto *tierTile = map.getOrCreateTile(tierPos);
    tierTile->addStackedItem(makeTypedWall(300));
    tierTile->addStackedItem(makeTypedWall(300));
    DrawContext decoCtx{.clientData = &tierCd, .brushRegistry = &reg,
                        .ownerBrushId = reg.getBrushId(commonDeco)};
    require(commonDeco->draw(map, tierTile, decoCtx),
            "common wall deco draw failed");
    require(tierTile->getItemCount() == 4u &&
                tierTile->getItem(0)->getServerId() == 300u &&
                tierTile->getItem(1)->getServerId() == 300u &&
                tierTile->getItem(2)->getServerId() == 400u &&
                tierTile->getItem(3)->getServerId() == 400u,
            "common (order 0) wall decoration must not split contiguous isOnBottom prefix");

    // Adding a 3rd wall inserts at end of isOnBottom prefix (index 2), after Wall1 & Wall2
    tierTile->addStackedItem(makeTypedWall(300));
    require(tierTile->getItemCount() == 5u &&
                tierTile->getItem(2)->getServerId() == 300u &&
                tierTile->getItem(3)->getServerId() == 400u,
            "subsequent wall addStackedItem must stay contiguous after Wall1 & Wall2");

    // OnTop (order 3) decoration also keeps prefix contiguous
    const Position topPos{29, 28, 7};
    auto *topTile = map.getOrCreateTile(topPos);
    topTile->addStackedItem(makeTypedWall(300));
    topTile->addStackedItem(makeTypedWall(300));
    DrawContext topCtx{.clientData = &tierCd, .brushRegistry = &reg,
                       .ownerBrushId = reg.getBrushId(onTopDeco)};
    require(onTopDeco->draw(map, topTile, topCtx) &&
                topTile->getItemCount() == 4u &&
                topTile->getItem(0)->getServerId() == 300u &&
                topTile->getItem(1)->getServerId() == 300u &&
                topTile->getItem(2)->getServerId() == 402u &&
                topTile->getItem(3)->getServerId() == 402u,
            "OnTop (order 3) wall decoration must not split contiguous isOnBottom prefix");

    // Same-tier (order 2) decoration stays directly after each base wall
    const Position samePos{30, 28, 7};
    auto *sameTile = map.getOrCreateTile(samePos);
    sameTile->addStackedItem(makeTypedWall(300));
    sameTile->addStackedItem(makeTypedWall(300));
    DrawContext sameCtx{.clientData = &tierCd, .brushRegistry = &reg,
                        .ownerBrushId = reg.getBrushId(sameTierDeco)};
    require(sameTierDeco->draw(map, sameTile, sameCtx) &&
                sameTile->getItemCount() == 4u &&
                sameTile->getItem(0)->getServerId() == 300u &&
                sameTile->getItem(1)->getServerId() == 403u &&
                sameTile->getItem(2)->getServerId() == 300u &&
                sameTile->getItem(3)->getServerId() == 403u,
            "same-tier (order 2) wall decoration must remain immediately after each wall");

    // WallBrushRebuild tier morph (order 2 -> order 1) keeps common deco outside isOnBottom prefix
    const Position morphPos{28, 29, 7};
    const Position morphSouth{28, 30, 7};
    auto *morphTile = map.getOrCreateTile(morphPos);
    morphTile->addStackedItem(makeTypedWall(300));
    auto rawCommonDeco = makeOwnedItem(reg, *commonDeco, 400);
    rawCommonDeco->setType(tierCd.getItemTypeByServerId(400));
    morphTile->addItemDirect(std::move(rawCommonDeco));
    morphTile->addStackedItem(makeTypedWall(300));
    map.getOrCreateTile(morphSouth)->addStackedItem(makeTypedWall(301));
    base->rebuildTile(map, morphPos);
    bool seenNonBottom = false;
    for (size_t i = 0; i < morphTile->getItemCount(); ++i) {
      const auto *t = morphTile->getItem(i)->getType();
      const bool onBottom = t && t->isOnBottom();
      if (!onBottom) seenNonBottom = true;
      require(!seenNonBottom || !onBottom,
              "WallBrushRebuild must keep isOnBottom prefix contiguous after tier morph");
    }
    reg.setClientDataService(nullptr);
  }
}

} // namespace
