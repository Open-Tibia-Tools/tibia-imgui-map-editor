#pragma once

#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/WallDecorationBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/OpaqueTileData.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "UI/Map/MapContextMenuHelpers.h"
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace ContextMenuCandidatesTest {

inline void check(bool condition, const std::string &msg) {
  if (!condition) {
    throw std::runtime_error(msg);
  }
}

inline std::unique_ptr<MapEditor::Domain::Item>
makeOwned(MapEditor::Brushes::BrushRegistry &registry,
          const MapEditor::Brushes::IBrush &brush, uint16_t itemId) {
  auto item = std::make_unique<MapEditor::Domain::Item>(itemId);
  item->setOwnerBrushId(registry.getBrushId(&brush));
  return item;
}

inline std::unique_ptr<MapEditor::Domain::Item>
makeTypedItem(uint32_t itemId, const MapEditor::Domain::ItemType *type) {
  auto item = std::make_unique<MapEditor::Domain::Item>(itemId);
  item->setType(type);
  return item;
}

inline void runAll() {
  using namespace MapEditor::Brushes;
  using namespace MapEditor::Domain;

  BrushRegistry registry;
  ChunkedMap map;
  map.createNew(32, 32, 1098);
  History::HistoryManager history;
  BrushController controller;
  controller.initialize(&map, &history, nullptr);
  controller.setBrushRegistry(&registry);
  MapEditor::AppLogic::CanvasModeCoordinator modeCoord(controller);

  // 1) DoodadBrush::getPreviewItemId fallback when lookId is cleared to 0
  //    (single-item alternative and composite-only alternative).
  {
    auto singleFallback =
        std::make_unique<DoodadBrush>("no_look_single", 0, registry, false);
    DoodadAlternative alt;
    alt.addSingleItem({.itemId = 7100, .chance = 10});
    singleFallback->addAlternative(std::move(alt));
    singleFallback->setLookId(0);
    check(singleFallback->getPreviewItemId() == 7100,
          "DoodadBrush::getPreviewItemId must fall back to first single item when lookId == 0");

    auto compFallback =
        std::make_unique<DoodadBrush>("no_look_comp", 0, registry, false);
    DoodadAlternative compAlt;
    CompositeItem comp;
    comp.chance = 10;
    CompositeItem::TileOffset ct;
    ct.dx = 0;
    ct.dy = 0;
    ct.items.push_back({.itemId = 7101});
    comp.tiles.push_back(std::move(ct));
    compAlt.addComposite(std::move(comp));
    compFallback->addAlternative(std::move(compAlt));
    compFallback->setLookId(0);
    check(compFallback->getPreviewItemId() == 7101,
          "DoodadBrush::getPreviewItemId must fall back to first composite item when lookId == 0");
  }

  // 2) Multi-RAW strict visual top-to-bottom ordering (OnTop -> Common ->
  //    OnBottom -> Ground last), primaryIndex tracking, invalid/0/>0xFFFF
  //    skipping, deduplication, and zero BrushRegistry mutation.
  {
    ItemType groundType;
    groundType.server_id = 100;
    groundType.group = ItemGroup::Ground;

    ItemType bottomType;
    bottomType.server_id = 150;
    bottomType.flags = ItemFlag::AlwaysOnBottom;

    ItemType commonLowType;
    commonLowType.server_id = 200;

    ItemType commonHighType;
    commonHighType.server_id = 300;

    ItemType onTopType;
    onTopType.server_id = 400;
    onTopType.flags = ItemFlag::OnTop;

    Tile *tile = map.getOrCreateTile({5, 5, 7});
    tile->setGround(makeTypedItem(100, &groundType));
    tile->addItemDirect(makeTypedItem(150, &bottomType));
    tile->addItemDirect(makeTypedItem(200, &commonLowType));
    tile->addItemDirect(makeTypedItem(400, &onTopType));
    tile->addItemDirect(makeTypedItem(300, &commonHighType));
    tile->addItemDirect(makeTypedItem(200, &commonLowType)); // duplicate
    tile->addItemDirect(std::make_unique<Item>(0));          // zero ID
    tile->addItemDirect(std::make_unique<Item>(70000));      // > 0xFFFF
    auto invalidItem = std::make_unique<Item>(999);
    invalidItem->setInvalidOtbmData(InvalidOtbmItemData{});
    tile->addItemDirect(std::move(invalidItem));

    const Item *groundPtr = tile->getGround();
    const Item *commonLowPtr = tile->getItem(1);

    const uint64_t epochBefore = registry.getMutationEpoch();
    const auto rawDefault =
        controller.resolveBrushesFromTile(*tile, BrushPickMode::Raw);
    check(registry.getMutationEpoch() == epochBefore,
          "resolveBrushesFromTile(Raw) must not eagerly mutate BrushRegistry");
    // Expected visual top-to-bottom order:
    //   OnTop(400) -> Common rev(200, 300) -> OnBottom(150) -> Ground(100)
    check(rawDefault.size() == 5 &&
              rawDefault.candidates[0].rawItemId == 400 &&
              rawDefault.candidates[1].rawItemId == 200 &&
              rawDefault.candidates[2].rawItemId == 300 &&
              rawDefault.candidates[3].rawItemId == 150 &&
              rawDefault.candidates[4].rawItemId == 100 &&
              rawDefault.primaryIndex == 0,
          "Raw candidates must follow visual top-to-bottom order with ground LAST and skip invalid/0/>0xFFFF");

    // When ground is selected, list order stays visual top-to-bottom (ground
    // LAST) while primaryIndex points directly to ground (index 4).
    const auto rawGroundSelected =
        controller.resolveBrushesFromTile(*tile, BrushPickMode::Raw, groundPtr);
    check(rawGroundSelected.size() == 5 &&
              rawGroundSelected.candidates[0].rawItemId == 400 &&
              rawGroundSelected.candidates[4].rawItemId == 100 &&
              rawGroundSelected.primaryIndex == 4,
          "Selecting ground must keep visual list order (ground LAST) and set primaryIndex to ground");

    const auto rawMidSelected = controller.resolveBrushesFromTile(
        *tile, BrushPickMode::Raw, commonLowPtr);
    check(rawMidSelected.primaryIndex == 1 &&
              rawMidSelected.primary()->rawItemId == 200,
          "Selecting a middle item must point primaryIndex to that item without scrambling order");

    check(modeCoord.selectResolvedBrush(
              *rawGroundSelected.primary(),
              MapEditor::Core::BrushActivationReason::ContextMenuPick),
          "selectResolvedBrush(primary Raw ground) must succeed");
    const auto *active = controller.getCurrentBrush();
    check(active && active->getType() == BrushType::Raw &&
              static_cast<const RawBrush *>(active)->getItemId() == 100,
          "Activating primary Raw candidate must select RawBrush(100)");
  }

  // 3) Ground multi-candidate visual ordering (borders above ground, tile
  //    ground LAST) + primaryIndex selection (border vs ground vs non-border).
  {
    BorderBlock grassBorder;
    grassBorder.setTemplateId(21);
    grassBorder.addItem(EdgeType::S, 5101, 10);
    registry.registerBorderTemplate(21, grassBorder);

    BorderBlock sandBorder;
    sandBorder.setTemplateId(22);
    sandBorder.addItem(EdgeType::S, 5102, 10);
    registry.registerBorderTemplate(22, sandBorder);

    auto dirtGround = std::make_unique<GroundBrush>("dirt", 5001, registry);
    dirtGround->addGroundItem(5001, 10);
    dirtGround->setCollection();
    dirtGround->flagAsVisible();
    auto grassGround = std::make_unique<GroundBrush>("grass", 5002, registry);
    grassGround->addGroundItem(5002, 10);
    grassGround->addBorderRule(
        {.block = grassBorder, .outer = true, .targetName = "all"});
    auto sandGround = std::make_unique<GroundBrush>("sand", 5003, registry);
    sandGround->addGroundItem(5003, 10);
    sandGround->addBorderRule(
        {.block = sandBorder, .outer = true, .targetName = "all"});

    auto *dirtPtr = dirtGround.get();
    auto *grassPtr = grassGround.get();
    auto *sandPtr = sandGround.get();
    registry.addBrush(std::move(dirtGround));
    registry.addBrush(std::move(grassGround));
    registry.addBrush(std::move(sandGround));

    ItemType borderType;
    borderType.flags = ItemFlag::AlwaysOnBottom;
    ItemType commonType;

    Tile *tile = map.getOrCreateTile({5, 6, 7});
    tile->setGround(std::make_unique<Item>(5001));
    tile->addItemDirect(makeTypedItem(5101, &borderType)); // lower border (grass)
    tile->addItemDirect(makeTypedItem(5102, &borderType)); // higher border (sand)
    tile->addItemDirect(makeTypedItem(5999, &commonType)); // non-border item

    const Item *grassBorderItem = tile->getItem(0);
    const Item *nonBorderItem = tile->getItem(2);

    // Visual order: sand border (top) -> grass border -> dirt ground (LAST).
    // Default / non-border selection -> primary is tile's own ground (dirt).
    const auto gNonBorder = controller.resolveBrushesFromTile(
        *tile, BrushPickMode::Ground, nonBorderItem);
    check(gNonBorder.size() == 3 && gNonBorder.candidates[0].brush == sandPtr &&
              gNonBorder.candidates[1].brush == grassPtr &&
              gNonBorder.candidates[2].brush == dirtPtr &&
              gNonBorder.primaryIndex == 2,
          "Ground submenu must list border grounds top-to-bottom with tile ground LAST and primaryIndex on tile ground");

    // Explicitly selecting grass border -> primaryIndex points to grass.
    const auto gGrassBorder = controller.resolveBrushesFromTile(
        *tile, BrushPickMode::Ground, grassBorderItem);
    check(gGrassBorder.size() == 3 && gGrassBorder.primaryIndex == 1 &&
              gGrassBorder.primary()->brush == grassPtr,
          "Selecting a border item must set Ground primaryIndex to that border's GroundBrush");
  }

  // 4) Multi-Doodad (shared item, composite variant, same-brush dedup) +
  //    Collection filtering (excludes hidden/non-collection, includes Ground & Raw).
  {
    auto d1 = std::make_unique<DoodadBrush>("doodad_a", 1001, registry, false);
    {
      DoodadAlternative a;
      a.addSingleItem({.itemId = 1001, .chance = 10});
      a.addSingleItem({.itemId = 1002, .chance = 10});
      CompositeItem c;
      c.chance = 10;
      CompositeItem::TileOffset ct;
      ct.items.push_back({.itemId = 1004});
      c.tiles.push_back(std::move(ct));
      a.addComposite(std::move(c));
      d1->addAlternative(std::move(a));
    }
    auto d2 = std::make_unique<DoodadBrush>("doodad_b", 1003, registry, false);
    {
      DoodadAlternative a;
      a.addSingleItem({.itemId = 1002, .chance = 10}); // shared with d1
      a.addSingleItem({.itemId = 1003, .chance = 10});
      d2->addAlternative(std::move(a));
    }
    auto dHidden =
        std::make_unique<DoodadBrush>("doodad_hidden", 1005, registry, false);
    {
      DoodadAlternative a;
      a.addSingleItem({.itemId = 1005, .chance = 10});
      dHidden->addAlternative(std::move(a));
    }
    auto *d1Ptr = d1.get();
    auto *d2Ptr = d2.get();
    d1Ptr->setCollection();
    d1Ptr->flagAsVisible();
    d2Ptr->setCollection();
    d2Ptr->flagAsVisible();
    dHidden->setCollection(); // hasCollection=true, visibleInPalette=false
    registry.addBrush(std::move(d1));
    registry.addBrush(std::move(d2));
    registry.addBrush(std::move(dHidden));

    IBrush *rawColl = registry.getOrCreateRAWBrush(1006);
    rawColl->setCollection();
    rawColl->flagAsVisible();

    Tile *tile = map.getOrCreateTile({6, 5, 7});
    tile->setGround(std::make_unique<Item>(5001)); // dirt (collection ground!)
    tile->addItemDirect(std::make_unique<Item>(1006)); // collection RAW
    tile->addItemDirect(std::make_unique<Item>(1005)); // hidden doodad
    tile->addItemDirect(std::make_unique<Item>(1004)); // d1 composite variant 2
    tile->addItemDirect(std::make_unique<Item>(1002)); // top: d1 var 1 & d2 var 0
    const Item *compItem = tile->getItem(2);

    // Same-brush dedup keeps top-most item's variant (1002 -> var 1) by default.
    const auto doodads =
        controller.resolveBrushesFromTile(*tile, BrushPickMode::Doodad);
    check(doodads.size() == 3 && doodads.candidates[0].brush == d1Ptr &&
              doodads.candidates[1].brush == d2Ptr &&
              doodads.candidates[0].variation == 1 &&
              doodads.candidates[1].variation == 0 &&
              doodads.candidates[0].previewItemId == 1002,
          "Doodad dedup must keep top-most item variant by default and resolve shared doodads");

    // Selecting composite item (1004) overrides primary d1 variation to composite index 2.
    const auto doodadsCompPref = controller.resolveBrushesFromTile(
        *tile, BrushPickMode::Doodad, compItem);
    check(doodadsCompPref.primaryIndex == 0 &&
              doodadsCompPref.primary()->brush == d1Ptr &&
              doodadsCompPref.primary()->variation == 2 &&
              doodadsCompPref.primary()->previewItemId == 1004,
          "Selecting composite doodad item must preserve composite variant index and previewItemId");

    check(modeCoord.selectResolvedBrush(
              *doodadsCompPref.primary(),
              MapEditor::Core::BrushActivationReason::ContextMenuPick),
          "selectResolvedBrush(doodad composite) must succeed");
    check(controller.getCurrentBrush() == d1Ptr &&
              controller.getBrushVariation() == 2,
          "Activating doodad candidate must preserve matched composite variation");

    // Collection must exclude dHidden (visibleInPalette=false) and include d1, d2, rawColl, and dirt ground LAST.
    const auto collections =
        controller.resolveBrushesFromTile(*tile, BrushPickMode::Collection);
    check(collections.size() == 4 &&
              collections.candidates[0].brush == d1Ptr &&
              collections.candidates[1].brush == d2Ptr &&
              collections.candidates[2].brush == rawColl &&
              collections.candidates[3].brush == registry.getBrush("dirt"),
          "Collection mode must exclude hidden brushes and include visible Doodad, Raw, and Ground brushes in visual order");

    // Regression: non-collection top item passed as preferredItem must keep
    // Collection primaryIndex on topmost stacked collection item (NOT ground!).
    Tile *collOrderTile = map.getOrCreateTile({6, 6, 7});
    auto *grassCollGround = registry.getBrush("grass");
    grassCollGround->setCollection();
    grassCollGround->flagAsVisible();
    ItemType onBottomType;
    onBottomType.flags = ItemFlag::AlwaysOnBottom;
    collOrderTile->setGround(std::make_unique<Item>(5001)); // dirt (collection)
    collOrderTile->addItemDirect(makeTypedItem(1006, &onBottomType)); // lower OnBottom collection RAW
    collOrderTile->addItemDirect(makeTypedItem(5101, &onBottomType)); // higher OnBottom border (grass collection)
    collOrderTile->addItemDirect(std::make_unique<Item>(9876));       // top non-collection item
    const Item *topNonColl = collOrderTile->getItem(2);

    const auto collVisual = controller.resolveBrushesFromTile(
        *collOrderTile, BrushPickMode::Collection, topNonColl);
    check(collVisual.size() == 3 &&
              collVisual.candidates[0].brush == grassCollGround &&
              collVisual.candidates[1].brush == rawColl &&
              collVisual.candidates[2].brush == registry.getBrush("dirt") &&
              collVisual.primaryIndex == 0,
          "Collection must emit border grounds inline in visual order and keep primaryIndex at 0 when preferredItem is non-collection");
  }

  // 5) Multi-Wall, Multi-WallDecoration, and Multi-Door (including explicit
  //    DoorBrush owner priority over inferred WallBrush door type).
  {
    auto w1 = std::make_unique<WallBrush>("wall_a", 2001, registry);
    w1->addWallItem(WallAlign::Horizontal, 2001, 10);
    w1->addDoorItem(WallAlign::Horizontal,
                    DoorNode{.type = DoorType::Normal,
                             .alignment = WallAlign::Horizontal,
                             .items = {2010},
                             .isOpen = false,
                             .isLocked = false});
    w1->addDoorItem(WallAlign::Horizontal,
                    DoorNode{.type = DoorType::Window,
                             .alignment = WallAlign::Horizontal,
                             .items = {2011},
                             .isOpen = false,
                             .isLocked = false});
    auto w2 = std::make_unique<WallBrush>("wall_b", 2002, registry);
    w2->addWallItem(WallAlign::Vertical, 2002, 10);
    auto wd1 =
        std::make_unique<WallDecorationBrush>("torch_dec", 2020, registry);
    wd1->addWallItem(WallAlign::Horizontal, 2020, 10);
    auto wd2 =
        std::make_unique<WallDecorationBrush>("banner_dec", 2021, registry);
    wd2->addWallItem(WallAlign::Horizontal, 2021, 10);

    auto *w1Ptr = w1.get();
    auto *w2Ptr = w2.get();
    auto *wd1Ptr = wd1.get();
    auto *wd2Ptr = wd2.get();
    registry.addBrush(std::move(w1));
    registry.addBrush(std::move(w2));
    registry.addBrush(std::move(wd1));
    registry.addBrush(std::move(wd2));

    Tile *tile = map.getOrCreateTile({7, 5, 7});
    tile->addItemDirect(makeOwned(registry, *w1Ptr, 2001));
    tile->addItemDirect(makeOwned(registry, *w2Ptr, 2002));
    tile->addItemDirect(makeOwned(registry, *wd1Ptr, 2020));
    tile->addItemDirect(makeOwned(registry, *wd2Ptr, 2021));

    const auto walls =
        controller.resolveBrushesFromTile(*tile, BrushPickMode::Wall);
    check(walls.size() == 2 && walls.candidates[0].brush == w2Ptr &&
              walls.candidates[1].brush == w1Ptr,
          "Wall mode must return all walls on tile top-to-bottom");

    const auto decs =
        controller.resolveBrushesFromTile(*tile, BrushPickMode::WallDecoration);
    check(decs.size() == 2 && decs.candidates[0].brush == wd2Ptr &&
              decs.candidates[1].brush == wd1Ptr,
          "WallDecoration mode must return all decorations on tile top-to-bottom");

    Tile *doorTile = map.getOrCreateTile({7, 6, 7});
    // Item 2010 is registered as Normal on wall_a, but explicitly owned by LockedDoor!
    doorTile->addItemDirect(
        makeOwned(registry, *controller.getLockedDoorBrush(), 2010));
    doorTile->addItemDirect(std::make_unique<Item>(2011));

    const auto doors =
        controller.resolveBrushesFromTile(*doorTile, BrushPickMode::Door);
    check(doors.size() == 3 &&
              doors.candidates[0].brush == controller.getWindowBrush() &&
              doors.candidates[0].previewItemId == 2011 &&
              doors.candidates[1].brush == controller.getLockedDoorBrush() &&
              doors.candidates[1].previewItemId == 2010 &&
              doors.candidates[2].brush == controller.getNormalDoorBrush() &&
              doors.candidates[2].previewItemId == 2010,
          "Door mode must prioritize explicit DoorBrush owner ahead of inferred WallBrush door type with concrete previewItemId");
  }

  // 6) Multi-Border + Carpet collision safety + Multi-Table.
  {
    BorderBlock b1;
    b1.setTemplateId(11);
    b1.addItem(EdgeType::S, 3001, 10);
    registry.registerBorderTemplate(11, b1);
    BorderBlock b2;
    b2.setTemplateId(12);
    b2.addItem(EdgeType::S, 3002, 10);
    registry.registerBorderTemplate(12, b2);

    auto cTiny = std::make_unique<CarpetBrush>("tiny_carpet", 3001, registry);
    cTiny->addAlignedItem(EdgeType::Center, 3001, 10); // collides with border 11
    auto cNormal = std::make_unique<CarpetBrush>("red_carpet", 3010, registry);
    cNormal->addAlignedItem(EdgeType::Center, 3010, 10);
    auto t1 = std::make_unique<TableBrush>("table_a", 3020, registry);
    t1->addAlignedItem(TableAlign::Horizontal, 3020, 10);
    auto t2 = std::make_unique<TableBrush>("table_b", 3021, registry);
    t2->addAlignedItem(TableAlign::Horizontal, 3021, 10);

    auto *cTinyPtr = cTiny.get();
    auto *cNormalPtr = cNormal.get();
    auto *t1Ptr = t1.get();
    auto *t2Ptr = t2.get();
    registry.addBrush(std::move(cTiny));
    registry.addBrush(std::move(cNormal));
    registry.addBrush(std::move(t1));
    registry.addBrush(std::move(t2));

    Tile *tile = map.getOrCreateTile({8, 5, 7});
    tile->addItemDirect(std::make_unique<Item>(3001)); // unowned border 11
    tile->addItemDirect(std::make_unique<Item>(3002)); // unowned border 12
    tile->addItemDirect(makeOwned(registry, *cNormalPtr, 3010));
    tile->addItemDirect(makeOwned(registry, *t1Ptr, 3020));
    tile->addItemDirect(makeOwned(registry, *t2Ptr, 3021));

    const auto borders =
        controller.resolveBrushesFromTile(*tile, BrushPickMode::Border);
    check(borders.size() == 2 &&
              borders.candidates[0].brush == registry.getBorderBrush(12) &&
              borders.candidates[1].brush == registry.getBorderBrush(11),
          "Border mode must resolve all border brushes on tile");

    const auto carpets =
        controller.resolveBrushesFromTile(*tile, BrushPickMode::Carpet);
    check(carpets.size() == 1 && carpets.candidates[0].brush == cNormalPtr,
          "Carpet mode must not hijack unowned ground border items colliding with tiny carpet");

    Tile *tinyTile = map.getOrCreateTile({9, 5, 7});
    tinyTile->addItemDirect(makeOwned(registry, *cTinyPtr, 3001));
    check(controller.resolveBrushesFromTile(*tinyTile, BrushPickMode::Border)
              .empty(),
          "Border mode must not hijack explicitly CarpetBrush-owned colliding item");
    const auto tinyCarpets =
        controller.resolveBrushesFromTile(*tinyTile, BrushPickMode::Carpet);
    check(tinyCarpets.size() == 1 && tinyCarpets.candidates[0].brush == cTinyPtr,
          "Carpet mode must resolve explicitly owned tiny carpet");

    const auto tables =
        controller.resolveBrushesFromTile(*tile, BrushPickMode::Table);
    check(tables.size() == 2 && tables.candidates[0].brush == t2Ptr &&
              tables.candidates[1].brush == t1Ptr,
          "Table mode must resolve all tables on tile");
  }

  // 7) Multi-HouseExit (explicit + entry_position fallback + shouldOfferBrushOption),
  //    named & unnamed House, Spawn, and Creature.
  {
    auto h10 = std::make_unique<House>(10);
    h10->name = "Oak Villa";
    h10->entry_position = {10, 5, 7};
    map.addHouse(std::move(h10));

    auto h20 = std::make_unique<House>(20);
    h20->name = "Pine Cottage";
    h20->entry_position = {10, 5, 7};
    map.addHouse(std::move(h20));

    auto h30 = std::make_unique<House>(30); // unnamed house!
    h30->entry_position = {11, 5, 7};
    map.addHouse(std::move(h30));

    Outfit dragonOutfit{};
    dragonOutfit.lookType = 34;
    IBrush *dragonBrush =
        registry.upsertCreatureBrush("Dragon", dragonOutfit, false);

    Tile *tile = map.getOrCreateTile({10, 5, 7});
    tile->setHouseId(10);
    tile->addHouseExitId(10);
    tile->addHouseExitId(20);
    tile->setSpawn(std::make_unique<Spawn>(Position{10, 5, 7}, 3));
    tile->setCreature(std::make_unique<Creature>("Dragon", false));

    const auto exits =
        controller.resolveBrushesFromTile(*tile, BrushPickMode::HouseExit);
    check(exits.size() == 2 && exits.candidates[0].houseExitHouseId == 10 &&
              exits.candidates[1].houseExitHouseId == 20 &&
              exits.candidates[0].displayName == "Oak Villa (#10)" &&
              exits.candidates[1].displayName == "Pine Cottage (#20)",
          "HouseExit mode must resolve all houses sharing the exit tile");

    check(modeCoord.selectResolvedBrush(
              exits.candidates[1],
              MapEditor::Core::BrushActivationReason::ContextMenuPick),
          "selectResolvedBrush(HouseExit #20) must succeed");
    check(controller.getCurrentBrush() == controller.getHouseExitBrush() &&
              controller.getHouseExitBrush()->getHouseId() == 20,
          "Activating HouseExit candidate #2 must configure houseId 20");

    // HouseExit discovered purely via house->entry_position (tile->isHouseExit() == false)
    Tile *fallbackExitTile = map.getOrCreateTile({11, 5, 7});
    fallbackExitTile->setHouseId(30);
    check(!fallbackExitTile->isHouseExit(),
          "Precondition: tile has no cached house_exit_ids");
    const MapEditor::UI::BrushMenuContext fallbackMenuCtx{
        .tile = fallbackExitTile};
    check(MapEditor::UI::shouldOfferBrushOption(BrushPickMode::HouseExit,
                                                fallbackMenuCtx),
          "shouldOfferBrushOption(HouseExit) must not hide entry_position-only exits");
    const auto fallbackExits = controller.resolveBrushesFromTile(
        *fallbackExitTile, BrushPickMode::HouseExit);
    check(fallbackExits.size() == 1 &&
              fallbackExits.candidates[0].houseExitHouseId == 30 &&
              fallbackExits.candidates[0].displayName == "House #30",
          "HouseExit must resolve entry_position-only unnamed house as 'House #30'");

    const auto unnamedHouses = controller.resolveBrushesFromTile(
        *fallbackExitTile, BrushPickMode::House);
    check(unnamedHouses.size() == 1 && unnamedHouses.candidates[0].houseId == 30 &&
              unnamedHouses.candidates[0].displayName == "House #30",
          "House mode must format unnamed house as 'House #30'");

    const auto houses =
        controller.resolveBrushesFromTile(*tile, BrushPickMode::House);
    check(houses.size() == 1 && houses.candidates[0].houseId == 10 &&
              houses.candidates[0].displayName == "Oak Villa (#10)",
          "House mode must resolve tile house with formatted name");
    check(modeCoord.selectResolvedBrush(
              houses.candidates[0],
              MapEditor::Core::BrushActivationReason::ContextMenuPick),
          "selectResolvedBrush(House #10) must succeed");
    check(controller.getCurrentBrush() == controller.getHouseBrush() &&
              controller.getHouseBrush()->getHouseId() == 10,
          "Activating House candidate must configure houseId 10");

    const auto spawns =
        controller.resolveBrushesFromTile(*tile, BrushPickMode::Spawn);
    check(spawns.size() == 1 &&
              spawns.candidates[0].brush == controller.getSpawnBrush(),
          "Spawn mode must resolve SpawnBrush");

    const auto creatures =
        controller.resolveBrushesFromTile(*tile, BrushPickMode::Creature);
    check(creatures.size() == 1 && creatures.candidates[0].brush == dragonBrush,
          "Creature mode must resolve exact CreatureBrush");
  }

  std::cout << "[PASS] ContextMenuBrushCandidatesTests\n";
}

} // namespace ContextMenuCandidatesTest
