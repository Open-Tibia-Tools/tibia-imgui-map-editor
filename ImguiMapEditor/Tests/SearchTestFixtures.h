#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Controllers/SearchController.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Outfit.h"
#include "Domain/Position.h"
#include "Domain/Search/SearchSessionState.h"
#include "Domain/Search/SearchTypes.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/Search/ItemCatalogService.h"
#include "Services/Search/MapSearchScanner.h"
#include "Services/Selection/SelectionService.h"

namespace SearchTests {

using MapEditor::Brushes::BrushRegistry;
using MapEditor::Brushes::CarpetBrush;
using MapEditor::Brushes::EdgeType;
using MapEditor::Brushes::TableAlign;
using MapEditor::Brushes::TableBrush;
using MapEditor::Brushes::WallAlign;
using MapEditor::Brushes::WallBrush;
using MapEditor::Controllers::SearchController;
using MapEditor::Controllers::SearchControllerContext;
using MapEditor::Controllers::SearchSessionBinding;
using MapEditor::Domain::ChunkedMap;
using MapEditor::Domain::Creature;
using MapEditor::Domain::Item;
using MapEditor::Domain::ItemFlag;
using MapEditor::Domain::ItemGroup;
using MapEditor::Domain::ItemType;
using MapEditor::Domain::ItemTypeEnum;
using MapEditor::Domain::Outfit;
using MapEditor::Domain::Position;
using MapEditor::Domain::SlotPosition;
using MapEditor::Domain::Spawn;
using MapEditor::Domain::Tile;
using MapEditor::Domain::WeaponType;
using MapEditor::Domain::Search::ContainedItemSummary;
using MapEditor::Domain::Search::GroupKeyKind;
using MapEditor::Domain::Search::SearchResultEntry;
using MapEditor::Domain::Search::SearchResultGroup;
using MapEditor::Domain::Search::SearchResultKind;
using MapEditor::Domain::Search::SearchSessionState;
using MapEditor::Services::ClientDataService;
using MapEditor::Services::Search::MapSearchJobContext;
using MapEditor::Services::Search::MapSearchScanner;
using MapEditor::Services::Selection::SelectionService;

inline void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

inline constexpr uint32_t kGroundId = 100;
inline constexpr uint32_t kBlockingGroundId = 101;
inline constexpr uint32_t kPlainItemId = 200;
inline constexpr uint32_t kPickupItemId = 201;
inline constexpr uint32_t kPickupGroundId = 202;
inline constexpr uint32_t kWallId = 1025;
inline constexpr uint32_t kDoorId = 1209;
inline constexpr uint32_t kBarrierRockId = 1304;
inline constexpr uint32_t kFloorChangeId = 1385;
inline constexpr uint32_t kTeleportId = 1387;
inline constexpr uint32_t kTrimCorniceId = 1500;
inline constexpr uint32_t kBottomClipId = 1501;
inline constexpr uint32_t kStaticDecorId = 1502;
inline constexpr uint32_t kTableId = 1614;
inline constexpr uint32_t kCarpetId = 1793;
inline constexpr uint32_t kBagId = 1987;
inline constexpr uint32_t kBackpackId = 1988;
inline constexpr uint32_t kStackCoinId = 2160;
inline constexpr uint32_t kChargeRuneId = 2268;
inline constexpr uint32_t kExtraChargeId = 2269;
inline constexpr uint32_t kDepotId = 2589;
inline constexpr uint32_t kWriteableId = 2597;
inline constexpr uint32_t kBorderItemId = 4542;

struct ItemSpec {
  uint32_t server_id = 0;
  uint32_t client_id = 0;
  std::string name;
  ItemGroup group = ItemGroup::None;
  ItemTypeEnum item_type = ItemTypeEnum::None;
  ItemFlag flags = ItemFlag::None;
  WeaponType weapon_type = WeaponType::None;
  SlotPosition slot_position = SlotPosition::None;
  int8_t top_order = 0;
  uint16_t speed = 0;
  uint16_t elevation = 0;
  uint8_t light_level = 0;
  uint8_t light_color = 0;
  uint8_t frames = 1;
  bool floor_change = false;
  uint32_t charges = 0;
  bool extra_chargeable = false;
  int16_t armor = 0;
  uint16_t rotate_to = 0;
};

[[nodiscard]] inline ItemType makeItemType(const ItemSpec &s) {
  ItemType t;
  t.server_id = s.server_id;
  t.client_id = s.client_id != 0 ? s.client_id : s.server_id;
  t.name = s.name;
  t.group = s.group;
  t.item_type = s.item_type;
  t.flags = s.flags;
  t.weapon_type = s.weapon_type;
  t.slot_position = s.slot_position;
  t.always_on_top_order = s.top_order;
  t.speed = s.speed;
  t.elevation = s.elevation;
  t.light_level = s.light_level;
  t.light_color = s.light_color;
  t.frames = s.frames;
  t.floor_change = s.floor_change;
  t.charges = s.charges;
  t.extra_chargeable = s.extra_chargeable;
  t.armor = s.armor;
  t.rotateTo = s.rotate_to;
  return t;
}

inline void populateMapTestClientData(ClientDataService &data,
                                      BrushRegistry *brushes = nullptr) {
  auto &items = data.getItemTypes();
  items.clear();
  const auto add = [&](const ItemSpec &s) { items.push_back(makeItemType(s)); };
  const ItemFlag kPickMove = ItemFlag::Pickupable | ItemFlag::Moveable;

  add({.server_id = kGroundId, .name = "grass", .group = ItemGroup::Ground, .speed = 100});
  add({.server_id = kBlockingGroundId, .name = "void water", .group = ItemGroup::Ground,
       .flags = ItemFlag::Unpassable});
  add({.server_id = kPlainItemId, .name = "stone pillar", .flags = ItemFlag::Unpassable});
  add({.server_id = kPickupItemId, .name = "brass key", .item_type = ItemTypeEnum::Key,
       .flags = kPickMove});
  add({.server_id = kPickupGroundId, .name = "loose turf", .group = ItemGroup::Ground,
       .flags = kPickMove});
  add({.server_id = kWallId, .name = "stone wall",
       .flags = ItemFlag::Unpassable | ItemFlag::BlockMissiles, .top_order = 2});
  add({.server_id = kDoorId, .name = "wooden door", .group = ItemGroup::Door,
       .item_type = ItemTypeEnum::Door, .flags = ItemFlag::Unpassable});
  add({.server_id = kBarrierRockId, .name = "mountain rock",
       .flags = ItemFlag::Unpassable | ItemFlag::BlockMissiles, .top_order = 0});
  add({.server_id = kFloorChangeId, .name = "stone stairs", .floor_change = true});
  add({.server_id = kTeleportId, .name = "magic forcefield",
       .group = ItemGroup::Teleport, .item_type = ItemTypeEnum::Teleport});
  add({.server_id = kTrimCorniceId, .name = "roof cornice", .flags = ItemFlag::Unpassable});
  add({.server_id = kBottomClipId, .name = "flat floor tile clip",
       .flags = ItemFlag::AlwaysOnBottom, .top_order = 1});
  add({.server_id = kStaticDecorId, .name = "static statue base"});
  add({.server_id = kTableId, .name = "wooden table", .flags = ItemFlag::Unpassable});
  add({.server_id = kCarpetId, .name = "red carpet",
       .flags = ItemFlag::AlwaysOnBottom, .top_order = 1});
  add({.server_id = kBagId, .name = "leather bag", .group = ItemGroup::Container,
       .item_type = ItemTypeEnum::Container, .flags = kPickMove});
  add({.server_id = kBackpackId, .name = "red backpack", .group = ItemGroup::Container,
       .item_type = ItemTypeEnum::Container, .flags = kPickMove});
  add({.server_id = kStackCoinId, .client_id = 3043, .name = "crystal coin",
       .flags = ItemFlag::Stackable | kPickMove});
  add({.server_id = kChargeRuneId, .name = "sudden death rune",
       .item_type = ItemTypeEnum::Rune,
       .flags = ItemFlag::ClientCharges | kPickMove, .charges = 3});
  add({.server_id = kExtraChargeId, .name = "might ring", .flags = kPickMove,
       .extra_chargeable = true});
  add({.server_id = kDepotId, .name = "depot chest", .group = ItemGroup::Container,
       .item_type = ItemTypeEnum::Depot, .flags = ItemFlag::Unpassable});
  add({.server_id = kWriteableId, .name = "letter", .group = ItemGroup::Writeable,
       .flags = ItemFlag::CanWriteText | ItemFlag::CanReadText | kPickMove});
  add({.server_id = kBorderItemId, .name = "grass border",
       .flags = ItemFlag::AlwaysOnBottom, .top_order = 1});

  data.rebuildItemIndexes();
  data.addMissingCreatureType("Demon", false)->outfit.lookType = 35;
  data.addMissingCreatureType("The Oracle", true)->outfit.lookType = 1448;

  if (brushes != nullptr) {
    brushes->clear();
    auto wall = std::make_unique<WallBrush>("Stone Wall", kWallId, *brushes);
    wall->addWallItem(WallAlign::Horizontal, static_cast<uint16_t>(kWallId), 10);
    brushes->addBrush(std::move(wall));

    auto carpet = std::make_unique<CarpetBrush>("Red Carpet", kCarpetId, *brushes);
    carpet->addAlignedItem(EdgeType::Center, static_cast<uint16_t>(kCarpetId), 10);
    brushes->addBrush(std::move(carpet));

    auto table = std::make_unique<TableBrush>("Wooden Table", kTableId, *brushes);
    table->addAlignedItem(TableAlign::Alone, static_cast<uint16_t>(kTableId), 10);
    brushes->addBrush(std::move(table));

    brushes->registerBorderItemMetadata(
        static_cast<uint16_t>(kBorderItemId),
        BrushRegistry::BorderItemMetadata{.alignment = EdgeType::N,
                                          .primaryTemplateId = 1});
  }
}

[[nodiscard]] inline std::unique_ptr<Item>
makeTypedItem(const ClientDataService &data, uint32_t server_id, uint16_t count = 1) {
  auto item = std::make_unique<Item>(server_id, count);
  if (const ItemType *type = data.getItemTypeByServerId(server_id)) {
    item->setType(type);
    item->setClientId(type->client_id);
  }
  return item;
}

inline Item *setTileGround(ChunkedMap &map, const ClientDataService &data,
                           const Position &pos, uint32_t ground_id = kGroundId) {
  Tile *tile = map.getOrCreateTile(pos);
  tile->setGround(makeTypedItem(data, ground_id));
  return tile->getGround();
}

inline Item *addTileItem(ChunkedMap &map, const ClientDataService &data,
                         const Position &pos, uint32_t server_id,
                         uint16_t count = 1) {
  Tile *tile = map.getOrCreateTile(pos);
  auto item = makeTypedItem(data, server_id, count);
  Item *raw = item.get();
  tile->addItemDirect(std::move(item));
  return raw;
}

inline Creature *setTileCreature(ChunkedMap &map, const Position &pos,
                                 std::string name, bool is_npc,
                                 int32_t spawn_time = 60, int32_t dir = 2,
                                 Outfit outfit = {}) {
  Tile *tile = map.getOrCreateTile(pos);
  auto cr = std::make_unique<Creature>(std::move(name), spawn_time, dir, is_npc);
  cr->outfit = outfit;
  Creature *raw = cr.get();
  tile->setCreature(std::move(cr));
  return raw;
}

inline Spawn *setTileSpawn(ChunkedMap &map, const Position &pos, int32_t radius = 2) {
  Tile *tile = map.getOrCreateTile(pos);
  auto sp = std::make_unique<Spawn>(pos, radius);
  Spawn *raw = sp.get();
  tile->setSpawn(std::move(sp));
  return raw;
}

struct ScanOutput {
  std::vector<SearchResultGroup> groups;
  size_t total_matches = 0;
};

[[nodiscard]] inline ScanOutput runFullScan(const MapSearchJobContext &ctx) {
  MapSearchScanner scanner;
  scanner.start(ctx);
  while (!scanner.step(std::chrono::seconds(5))) {
  }
  require(scanner.isFinished() && !scanner.getProgress().active,
          "scanner must be finished and inactive after full scan");
  ScanOutput out;
  scanner.takeResults(out.groups, out.total_matches);
  return out;
}

[[nodiscard]] inline ScanOutput
scanCat(const ChunkedMap &map, const ClientDataService &data,
        MapEditor::Domain::Search::SearchCategory cat,
        const SelectionService *sel = nullptr,
        const BrushRegistry *brushes = nullptr) {
  return runFullScan({
      .map = &map,
      .client_data = &data,
      .selection = sel,
      .brush_registry = brushes,
      .query = {.scope = sel ? MapEditor::Domain::Search::SearchScope::Selection
                             : MapEditor::Domain::Search::SearchScope::Map,
                .categories = cat},
  });
}

[[nodiscard]] inline ScanOutput
scanItem(const ChunkedMap &map, const ClientDataService &data,
         uint32_t item_id, const SelectionService *sel = nullptr) {
  return runFullScan({
      .map = &map,
      .client_data = &data,
      .selection = sel,
      .query = {.scope = sel ? MapEditor::Domain::Search::SearchScope::Selection
                             : MapEditor::Domain::Search::SearchScope::Map,
                .categories = MapEditor::Domain::Search::SearchCategory::ItemId,
                .target_item_ids = {item_id}},
  });
}

[[nodiscard]] inline std::vector<uint32_t>
queryCatalogIds(MapEditor::Services::Search::ItemCatalogService &catalog,
                const ClientDataService &data,
                const MapEditor::Domain::Search::FindItemQuery &q,
                std::vector<size_t> &idx) {
  catalog.query(data, q, idx);
  std::vector<uint32_t> ids;
  ids.reserve(idx.size());
  for (size_t i : idx) ids.push_back(catalog.entries()[i].server_id);
  return ids;
}

[[nodiscard]] inline bool containsId(const std::vector<uint32_t> &ids,
                                     uint32_t id) {
  return std::ranges::find(ids, id) != ids.end();
}

[[nodiscard]] inline const SearchResultGroup *
findGroupByItemId(const ScanOutput &out, uint32_t item_id) {
  for (const auto &g : out.groups) {
    if (g.key_kind == GroupKeyKind::ServerItemId && g.item_id == item_id) return &g;
  }
  return nullptr;
}

[[nodiscard]] inline const SearchResultGroup *
findGroupByTitle(const ScanOutput &out, std::string_view title) {
  for (const auto &g : out.groups) {
    if (g.title == title) return &g;
  }
  return nullptr;
}

[[nodiscard]] inline const SearchResultEntry *
findEntryAt(const ScanOutput &out, const Position &pos,
            std::optional<uint32_t> item_id = std::nullopt) {
  for (const auto &g : out.groups) {
    for (const auto &e : g.entries) {
      if (e.position == pos && (!item_id.has_value() || e.item_id == *item_id)) {
        return &e;
      }
    }
  }
  return nullptr;
}

[[nodiscard]] inline size_t countEntriesAt(const ScanOutput &out,
                                           const Position &pos) {
  size_t n = 0;
  for (const auto &g : out.groups) {
    for (const auto &e : g.entries) {
      if (e.position == pos) ++n;
    }
  }
  return n;
}

struct MissingGroundFixture {
  ChunkedMap map;
  Position p_func_spawn{10, 10, 7};
  Position p_func_creature{15, 10, 7};
  Position p_func_temple{20, 10, 7};
  Position p_carpet{25, 10, 7};
  Position p_bclip{30, 10, 7};
  Position p_void{40, 10, 7};
  Position p_int_wall{55, 10, 7};
  Position p_pocket{65, 10, 7};
  Position p_surr{75, 10, 7};
  Position p_border{80, 10, 7};
  Position p_ext_trim{85, 10, 7};
  Position p_ext_seam{95, 10, 7};
  Position p_oob{130, 10, 7};
};

[[nodiscard]] inline MissingGroundFixture
buildMissingGroundFixture(const ClientDataService &data) {
  MissingGroundFixture f;
  f.map.createNew(128, 128, 1098);
  auto floorNS = [&](const Position &c) {
    setTileGround(f.map, data, {c.x, c.y - 1, c.z});
    setTileGround(f.map, data, {c.x, c.y + 1, c.z});
  };

  floorNS(f.p_func_spawn);
  setTileSpawn(f.map, f.p_func_spawn, 2);

  floorNS(f.p_func_creature);
  setTileCreature(f.map, f.p_func_creature, "Demon", false);

  floorNS(f.p_func_temple);
  f.map.addTown(1, "Thais", f.p_func_temple);
  addTileItem(f.map, data, f.p_func_temple, kStaticDecorId);

  floorNS(f.p_carpet);
  addTileItem(f.map, data, f.p_carpet, kCarpetId);

  floorNS(f.p_bclip);
  addTileItem(f.map, data, f.p_bclip, kBottomClipId);

  // p_void stays unallocated (nullptr); 3 adjacent barriers all probe it via (-1,0)/(0,-1)/(-1,-1)
  setTileGround(f.map, data, {40, 9, 7});
  setTileGround(f.map, data, {39, 10, 7});
  for (const Position &b : {Position{41, 10, 7}, Position{40, 11, 7}, Position{41, 11, 7}}) {
    setTileGround(f.map, data, b);
    addTileItem(f.map, data, b, kWallId);
  }

  floorNS(f.p_int_wall);
  addTileItem(f.map, data, f.p_int_wall, kWallId);

  addTileItem(f.map, data, f.p_pocket, kWallId);
  for (const Position &n : {Position{65, 9, 7}, Position{66, 10, 7},
                            Position{65, 11, 7}, Position{64, 10, 7}}) {
    setTileGround(f.map, data, n, kBlockingGroundId);
  }

  floorNS(f.p_surr);
  addTileItem(f.map, data, f.p_surr, kBarrierRockId);

  // False-positive suppressions: registered border, exterior trim, exterior wall seam, OOB
  floorNS(f.p_border);
  addTileItem(f.map, data, f.p_border, kBorderItemId);

  setTileGround(f.map, data, {85, 9, 7});
  setTileGround(f.map, data, {84, 10, 7});
  addTileItem(f.map, data, f.p_ext_trim, kTrimCorniceId);

  setTileGround(f.map, data, {95, 9, 7});
  for (const Position &w : {f.p_ext_seam, Position{94, 10, 7},
                            Position{96, 10, 7}, Position{95, 11, 7}}) {
    addTileItem(f.map, data, w, kWallId);
  }

  setTileGround(f.map, data, {0, 0, 7});
  addTileItem(f.map, data, {0, 0, 7}, kWallId);
  floorNS(f.p_oob);
  addTileItem(f.map, data, f.p_oob, kWallId);
  return f;
}

inline void populateCatalogFixture(ClientDataService &data) {
  auto &items = data.getItemTypes();
  items.clear();
  const auto add = [&](const ItemSpec &s) { items.push_back(makeItemType(s)); };
  const ItemFlag kPickMove = ItemFlag::Pickupable | ItemFlag::Moveable;

  // Excluded: server_id < 100, Deprecated; ItemGroup::Charges (101) is valid (TFS 8.0 runes)
  add({.server_id = 99, .name = "internal meta"});
  add({.server_id = 100, .name = "deprecated junk", .group = ItemGroup::Deprecated});
  add({.server_id = 101, .name = "tfs80 sd rune", .group = ItemGroup::Charges});

  // 14 item OR types (+ creatures below) & all 22 AND properties
  add({.server_id = 200, .name = "city depot", .group = ItemGroup::Container,
       .item_type = ItemTypeEnum::Depot, .flags = ItemFlag::Unpassable});
  add({.server_id = 201, .name = "red mailbox", .item_type = ItemTypeEnum::Mailbox,
       .flags = ItemFlag::Unpassable});
  add({.server_id = 202, .name = "dustbin", .item_type = ItemTypeEnum::TrashHolder,
       .flags = ItemFlag::Unpassable});
  add({.server_id = 203, .name = "green backpack", .group = ItemGroup::Container,
       .item_type = ItemTypeEnum::Container, .flags = kPickMove});
  add({.server_id = 204, .name = "oak door", .group = ItemGroup::Door,
       .item_type = ItemTypeEnum::Door,
       .flags = ItemFlag::Unpassable | ItemFlag::BlockMissiles});
  add({.server_id = 205, .name = "fire field", .group = ItemGroup::MagicField,
       .item_type = ItemTypeEnum::MagicField,
       .flags = ItemFlag::BlockPathfinder | ItemFlag::Animation,
       .light_level = 5, .light_color = 206});
  add({.server_id = 206, .name = "portal", .group = ItemGroup::Teleport,
       .item_type = ItemTypeEnum::Teleport, .frames = 3});
  add({.server_id = 207, .name = "straw bed", .item_type = ItemTypeEnum::Bed,
       .flags = ItemFlag::Unpassable | ItemFlag::HasElevation});
  add({.server_id = 208, .name = "silver key", .group = ItemGroup::Key,
       .item_type = ItemTypeEnum::Key, .flags = kPickMove | ItemFlag::Useable});
  add({.server_id = 209, .name = "hero podium", .group = ItemGroup::Podium,
       .item_type = ItemTypeEnum::Podium, .flags = ItemFlag::Rotatable, .rotate_to = 0});
  add({.server_id = 210, .name = "2handed sword", .group = ItemGroup::Weapon,
       .flags = kPickMove | ItemFlag::ForceUse,
       .weapon_type = WeaponType::Sword, .slot_position = SlotPosition::TwoHand});
  add({.server_id = 211, .name = "crystal arrow", .group = ItemGroup::Ammunition,
       .flags = kPickMove | ItemFlag::Stackable,
       .weapon_type = WeaponType::Ammo, .slot_position = SlotPosition::Ammo});
  add({.server_id = 212, .name = "magic plate armor", .group = ItemGroup::Armor,
       .flags = kPickMove | ItemFlag::Decays,
       .slot_position = SlotPosition::Armor, .armor = 17});
  add({.server_id = 213, .name = "ultimate healing rune",
       .item_type = ItemTypeEnum::Rune,
       .flags = kPickMove | ItemFlag::ClientCharges, .charges = 1});
  add({.server_id = 300, .name = "torch trinket",
       .flags = kPickMove | ItemFlag::IgnoreLook,
       .slot_position = SlotPosition::Ammo, .elevation = 8, .charges = 5});
  add({.server_id = 301, .name = "ancient scroll", .group = ItemGroup::Writeable,
       .flags = ItemFlag::CanReadText | ItemFlag::CanWriteText |
                ItemFlag::AllowDistRead | ItemFlag::IsHangable |
                ItemFlag::FullTile | ItemFlag::Moveable,
       .top_order = 3, .speed = 120, .floor_change = true, .extra_chargeable = true});

  // Numeric SID/CID & wildcard relevance items
  add({.server_id = 2160, .client_id = 3043, .name = "crystal coin",
       .flags = kPickMove | ItemFlag::Stackable});
  add({.server_id = 21600, .client_id = 21600, .name = "crystal coin replica",
       .flags = kPickMove});
  add({.server_id = 2200, .client_id = 2160, .name = "sword", .flags = kPickMove});
  add({.server_id = 2201, .name = "swordfish", .flags = kPickMove});
  add({.server_id = 2202, .name = "broadsword", .flags = kPickMove});
  add({.server_id = 2203, .name = "greatswordblade", .flags = kPickMove});
  add({.server_id = 2204, .name = "iron sword", .flags = kPickMove});

  data.rebuildItemIndexes();
  data.addMissingCreatureType("Dragon", false)->outfit.lookType = 34;
  data.addMissingCreatureType("Sam", true)->outfit.lookType = 131;
}

[[nodiscard]] inline SearchSessionState buildProjectorSampleState() {
  SearchSessionState state;
  {
    SearchResultGroup g;
    g.item_id = 400;
    g.title = "charlie";
    SearchResultEntry e;
    e.position = {100, 200, 7};
    e.kind = SearchResultKind::Container;
    e.item_id = 400;
    e.unique_id = 5555;
    e.action_id = 6666;
    e.container_items.push_back(ContainedItemSummary{
        .item_id = kStackCoinId, .count = 50, .is_stackable = true});
    g.entries.push_back(std::move(e));
    state.groups.push_back(std::move(g));
  }
  {
    SearchResultGroup g;
    g.item_id = 200;
    g.title = "Beta";
    g.expanded = true;
    for (int i = 0; i < 101; ++i) {
      SearchResultEntry e;
      e.position = {10 + i, 20, 7};
      e.kind = SearchResultKind::GenericItem;
      e.item_id = 200;
      if (i == 77) e.unique_id = 9988;
      g.entries.push_back(std::move(e));
    }
    state.groups.push_back(std::move(g));
  }
  {
    SearchResultGroup g;
    g.item_id = 300;
    g.title = "alpha";
    SearchResultEntry e;
    e.position = {50, 60, 6};
    e.kind = SearchResultKind::GenericItem;
    e.item_id = 300;
    g.entries.push_back(std::move(e));
    state.groups.push_back(std::move(g));
  }
  state.total_matches = 103;
  ++state.results_version;
  return state;
}

struct MockSession {
  ChunkedMap map;
  SearchSessionState search_state;
  SelectionService selection;
  uint64_t mutation_epoch = 1;
};

struct MockSearchHost {
  std::unordered_map<SearchController::SessionID, std::unique_ptr<MockSession>> sessions;
  std::vector<std::pair<SearchController::SessionID, size_t>> completed;

  void addSession(SearchController::SessionID sid, const ClientDataService &data,
                  uint16_t base_uid) {
    auto s = std::make_unique<MockSession>();
    s->map.createNew(256, 256, 1098);
    for (int c = 0; c < 3; ++c) {
      const Position p{c * 32 + 1, 1, 7};
      setTileGround(s->map, data, p);
      addTileItem(s->map, data, p, kPlainItemId)
          ->setUniqueId(static_cast<uint16_t>(base_uid + c));
    }
    sessions[sid] = std::move(s);
  }

  [[nodiscard]] std::unique_ptr<SearchController>
  createController(const ClientDataService &data) {
    auto controller = std::make_unique<SearchController>(SearchControllerContext{
        .session_resolver =
            [this](SearchController::SessionID sid) -> SearchSessionBinding {
          if (auto it = sessions.find(sid); it != sessions.end()) {
            return SearchSessionBinding{
                .map = &it->second->map,
                .search_state = &it->second->search_state,
                .selection = &it->second->selection,
                .mutation_epoch = it->second->mutation_epoch,
            };
          }
          return {};
        },
        .client_data = &data,
    });
    controller->setOnSearchCompleted(
        [this](SearchController::SessionID sid, size_t matches) {
          completed.emplace_back(sid, matches);
        });
    return controller;
  }
};

} // namespace SearchTests
