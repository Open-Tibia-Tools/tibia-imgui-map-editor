#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/DoorBrush.h"
#include "Brushes/Types/EraserBrush.h"
#include "Brushes/Types/FlagBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/HouseBrush.h"
#include "Brushes/Types/HouseExitBrush.h"
#include "Brushes/Types/OptionalBorderBrush.h"
#include "Brushes/Types/PlaceholderBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Brushes/Types/SpawnBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/TownTempleBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Brushes/Types/WallDecorationBrush.h"
#include "Brushes/Types/WaypointBrush.h"
#include "Brushes/Types/ZoneBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Tile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/BrushPreviewFactory.h"
#include "Services/Preview/RawBrushPreviewProvider.h"
#include "Domain/Zones/ZoneToolRegistry.h"
#include "Tests/BrushDrawContractTests.h"
#include "Tests/TestBrushModeHelper.h"
#include "Tests/TestEntry.h"
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace MapEditor;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

void testBrushTraitsAndBoolDrawUndraw() {
  using namespace MapEditor::Brushes;
  using namespace MapEditor::Domain;

  BrushRegistry reg;
  GroundBrush ground("tr_ground", 100, reg);
  ground.addGroundItem(100, 10);
  WallBrush wall("tr_wall", 1000, reg);
  WallDecorationBrush wallDeco("tr_deco", 1100, reg);
  TableBrush table("tr_table", 1200, reg);
  CarpetBrush carpet("tr_carpet", 1300, reg);
  BorderBrush border(1u, reg);
  DoorBrush door("tr_door", 0, DoorType::Normal, reg);
  DoodadBrush doodad("tr_doodad", 1400, reg, false);
  CreatureBrush creature("tr_rat", Outfit{}, false);
  SpawnBrush spawn;
  HouseBrush house;
  HouseExitBrush houseExit;
  WaypointBrush waypoint;
  TownTempleBrush townTemple;
  FlagBrush flag(TileFlag::ProtectionZone, "tr_pz");
  ZoneBrush zone;
  OptionalBorderBrush optBorder;
  optBorder.setBrushRegistry(&reg);
  EraserBrush eraser;
  eraser.setBrushRegistry(&reg);
  RawBrush raw(500);
  PlaceholderBrush placeholder("missing");

  require(ground.getTraits().previewKind == CanvasPreviewKind::Autoborder &&
              ground.getTraits().supportsGeometricDrag &&
              ground.getTraits().canSmear,
          "GroundBrush traits mismatch");
  require(wall.getTraits().previewKind == CanvasPreviewKind::Autoborder &&
              wall.getTraits().actionFamily == BrushActionFamily::WallLike &&
              wall.getTraits().supportsGeometricDrag,
          "WallBrush traits mismatch");
  require(wallDeco.getTraits().previewKind == CanvasPreviewKind::Autoborder &&
              table.getTraits().previewKind == CanvasPreviewKind::Autoborder &&
              carpet.getTraits().previewKind == CanvasPreviewKind::Autoborder &&
              border.getTraits().previewKind == CanvasPreviewKind::Autoborder &&
              optBorder.getTraits().previewKind == CanvasPreviewKind::Autoborder,
          "Autoborder-family brush previewKind traits mismatch");
  require(door.getTraits().previewKind == CanvasPreviewKind::Door &&
              !door.getTraits().canSmear && !door.canSmear(),
          "DoorBrush traits mismatch");
  require(doodad.getTraits().previewKind == CanvasPreviewKind::Doodad &&
              doodad.getTraits().actionFamily == BrushActionFamily::DoodadLike,
          "DoodadBrush traits mismatch");
  require(raw.getTraits().previewKind == CanvasPreviewKind::RawItem &&
              raw.getTraits().singleTileHistory &&
              raw.getTraits().supportsGeometricDrag,
          "RawBrush traits mismatch");
  require(creature.getTraits().previewKind == CanvasPreviewKind::Creature &&
              spawn.getTraits().previewKind == CanvasPreviewKind::Spawn &&
              !spawn.getTraits().canSmear &&
              house.getTraits().previewKind == CanvasPreviewKind::House &&
              house.getTraits().mapScoped &&
              houseExit.getTraits().previewKind == CanvasPreviewKind::HouseExit &&
              houseExit.getTraits().mapScoped &&
              waypoint.getTraits().previewKind == CanvasPreviewKind::Waypoint &&
              waypoint.getTraits().mapScoped &&
              waypoint.getTraits().allowsVoidUndraw &&
              townTemple.getTraits().previewKind == CanvasPreviewKind::TownTemple &&
              townTemple.getTraits().mapScoped &&
              !townTemple.getTraits().canSmear &&
              flag.getTraits().previewKind == CanvasPreviewKind::Flag &&
              zone.getTraits().previewKind == CanvasPreviewKind::Zone &&
              zone.getTraits().mapScoped &&
              eraser.getTraits().previewKind == CanvasPreviewKind::Eraser &&
              placeholder.getTraits().previewKind == CanvasPreviewKind::None,
          "Built-in/entity/placeholder BrushTraits mismatch");

  ChunkedMap map;
  map.createNew(16, 16, 1098);
  auto *tile = map.getOrCreateTile({4, 4, 7});
  tile->emplaceGround(100, nullptr);
  Services::BrushSettingsService drawSettings;
  drawSettings.setAutoCreateSpawn(true);
  DrawContext ctx{};
  ctx.brushSettings = &drawSettings;

  require(raw.draw(map, tile, ctx), "RawBrush::draw must return true on placement");
  require(raw.undraw(map, tile),
          "RawBrush::undraw must return true when removing owned item");
  require(!raw.undraw(map, tile), "RawBrush::undraw must return false on no-op");

  require(flag.draw(map, tile, ctx),
          "FlagBrush::draw must return true when setting flag");
  require(!flag.draw(map, tile, ctx),
          "FlagBrush::draw must return false when flag already set");
  require(!creature.draw(map, tile, ctx),
          "Monster CreatureBrush::draw must return false on PZ tile");
  require(flag.undraw(map, tile),
          "FlagBrush::undraw must return true when clearing flag");
  require(!flag.undraw(map, tile),
          "FlagBrush::undraw must return false when flag absent");

  require(creature.draw(map, tile, ctx),
          "CreatureBrush::draw must return true on valid tile");
  require(creature.undraw(map, tile),
          "CreatureBrush::undraw must return true when removing creature");
  require(!creature.undraw(map, tile),
          "CreatureBrush::undraw must return false when no creature present");
}

void testExtendedBrushBoolDrawUndraw() {
  using namespace MapEditor::Brushes;
  using namespace MapEditor::Domain;

  Services::ClientDataService cd;
  std::vector<ItemType> items;
  auto addType = [&](uint16_t sid, ItemGroup grp, ItemFlag flags = ItemFlag::None) {
    ItemType t{};
    t.server_id = sid;
    t.client_id = sid;
    t.group = grp;
    t.flags = flags;
    items.push_back(std::move(t));
  };
  addType(100, ItemGroup::Ground);
  addType(1000, ItemGroup::None);
  addType(1400, ItemGroup::None);
  addType(1500, ItemGroup::None, ItemFlag::AlwaysOnBottom);
  addType(2100, ItemGroup::Door);
  cd.setItems(std::move(items));

  BrushRegistry reg;
  reg.setClientDataService(&cd);

  auto groundPtr = std::make_unique<GroundBrush>("ext_ground", 100, reg);
  groundPtr->addGroundItem(100, 10);
  auto *ground = groundPtr.get();
  reg.addBrush(std::move(groundPtr));

  auto wallPtr = std::make_unique<WallBrush>("ext_wall", 1000, reg);
  wallPtr->addWallItem(WallAlign::Pole, 1000, 10);
  wallPtr->addWallItem(WallAlign::Horizontal, 1000, 10);
  wallPtr->addDoorItem(
      WallAlign::Pole,
      DoorNode{.type = DoorType::Normal,
               .alignment = WallAlign::Pole,
               .items = {2100},
               .isOpen = false,
               .isLocked = false});
  wallPtr->addDoorItem(
      WallAlign::Horizontal,
      DoorNode{.type = DoorType::Normal,
               .alignment = WallAlign::Horizontal,
               .items = {2100},
               .isOpen = false,
               .isLocked = false});
  auto *wall = wallPtr.get();
  reg.addBrush(std::move(wallPtr));

  BorderBlock bBlock;
  bBlock.addItem(EdgeType::N, 1500, 10);
  bBlock.addItem(EdgeType::Center, 1500, 10);
  reg.registerBorderTemplate(77u, bBlock);
  auto *border = reg.getBorderBrush(77u);
  require(border != nullptr, "registerBorderTemplate must create BorderBrush 77");

  DoorBrush door("ext_door", 2100, DoorType::Normal, reg);

  DoodadBrush doodad("ext_doodad", 1400, reg, false);
  DoodadAlternative alt;
  alt.addSingleItem(SingleItem{.itemId = 1400, .chance = 10});
  doodad.addAlternative(std::move(alt));

  HouseBrush house;
  house.setHouseId(42u);
  WaypointBrush waypoint;
  waypoint.setWaypointName("MarketSquare");

  auto zoneTools = Domain::ZoneToolRegistry::createDefault();
  ZoneBrush zone;
  zone.setZoneToolRegistry(&zoneTools);
  zone.setZoneId(1u, "HuntZone");

  ChunkedMap map;
  map.createNew(16, 16, 1098);
  MapFormatProfile profile;
  profile.zone_system_id = std::string(ZoneSystems::kCanary);
  map.setFormatProfile(profile);
  auto zoneStore = std::make_unique<CanaryZoneStore>();
  zoneStore->addZone(1u, "HuntZone");
  map.setZoneStore(std::move(zoneStore));

  auto *tile = map.getOrCreateTile({6, 6, 7});
  DrawContext ctx{};
  ctx.clientData = &cd;
  ctx.brushRegistry = &reg;

  // GroundBrush draw / undraw (undraw prunes the now-empty tile).
  require(ground->draw(map, tile, ctx), "GroundBrush::draw must return true");
  require(ground->undraw(map, tile), "GroundBrush::undraw must return true");
  require(map.getTile({6, 6, 7}) == nullptr,
          "GroundBrush::undraw must prune now-empty tile");
  tile = map.getOrCreateTile({6, 6, 7});
  require(!ground->undraw(map, tile),
          "GroundBrush::undraw repeat on empty tile must return false");

  // Restore ground for entity/surface brushes
  tile = map.getOrCreateTile({6, 6, 7});
  require(ground->draw(map, tile, ctx), "GroundBrush::draw restore failed");

  // WallBrush + DoorBrush draw / undraw
  require(wall->draw(map, tile, ctx), "WallBrush::draw must return true");
  require(door.draw(map, tile, ctx), "DoorBrush::draw over wall must return true");
  require(door.undraw(map, tile), "DoorBrush::undraw must return true");
  require(!door.undraw(map, tile), "DoorBrush::undraw repeat must return false");
  require(wall->undraw(map, tile), "WallBrush::undraw must return true");
  require(!wall->undraw(map, tile), "WallBrush::undraw repeat must return false");

  // BorderBrush draw / undraw
  require(border->draw(map, tile, ctx), "BorderBrush::draw must return true");
  require(border->undraw(map, tile), "BorderBrush::undraw must return true");
  require(!border->undraw(map, tile), "BorderBrush::undraw repeat must return false");

  // DoodadBrush draw / undraw
  require(doodad.draw(map, tile, ctx), "DoodadBrush::draw must return true");
  require(doodad.undraw(map, tile), "DoodadBrush::undraw must return true");
  require(!doodad.undraw(map, tile), "DoodadBrush::undraw repeat must return false");

  // HouseBrush draw / undraw
  require(house.draw(map, tile, ctx), "HouseBrush::draw must return true");
  require(!house.draw(map, tile, ctx), "HouseBrush::draw repeat must return false");
  require(house.undraw(map, tile), "HouseBrush::undraw must return true");
  require(!house.undraw(map, tile), "HouseBrush::undraw repeat must return false");

  // WaypointBrush draw / undraw
  require(waypoint.draw(map, tile, ctx), "WaypointBrush::draw must return true");
  require(!waypoint.draw(map, tile, ctx), "WaypointBrush::draw repeat must return false");
  require(waypoint.undraw(map, tile), "WaypointBrush::undraw must return true");
  require(!waypoint.undraw(map, tile), "WaypointBrush::undraw repeat must return false");

  // ZoneBrush draw / undraw
  require(zone.draw(map, tile, ctx), "ZoneBrush::draw must return true");
  require(!zone.draw(map, tile, ctx), "ZoneBrush::draw repeat must return false");
  require(zone.undraw(map, tile), "ZoneBrush::undraw must return true");
  require(!zone.undraw(map, tile), "ZoneBrush::undraw repeat must return false");
}

void testTileActionOpsCanActionParity() {
  using namespace MapEditor::Brushes;
  using namespace MapEditor::Domain;

  Services::ClientDataService cd;
  std::vector<ItemType> items;
  auto addType = [&](uint16_t sid, ItemGroup grp, ItemFlag flags = ItemFlag::None,
                     uint16_t rotTo = 0) {
    ItemType t;
    t.server_id = sid;
    t.client_id = sid;
    t.group = grp;
    t.flags = flags;
    t.rotateTo = rotTo;
    items.push_back(std::move(t));
  };
  addType(100, ItemGroup::Ground);
  addType(500, ItemGroup::None);
  addType(1650, ItemGroup::None, ItemFlag::Rotatable, 1651);
  addType(1651, ItemGroup::None, ItemFlag::Rotatable, 1650);
  addType(2001, ItemGroup::None);
  addType(2100, ItemGroup::Door);
  addType(2101, ItemGroup::Door);
  cd.setItems(std::move(items));

  BrushRegistry reg;
  reg.setClientDataService(&cd);
  auto wallPtr = std::make_unique<WallBrush>("act_wall", 2001, reg);
  wallPtr->addWallItem(WallAlign::Horizontal, 2001, 10);
  wallPtr->addDoorItem(
      WallAlign::Horizontal,
      DoorNode{.type = DoorType::Normal,
               .alignment = WallAlign::Horizontal,
               .items = {2100},
               .isOpen = false,
               .isLocked = false});
  wallPtr->addDoorItem(
      WallAlign::Horizontal,
      DoorNode{.type = DoorType::Normal,
               .alignment = WallAlign::Horizontal,
               .items = {2101},
               .isOpen = true,
               .isLocked = false});
  auto *wall = wallPtr.get();
  reg.addBrush(std::move(wallPtr));

  ChunkedMap map;
  map.createNew(16, 16, 1098);
  History::HistoryManager hist;
  Services::BrushSettingsService settings;
  BrushController ctrl;
  ctrl.initialize(&map, &hist, &cd);
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings);

  const Position emptyPos{2, 2, 7};
  require(!ctrl.canRotateItemAt(emptyPos) && !ctrl.rotateItemAt(emptyPos),
          "Empty tile must agree between canRotateItemAt and rotateItemAt");

  const Position mixPos{5, 5, 7};
  auto *mixTile = map.getOrCreateTile(mixPos);
  mixTile->emplaceGround(100, cd.getItemTypeByServerId(100));
  auto chair = std::make_unique<Item>(1650);
  chair->setType(cd.getItemTypeByServerId(1650));
  const Item *chairPtr = chair.get();
  mixTile->addItemDirect(std::move(chair));
  auto rock = std::make_unique<Item>(500);
  rock->setType(cd.getItemTypeByServerId(500));
  const Item *rockPtr = rock.get();
  mixTile->addItemDirect(std::move(rock));
  mixTile->setCreature(std::make_unique<Creature>("Rat", 60, 2, false));

  require(!ctrl.canRotateItemAt(mixPos, rockPtr) &&
              !ctrl.rotateItemAt(mixPos, rockPtr),
          "Non-rotatable preferredItem must fail both canRotateItemAt and rotateItemAt");
  require(ctrl.canRotateItemAt(mixPos, chairPtr) &&
              ctrl.rotateItemAt(mixPos, chairPtr) &&
              mixTile->getItem(0)->getServerId() == 1651,
          "Rotatable preferredItem must agree between canRotateItemAt and rotateItemAt");
  require(ctrl.canRotateItemAt(mixPos, nullptr) &&
              ctrl.rotateItemAt(mixPos, nullptr) &&
              mixTile->getItem(0)->getServerId() == 1650,
          "Null preferredItem on mixed tile must find rotatable chair below rock");
  require(!hist.undo(&map, nullptr).empty() &&
              mixTile->getItem(0)->getServerId() == 1651,
          "Undo rotateItemAt failed");
  require(!hist.redo(&map, nullptr).empty() &&
              mixTile->getItem(0)->getServerId() == 1650,
          "Redo rotateItemAt failed");

  require(ctrl.rotateCreatureAt(mixPos, false) &&
              mixTile->getCreature()->direction == 3,
          "rotateCreatureAt CW from South(2) must face West(3)");
  require(ctrl.rotateCreatureAt(mixPos, true) &&
              mixTile->getCreature()->direction == 2,
          "rotateCreatureAt CCW from West(3) must face South(2)");
  require(!hist.undo(&map, nullptr).empty() &&
              mixTile->getCreature()->direction == 3,
          "Undo rotateCreatureAt failed");
  require(!hist.redo(&map, nullptr).empty() &&
              mixTile->getCreature()->direction == 2,
          "Redo rotateCreatureAt failed");

  const Position doorPos{8, 8, 7};
  auto *doorTile = map.getOrCreateTile(doorPos);
  doorTile->emplaceGround(100, cd.getItemTypeByServerId(100));
  auto doorItem = std::make_unique<Item>(2100);
  doorItem->setType(cd.getItemTypeByServerId(2100));
  doorItem->setOwnerBrushId(reg.getBrushId(wall));
  const Item *doorItemPtr = doorItem.get();
  doorTile->addItemDirect(std::move(doorItem));
  auto rug = std::make_unique<Item>(500);
  rug->setType(cd.getItemTypeByServerId(500));
  const Item *rugPtr = rug.get();
  doorTile->addItemDirect(std::move(rug));

  require(!ctrl.canSwitchDoorAt(doorPos, rugPtr) &&
              !ctrl.switchDoorAt(doorPos, rugPtr) &&
              !ctrl.getDoorOpenStateAt(doorPos, rugPtr).has_value(),
          "Non-door preferredItem must agree across canSwitchDoorAt/getDoorOpenStateAt/switchDoorAt");
  require(ctrl.canSwitchDoorAt(doorPos, doorItemPtr) &&
              ctrl.getDoorOpenStateAt(doorPos, doorItemPtr) ==
                  std::optional<bool>(false) &&
              ctrl.switchDoorAt(doorPos, doorItemPtr) &&
              doorTile->getItem(0)->getServerId() == 2101 &&
              ctrl.getDoorOpenStateAt(doorPos, nullptr) ==
                  std::optional<bool>(true),
          "Door switch must toggle 2100 -> 2101 and update open state");
  require(!hist.undo(&map, nullptr).empty() &&
              doorTile->getItem(0)->getServerId() == 2100,
          "Undo switchDoorAt failed");
  require(!hist.redo(&map, nullptr).empty() &&
              doorTile->getItem(0)->getServerId() == 2101,
          "Redo switchDoorAt failed");
}

void testBrushRegistryOverwriteMonotonicId() {
  using namespace MapEditor::Brushes;

  BrushRegistry reg;
  auto first = std::make_unique<GroundBrush>("grass", 100, reg);
  first->addGroundItem(100, 10);
  const IBrush *firstPtr = first.get();
  reg.addBrush(std::move(first));

  const BrushId id1 = reg.getBrushId(firstPtr);
  require(id1 != InvalidBrushId && reg.getBrushById(id1) == firstPtr,
          "Initial BrushRegistry::addBrush must assign a valid BrushId");

  auto replacement = std::make_unique<GroundBrush>("grass", 101, reg);
  replacement->addGroundItem(101, 10);
  const IBrush *replacementPtr = replacement.get();
  reg.addBrush(std::move(replacement));

  const BrushId id2 = reg.getBrushId(replacementPtr);
  require(id2 != InvalidBrushId && id2 > id1,
          "Overwriting a brush by name must allocate a strictly monotonic new BrushId (never recycle)");
  require(reg.getBrushById(id1) == nullptr,
          "Superseded BrushId must no longer resolve to the replacement brush");
  require(reg.getBrushById(id2) == replacementPtr &&
              reg.getBrush("grass") == replacementPtr,
          "New BrushId and name lookup must resolve to the replacement brush");
}

void testRawBrushPreviewProviderReloadSafety() {
  using namespace MapEditor::Brushes;
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services;

  BrushRegistry reg;
  BrushSettingsService settings;
  settings.setStandardSize(0);

  ChunkedMap map;
  map.createNew(16, 16, 1098);
  const Position pos{5, 5, 7};

  ClientDataService cd;
  ItemDefinition g100{};
  g100.server_id = 100;
  g100.client_id = 100;
  g100.group = ItemGroup::Ground;

  ItemDefinition g101{};
  g101.server_id = 101;
  g101.client_id = 101;
  g101.group = ItemGroup::Ground;
  cd.getMutableItemDefinitionStore().setItems({g100, g101});

  map.getOrCreateTile(pos)->emplaceGround(100, cd.getItemTypeByServerId(100));

  Preview::BrushPreviewFactory previewFactory;
  RawBrush rawBrush(101, cd.getItemTypeByServerId(101));
  auto provider = previewFactory.createProvider(&rawBrush, &settings, &map,
                                                &reg, &cd);
  require(provider != nullptr, "BrushPreviewFactory must create RawBrushPreviewProvider");
  provider->updateCursorPosition(pos);
  provider->prepare();
  const auto &beforeReload = provider->getTiles();
  require(beforeReload.size() == 1 && beforeReload[0].is_erase_preview,
          "Before reload, ground RAW preview over existing ground must set is_erase_preview");

  // Reload ItemDefinitionStore completely (invalidating all prior ItemType pointers),
  // changing item 101 from Ground to a Common item.
  ItemDefinition common101{};
  common101.server_id = 101;
  common101.client_id = 101;
  common101.group = ItemGroup::None;
  cd.getMutableItemDefinitionStore().setItems({g100, common101});
  map.getTile(pos)->getGround()->setType(cd.getItemTypeByServerId(100));

  provider->regenerate();
  const auto &afterReload = provider->getTiles();
  require(afterReload.size() == 1 && !afterReload[0].is_erase_preview &&
              !afterReload[0].items.empty() &&
              afterReload[0].items[0].itemId == 101u,
          "After ClientDataService reload, RawBrushPreviewProvider must resolve live metadata without dangling pointers");

  // Remove item 101 completely from ClientDataService and regenerate safely.
  cd.getMutableItemDefinitionStore().setItems({g100});
  map.getTile(pos)->getGround()->setType(cd.getItemTypeByServerId(100));
  provider->regenerate();
  const auto &afterMissing = provider->getTiles();
  require(afterMissing.size() == 1 && !afterMissing[0].is_erase_preview,
          "Missing item after reload must fall back safely without dereferencing stale ItemType pointers");

  // Offline (clientData == nullptr) uses value-copied fallbackTraits that outlive the source ItemType.
  std::unique_ptr<Preview::IPreviewProvider> offlineProvider;
  {
    ItemDefinition temporaryGround{};
    temporaryGround.server_id = 101;
    temporaryGround.client_id = 101;
    temporaryGround.group = ItemGroup::Ground;
    RawBrush offlineRaw(101, &temporaryGround);
    offlineProvider = previewFactory.createProvider(&offlineRaw, &settings,
                                                    &map, &reg, nullptr);
  } // temporaryGround destroyed here
  require(offlineProvider != nullptr, "Offline RawBrush preview creation failed");
  offlineProvider->updateCursorPosition(pos);
  offlineProvider->prepare();
  const auto &offlineTiles = offlineProvider->getTiles();
  require(offlineTiles.size() == 1 && offlineTiles[0].is_erase_preview,
          "Offline RawBrushPreviewProvider must preserve value-copied traits after source ItemType destruction");
}

void testCancelStrokeAbortsWithoutCommit() {
  using namespace MapEditor::Brushes;
  using namespace MapEditor::Domain;

  Services::ClientDataService cd;
  ItemDefinition ground100{};
  ground100.server_id = 100;
  ground100.client_id = 100;
  ground100.group = ItemGroup::Ground;
  ItemDefinition rock500{};
  rock500.server_id = 500;
  rock500.client_id = 500;
  rock500.group = ItemGroup::None;
  cd.getMutableItemDefinitionStore().setItems({ground100, rock500});

  BrushRegistry reg;
  reg.setClientDataService(&cd);
  auto *rawBrush = reg.getOrCreateRAWBrush(500);
  require(rawBrush != nullptr, "Expected RAW brush 500");

  ChunkedMap map;
  map.createNew(16, 16, 1098);
  const Position p0{4, 4, 7};
  const Position p1{5, 4, 7};
  map.getOrCreateTile(p0)->emplaceGround(100, cd.getItemTypeByServerId(100));
  map.getOrCreateTile(p1)->emplaceGround(100, cd.getItemTypeByServerId(100));

  History::HistoryManager history;
  Services::BrushSettingsService settings;
  settings.setStandardSize(0);
  BrushController ctrl;
  ctrl.initialize(&map, &history, &cd);
  ctrl.setBrushRegistry(&reg);
  ctrl.setBrushSettingsService(&settings);
  ::TestHarness::setTestBrush(ctrl, rawBrush);

  std::vector<Position> mutatedCallbackPositions;
  ctrl.setTilesMutatedCallback(
      [&mutatedCallbackPositions](const std::vector<Position> &positions) {
        mutatedCallbackPositions.insert(mutatedCallbackPositions.end(),
                                        positions.begin(), positions.end());
      });

  // Normal stroke: beginStroke -> continueStroke -> cancelStroke rolls back tiles without committing.
  ctrl.beginStroke(0, false);
  ctrl.continueStroke(p0);
  ctrl.continueStroke(p1);
  require(ctrl.isInStroke(), "Controller must be in stroke before cancelStroke()");
  mutatedCallbackPositions.clear();
  ctrl.cancelStroke();
  require(!ctrl.isInStroke(), "cancelStroke() must end active stroke");
  require(!history.canUndo() && !history.findPendingBeforeBytes(p0).has_value(),
          "cancelStroke() must abort without committing a history entry");
  require(map.getTile(p0)->getItemCount() == 0 &&
              map.getTile(p1)->getItemCount() == 0,
          "cancelStroke() on a normal stroke must roll back painted items");
  require(!mutatedCallbackPositions.empty(),
          "cancelStroke() rollback must notify tiles mutated");

  // Shift geometric drag stroke: beginStroke -> continueStroke -> cancelStroke leaves map untouched.
  ctrl.beginStroke(Modifiers::Shift, false);
  ctrl.continueStroke(p0);
  ctrl.continueStroke(p1);
  ctrl.cancelStroke();
  require(!ctrl.isInStroke() && !history.canUndo() &&
              map.getTile(p0)->getItemCount() == 0 &&
              map.getTile(p1)->getItemCount() == 0,
          "cancelStroke() on geometric drag must abort without mutating tiles or pushing undo");
}

} // namespace

TME_TEST_MAIN(BrushTraitsAndTileActionsTests) {
  try {
    testBrushTraitsAndBoolDrawUndraw();
    testExtendedBrushBoolDrawUndraw();
    BrushDrawContractTests::testRemainingEightBrushBoolDrawUndraw();
    testTileActionOpsCanActionParity();
    testBrushRegistryOverwriteMonotonicId();
    testRawBrushPreviewProviderReloadSafety();
    testCancelStrokeAbortsWithoutCommit();
    std::cout << "BrushTraitsAndTileActionsTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "BrushTraitsAndTileActionsTests FAILED: " << ex.what()
              << "\n";
    return 1;
  }
}
