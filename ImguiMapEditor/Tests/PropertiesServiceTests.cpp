#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/WallNode.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/WallBrush.h"
#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/ItemFactory.h"
#include "Services/Properties/ContainerEditSession.h"
#include "Services/Properties/MapPropertyService.h"
#include "Services/Properties/PropertyApplier.h"
#include "Services/Properties/PropertyCapabilityResolver.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/PropertyTargetResolver.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/Properties/PropertyUniquenessIndex.h"
#include "Services/Properties/PropertyValidator.h"
#include "Services/Selection/SelectionService.h"
#include "Services/ViewSettings.h"
#include "Tests/PropertiesServicePolishTests.h"
#include "Utils/PositionParser.h"
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Services;
using namespace MapEditor::Services::Properties;
using namespace MapEditor::Services::Selection;

void require(bool cond, std::string_view msg) {
  if (!cond) throw std::runtime_error(std::string(msg));
}

class MockDocumentSession final : public Core::IMapDocumentView,
                                  public Core::ISessionHistoryView {
public:
  explicit MockDocumentSession(ChunkedMap &map, ClientDataService *client = nullptr)
      : map_(map), client_(client) {}

  ChunkedMap *getMap() override { return &map_; }
  const ChunkedMap *getMap() const override { return &map_; }
  ClientDataService *getClientData() const override { return client_; }
  const ViewSettings *getViewSettings() const noexcept override { return nullptr; }
  Brushes::BrushSystem *getBrushSystem() const noexcept override { return nullptr; }
  void setModified(bool m) override { modified_ = m; }
  uint64_t getMapMutationEpoch() const noexcept override { return epoch_; }
  void notifyTilesMutated(std::span<const Position> positions) override {
    ++notify_calls_;
    ++epoch_;
    last_mutated_.assign(positions.begin(), positions.end());
  }

  SelectionService &getSelectionService() override { return selection_; }
  const SelectionService &getSelectionService() const override { return selection_; }
  void clearSelection() override { selection_.clear(); }
  void deleteSelection() override {}
  bool canUndo() const override { return history_.canUndo(); }
  bool canRedo() const override { return history_.canRedo(); }
  std::string undo() override {
    return history_.undo(&map_, client_ ? &client_->getItemDefinitionStore() : nullptr, &selection_);
  }
  std::string redo() override {
    return history_.redo(&map_, client_ ? &client_->getItemDefinitionStore() : nullptr, &selection_);
  }
  History::HistoryManager &getHistoryManager() override { return history_; }

  bool isModified() const noexcept { return modified_; }
  size_t notifyCalls() const noexcept { return notify_calls_; }
  const std::vector<Position> &lastMutated() const noexcept { return last_mutated_; }

private:
  ChunkedMap &map_;
  ClientDataService *client_ = nullptr;
  SelectionService selection_;
  History::HistoryManager history_;
  bool modified_ = false;
  uint64_t epoch_ = 1;
  size_t notify_calls_ = 0;
  std::vector<Position> last_mutated_;
};

struct TestCatalog {
  ItemDefinitionStore store;

  TestCatalog() {
    std::vector<ItemType> items;
    auto reg = [&](uint16_t sid, const char *name, auto &&cfg) {
      ItemType t;
      t.server_id = sid;
      t.name = name;
      cfg(t);
      items.push_back(std::move(t));
    };

    reg(100, "grass", [](ItemType &t) { t.group = ItemGroup::Ground; });
    reg(101, "grass border", [](ItemType &t) {
      t.flags = ItemFlag::AlwaysOnBottom;
      t.always_on_top_order = 1;
    });
    reg(102, "blocking rock", [](ItemType &t) { t.flags = ItemFlag::Unpassable; });
    reg(103, "arch top", [](ItemType &t) { t.flags = ItemFlag::OnTop; });
    reg(200, "gold coin", [](ItemType &t) { t.flags = ItemFlag::Stackable | ItemFlag::Pickupable; });
    reg(201, "sd rune", [](ItemType &t) {
      t.flags = ItemFlag::ClientCharges | ItemFlag::Pickupable;
      t.charges = 3;
    });
    reg(202, "exercise wand", [](ItemType &t) {
      t.flags = ItemFlag::ClientCharges | ItemFlag::Pickupable;
      t.extra_chargeable = true;
    });
    reg(203, "splash", [](ItemType &t) {
      t.group = ItemGroup::Splash;
      t.flags = ItemFlag::Stackable;
    });
    reg(204, "vial", [](ItemType &t) { t.group = ItemGroup::Fluid; t.flags = ItemFlag::Pickupable; });
    reg(300, "depot chest", [](ItemType &t) {
      t.item_type = ItemTypeEnum::Depot;
      t.volume = 30;
    });
    reg(301, "backpack", [](ItemType &t) {
      t.item_type = ItemTypeEnum::Container;
      t.flags = ItemFlag::Pickupable;
      t.volume = 4;
    });
    reg(302, "small bag", [](ItemType &t) {
      t.item_type = ItemTypeEnum::Container;
      t.flags = ItemFlag::Pickupable;
      t.volume = 2;
    });
    reg(400, "book", [](ItemType &t) {
      t.flags = ItemFlag::CanReadText | ItemFlag::CanWriteText | ItemFlag::Pickupable;
      t.maxTextLen = 10;
    });
    reg(500, "magic forcefield", [](ItemType &t) { t.item_type = ItemTypeEnum::Teleport; });
    reg(600, "podium", [](ItemType &t) { t.item_type = ItemTypeEnum::Podium; });
    reg(700, "soulcutter", [](ItemType &t) {
      t.weapon_type = WeaponType::Sword;
      t.flags = ItemFlag::Pickupable;
      t.classification = 4;
    });
    reg(800, "wooden door", [](ItemType &t) { t.item_type = ItemTypeEnum::Door; });
    reg(801, "open wooden door", [](ItemType &t) { t.item_type = ItemTypeEnum::Door; });
    reg(802, "archway", [](ItemType &t) { t.item_type = ItemTypeEnum::Door; });
    reg(803, "window", [](ItemType &t) { t.item_type = ItemTypeEnum::Door; });
    reg(804, "hatch window", [](ItemType &t) { t.item_type = ItemTypeEnum::Door; });
    reg(900, "chair n", [](ItemType &t) { t.flags = ItemFlag::Rotatable; t.rotateTo = 901; });
    reg(901, "chair e", [](ItemType &t) { t.flags = ItemFlag::Rotatable; t.rotateTo = 902; });
    reg(902, "chair s", [](ItemType &t) { t.flags = ItemFlag::Rotatable; t.rotateTo = 900; });
    store.setItems(std::move(items));
  }

  std::unique_ptr<Item> makeItem(uint16_t sid) const {
    return ItemFactory::create(sid, store.getItemTypeByServerId(sid));
  }
};

void testPositionParser() {
  using Utils::parsePositionString;
  const Position expected{100, 200, 7};

  require(parsePositionString("{x = 100, y = 200, z = 7}") == expected, "Lua table");
  require(parsePositionString("{z=7, y=200, x=100}") == expected, "Lua reordered");
  require(parsePositionString(R"({"x": 100, "y": 200, "z": 7})") == expected, "JSON");
  require(parsePositionString("100, 200, 7") == expected, "CSV");
  require(parsePositionString("100;200;7") == expected, "Semicolon");
  require(parsePositionString("100/200/7") == expected, "Slash");
  require(parsePositionString("(100, 200, 7)") == expected, "Parens tuple");
  require(parsePositionString("[100, 200, 7]") == expected, "Brackets tuple");
  require(parsePositionString("Position(100, 200, 7)") == expected, "Position()");
  require(parsePositionString("position(100,200,7)") == expected, "lowercase position()");
  require(parsePositionString("100 200 7") == expected, "Space-separated");
  require(parsePositionString("{fromPos = {x=100, y=200, z=7}, toPos = {x=120, y=220, z=7}}") == expected,
          "Keyed Lua range table");
  require(parsePositionString("{{100, 200, 7}, {120, 220, 7}}") == expected, "Positional range table");
  require(parsePositionString("100, 200, 7 - 120, 220, 7") == expected, "Dash range");

  require(!parsePositionString("").has_value(), "empty");
  require(!parsePositionString("-1, 200, 7").has_value(), "negative x");
  require(!parsePositionString("100, 200, 16").has_value(), "z > 15");
  require(!parsePositionString("100, 200").has_value(), "only 2 numbers");
  require(!parsePositionString("100, 200, 7, 8").has_value(), "4 numbers");
  require(!parsePositionString("100 200 7 garbage").has_value(), "trailing garbage");
  require(!parsePositionString("max_x = 100, y = 200, z = 7").has_value(), "ident prefix");
  require(!parsePositionString("100, 200, 7", {.max_width = 100, .max_height = 300}).has_value(),
          "x == max_width OOB");
  require(parsePositionString("99, 200, 7", {.max_width = 100, .max_height = 300}) == Position{99, 200, 7},
          "x < max_width in bounds");
}

void testTargetResolver(const TestCatalog &cat) {
  ChunkedMap map;
  map.createNew(64, 64, 1340);
  SelectionService sel;
  const Position p1{10, 10, 7}, p2{12, 10, 7};

  Tile *t1 = map.getOrCreateTile(p1);
  t1->setGround(cat.makeItem(100));
  t1->addItem(cat.makeItem(101)); // border
  t1->addItem(cat.makeItem(200)); // coin
  t1->addItem(cat.makeItem(103)); // OnTop
  t1->setCreature(std::make_unique<Creature>("Dragon", 60, 2, false));
  t1->setSpawn(std::make_unique<Spawn>(p1, 3));

  Tile *t2 = map.getOrCreateTile(p2);
  t2->setGround(cat.makeItem(100));
  t2->addItem(cat.makeItem(101));

  // Fallback priority: Spawn -> Creature -> OnTop -> Ground
  require(PropertyTargetResolver::resolveForTileOpen(
              map, nullptr, p1, {.show_spawns = true, .show_creatures = true, .item_store = &cat.store})
                  .kind == PropertyTargetKind::Spawn,
          "fallback picks visible spawn");
  require(PropertyTargetResolver::resolveForTileOpen(
              map, nullptr, p1, {.show_spawns = false, .show_creatures = true, .item_store = &cat.store})
                  .kind == PropertyTargetKind::Creature,
          "fallback picks visible creature");
  const auto top_tgt = PropertyTargetResolver::resolveForTileOpen(
      map, nullptr, p1, {.show_spawns = false, .show_creatures = false, .item_store = &cat.store});
  require(top_tgt.kind == PropertyTargetKind::Item &&
              top_tgt.instance_id == t1->getItem(2)->getInstanceId(),
          "fallback picks OnTop item");

  // Explicit single-entity selection beats visible Spawn/Creature
  sel.selectItem(&map, p1, 1);
  const auto exp_tgt = PropertyTargetResolver::resolveForTileOpen(
      map, &sel, p1, {.show_spawns = true, .show_creatures = true, .pixel_perfect_active = true, .item_store = &cat.store});
  require(exp_tgt.kind == PropertyTargetKind::Item &&
              exp_tgt.instance_id == t1->getItem(1)->getInstanceId(),
          "explicit single-item selection honored over spawn/creature");

  // BORDER_IS_GROUND multi-entry (Ground + border only) -> GroundWithBorders & enabled Properties
  sel.clear();
  sel.selectGroundAndBorders(&map, p2, true);
  require(sel.getEntriesAt(p2).size() == 2u &&
              PropertyTargetResolver::classifyTileSelection(*t2, sel, &cat.store) ==
                  TileSelectionClassification::GroundWithBorders,
          "BORDER_IS_GROUND must classify as GroundWithBorders");
  const auto ctx = PropertyTargetResolver::resolveContextMenuCapability(
      map, &sel, p2, {.item_store = &cat.store});
  require(ctx.can_open_properties &&
              ctx.properties_target.instance_id == t2->getGround()->getInstanceId(),
          "right-click Properties must be enabled on BORDER_IS_GROUND tile");

  // Multi-tile selection: right-click disables Properties; double-click preserves multi-selection
  sel.selectGround(&map, p1);
  require(sel.getUniqueTileCount() == 2u &&
              !PropertyTargetResolver::resolveContextMenuCapability(map, &sel, p2, {.item_store = &cat.store})
                   .can_open_properties,
          "multi-tile right-click disables Properties");
  const auto dbl = PropertyTargetResolver::resolveForDoubleClick(
      map, &sel, p2, {.item_store = &cat.store});
  require(dbl.isValid() && dbl.pos == p2 && sel.getUniqueTileCount() == 2u,
          "double-click resolves cursor tile preserving multi-selection");

  // Double-click lower-floor lookup when active floor empty & show_all_floors=true
  // Floor z=6 shifts (-1,-1) relative to z=7, so cursor (10,10,6) projects onto (9,9,7).
  const Position lower_pos{9, 9, 7};
  map.getOrCreateTile(lower_pos)->setGround(cat.makeItem(100));
  require(PropertyTargetResolver::resolveForDoubleClick(
              map, nullptr, Position{10, 10, 6}, {.show_all_floors = true, .item_store = &cat.store})
                  .pos == lower_pos,
          "double-click resolves visible lower floor");

  // Recursive resolveByInstanceId populates container_path
  auto bp = cat.makeItem(301);
  auto bag = cat.makeItem(302);
  bag->addContainerItem(cat.makeItem(200));
  bp->addContainerItem(std::move(bag));
  t2->addItem(std::move(bp));
  const Item *live_bp = t2->getItem(t2->getItemCount() - 1);
  const Item *live_bag = live_bp->getContainerItems()[0].get();
  const Item *live_coin = live_bag->getContainerItems()[0].get();
  const auto nested = PropertyTargetResolver::resolveByInstanceId(map, p2, live_coin->getInstanceId());
  require(nested.isNestedContainerItem() && nested.container_path.size() == 2u &&
              nested.container_path[0] == live_bp->getInstanceId() &&
              nested.container_path[1] == live_bag->getInstanceId(),
          "resolveByInstanceId must record container_path");
}

void testCapabilityResolver(const TestCatalog &cat) {
  ChunkedMap map;
  map.createNew(64, 64, 1340, toRawOtbmVersion(OtbmVersion::V4), 3, 60);
  Tile *house_tile = map.getOrCreateTile({5, 5, 7});
  house_tile->setHouseId(1);
  Tile *wild_tile = map.getOrCreateTile({6, 5, 7});

  // Depot + Container coexist
  auto depot = cat.makeItem(300);
  const auto d_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *depot, wild_tile, &cat.store, map.getVersion());
  require(d_caps.is_depot && d_caps.is_container && d_caps.container_volume == 30u &&
              PropertyCapabilityResolver::resolveModalDisplayTitle(d_caps) == "Depot Properties",
          "Depot + Container orthogonal capabilities");

  // Charges precedence 65500 / 250 / 100 + splash excludes stackable
  require(PropertyCapabilityResolver::resolveItemCapabilities(*cat.makeItem(200), wild_tile, &cat.store, map.getVersion()).max_count_or_charges == 100u,
          "stackable max 100");
  require(PropertyCapabilityResolver::resolveItemCapabilities(*cat.makeItem(201), wild_tile, &cat.store, map.getVersion()).max_count_or_charges == 250u,
          "ClientCharges max 250");
  require(PropertyCapabilityResolver::resolveItemCapabilities(*cat.makeItem(202), wild_tile, &cat.store, map.getVersion()).max_count_or_charges == 65500u,
          "extra_chargeable max 65500");
  const auto s_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *cat.makeItem(203), wild_tile, &cat.store, map.getVersion());
  require(s_caps.is_splash && !s_caps.is_stackable &&
              PropertyCapabilityResolver::resolveModalDisplayTitle(s_caps) == "Splash Properties",
          "splash excludes stackable");

  // is_real_door via WallBrush excludes Archway, Window, HatchWindow
  Brushes::BrushRegistry brushes;
  auto wall_ptr = std::make_unique<Brushes::WallBrush>("stone wall", 800, brushes);
  auto *wall = wall_ptr.get();
  auto addDoor = [&](uint32_t sid, Brushes::DoorType dt, bool open) {
    wall->addDoorItem(Brushes::WallAlign::Horizontal,
                      Brushes::DoorNode{.type = dt,
                                        .alignment = Brushes::WallAlign::Horizontal,
                                        .items = {sid},
                                        .isOpen = open,
                                        .isLocked = false});
  };
  addDoor(800, Brushes::DoorType::Normal, false);
  addDoor(801, Brushes::DoorType::Normal, true);
  addDoor(802, Brushes::DoorType::Archway, true);
  addDoor(803, Brushes::DoorType::Window, false);
  addDoor(804, Brushes::DoorType::HatchWindow, false);
  brushes.addBrush(std::move(wall_ptr));

  const auto checkDoor = [&](uint16_t sid, const Tile *t) {
    return PropertyCapabilityResolver::resolveItemCapabilities(
        *cat.makeItem(sid), t, &cat.store, map.getVersion(), &brushes);
  };
  require(checkDoor(800, house_tile).door_id_editable && !checkDoor(800, wild_tile).door_id_editable,
          "normal door editable only on house tile");
  require(!checkDoor(802, house_tile).is_real_door && !checkDoor(802, house_tile).door_id_editable,
          "Archway excluded from real door");
  require(!checkDoor(803, house_tile).is_real_door && !checkDoor(803, house_tile).door_id_editable,
          "Window excluded from real door");
  require(!checkDoor(804, house_tile).is_real_door && !checkDoor(804, house_tile).door_id_editable,
          "HatchWindow excluded from real door");

  // Version gates
  const ChunkedMap::MapVersion v4_360{toRawOtbmVersion(OtbmVersion::V4), 1340, 3, 60};
  const ChunkedMap::MapVersion v4_359{toRawOtbmVersion(OtbmVersion::V4), 1280, 3, 59};
  const ChunkedMap::MapVersion v5_360{toRawOtbmVersion(OtbmVersion::V5), 1400, 3, 60};
  auto sword = cat.makeItem(700);
  auto podium = cat.makeItem(600);
  require(PropertyCapabilityResolver::resolveItemCapabilities(*sword, wild_tile, &cat.store, v4_360).supports_tier &&
              !PropertyCapabilityResolver::resolveItemCapabilities(*sword, wild_tile, &cat.store, v4_359).supports_tier &&
              !PropertyCapabilityResolver::resolveItemCapabilities(*sword, wild_tile, &cat.store, v5_360).supports_tier,
          "OTBM/OTB tier gates");
  const auto pod_v4 = PropertyCapabilityResolver::resolveItemCapabilities(*podium, wild_tile, &cat.store, v4_360);
  const auto pod_v5 = PropertyCapabilityResolver::resolveItemCapabilities(*podium, wild_tile, &cat.store, v5_360);
  require(pod_v4.is_podium && !pod_v4.podium_omitted_by_format && !pod_v5.is_podium && pod_v5.podium_omitted_by_format &&
              PropertyCapabilityResolver::resolveModalDisplayTitle(pod_v5) == "Item Properties",
          "OTBM V5 podium omission hides podium completely");
}

void testUniquenessIndexAndValidator(const TestCatalog &cat) {
  ChunkedMap map;
  map.createNew(64, 64, 1340, toRawOtbmVersion(OtbmVersion::V4), 3, 60);
  const Position p1{10, 10, 7}, p2{20, 20, 7}, p_block{15, 15, 7}, p_walk{16, 15, 7};

  auto house = std::make_unique<House>(1);
  house->addTile(p1);
  house->addTile(p2);
  map.addHouse(std::move(house));

  Tile *t1 = map.getOrCreateTile(p1);
  t1->setHouseId(1);
  t1->setGround(cat.makeItem(100));
  auto d1 = cat.makeItem(800);
  d1->setDoorId(7);
  d1->setUniqueId(1500);
  t1->addItem(std::move(d1));

  Tile *t2 = map.getOrCreateTile(p2);
  t2->setHouseId(1);
  t2->setGround(cat.makeItem(100));
  auto bp = cat.makeItem(301);
  auto ncoin = cat.makeItem(200);
  ncoin->setUniqueId(2000);
  bp->addContainerItem(std::move(ncoin));
  t2->addItem(std::move(bp));
  auto d2 = cat.makeItem(800);
  d2->setUniqueId(999);
  t2->addItem(std::move(d2));

  Tile *tb = map.getOrCreateTile(p_block);
  tb->setGround(cat.makeItem(100));
  tb->addItem(cat.makeItem(102));
  map.getOrCreateTile(p_walk)->setGround(cat.makeItem(100));

  // BE-1 PropertyUniquenessIndex
  PropertyUniquenessIndex uid_index;
  require(!uid_index.isBuilt(), "index starts unbuilt");
  uid_index.ensureBuilt(map);
  require(uid_index.isBuilt() && uid_index.trackedUniqueIdCount() == 2u, "tracks 1500 and nested 2000");
  const Item *live_d1 = t1->getItem(0);
  const Item *live_d2 = t2->getItem(1);
  require(!uid_index.findConflict(1500, p1, live_d1->getInstanceId()).has_value(), "no self-conflict");
  require(uid_index.findConflict(1500, p2, live_d2->getInstanceId()) == p1, "direct UID conflict");
  require(uid_index.findConflict(2000, p1, live_d1->getInstanceId()) == p2, "nested container UID conflict");

  t1->getItem(0)->setUniqueId(0);
  uid_index.onTileMutated(map, p1);
  require(!uid_index.findConflict(1500, p2, live_d2->getInstanceId()).has_value(), "incremental clear");
  t1->getItem(0)->setUniqueId(1500);
  uid_index.onTileMutated(map, p1);
  require(uid_index.findConflict(1500, p2, live_d2->getInstanceId()) == p1, "incremental re-index");

  // Validator rules
  const auto d2_caps = PropertyCapabilityResolver::resolveItemCapabilities(*live_d2, t2, &cat.store, map.getVersion());
  require(PropertyValidator::validateItemEdit(
              map, t2, *live_d2, d2_caps, {.action_id = 50, .unique_id = 500, .tier = 300})
                  .issues.size() == 3u,
          "AID/UID/Tier bounds errors");

  const auto dups = PropertyValidator::validateItemEdit(
      map, t2, *live_d2, d2_caps, {.unique_id = 1500, .door_id = 7},
      {.warn_duplicate_door_id = true, .uniqueness_index = &uid_index});
  require(!dups.hasErrors() && dups.issues.size() == 2u &&
              dups.issues[0].warning_kind == PropertyValidationIssue::WarningKind::DuplicateUniqueId &&
              dups.issues[0].conflict_pos == p1 &&
              dups.issues[1].warning_kind == PropertyValidationIssue::WarningKind::DuplicateDoorId &&
              dups.issues[1].conflict_pos == p1,
          "DuplicateUniqueId + DuplicateDoorId warnings with conflict_pos");
  require(!PropertyValidator::validateItemEdit(map, t2, *live_d2, d2_caps, {.door_id = 0}).hasConfirmations(),
          "door_id == 0 must not trigger DuplicateDoorId");

  auto tele = cat.makeItem(500);
  const auto tele_caps = PropertyCapabilityResolver::resolveItemCapabilities(*tele, t1, &cat.store, map.getVersion());
  require(PropertyValidator::validateItemEdit(map, t1, *tele, tele_caps, {.teleport_dest = Position{99, 10, 7}}).hasErrors(),
          "teleport OOB error");
  const auto tb_res = PropertyValidator::validateItemEdit(map, t1, *tele, tele_caps, {.teleport_dest = p_block});
  require(!tb_res.hasErrors() && tb_res.hasConfirmations() &&
              tb_res.issues[0].warning_kind == PropertyValidationIssue::WarningKind::InvalidTeleportDest &&
              tb_res.issues[0].confirm_label == "Save Anyway" &&
              tb_res.issues[0].cancel_label == "Change Destination",
          "blocking teleport warning labels");
  require(PropertyValidator::validateItemEdit(map, t1, *tele, tele_caps, {.teleport_dest = Position{40, 40, 7}}).hasConfirmations() &&
              !PropertyValidator::validateItemEdit(map, t1, *tele, tele_caps, {.teleport_dest = p_walk}).hasConfirmations(),
          "void vs walkable teleport");

  auto book = cat.makeItem(400);
  const auto book_caps = PropertyCapabilityResolver::resolveItemCapabilities(*book, t1, &cat.store, map.getVersion());
  require(PropertyValidator::validateItemEdit(map, t1, *book, book_caps, {.text = std::string(0xFFFFu, 'a')}).hasErrors() &&
              PropertyValidator::validateItemEdit(map, t1, *book, book_caps, {.text = "12345678901"}).issues[0].warning_kind ==
                  PropertyValidationIssue::WarningKind::TextExceedsMaxLen,
          "book length error & warning");

  auto pod = cat.makeItem(600);
  const auto pod_caps = PropertyCapabilityResolver::resolveItemCapabilities(*pod, t1, &cat.store, map.getVersion());
  PodiumData bad_pod{.direction = 4, .look_head = 133, .look_addon = 4};
  require(PropertyValidator::validateItemEdit(map, t1, *pod, pod_caps, {.podium = bad_pod}).issues.size() == 3u &&
              PropertyValidator::validatePodiumRaw({.look_type = 70000}).hasErrors(),
          "podium validation bounds (colors 0..132)");
  require(PropertyValidator::validateCreatureEdit({.spawn_time = 0, .direction = 4}).issues.size() == 2u &&
              PropertyValidator::validateSpawnEdit({.radius = 0, .npc_radius = 50}, 30).issues.size() == 2u,
          "creature & spawn validation bounds");
}

void testPlannerApplierAndTileActions(const TestCatalog &cat) {
  ChunkedMap map;
  map.createNew(64, 64, 1340, toRawOtbmVersion(OtbmVersion::V4), 3, 60);
  ClientDataService client;
  client.getMutableItemDefinitionStore().setItems(cat.store.getItemTypes());
  client.registerDoorTogglePair(800, 801);
  MockDocumentSession doc(map, &client);

  const Position pos{8, 8, 7};
  Tile *tile = map.getOrCreateTile(pos);
  tile->setGround(cat.makeItem(100));

  auto rune = cat.makeItem(201);
  for (std::string_view k : {"aid", "uid", "tier", "charges"}) rune->setGenericAttribute(k, int64_t{99999});
  rune->setGenericAttribute("text", std::string("stale"));
  rune->setGenericAttribute("desc", std::string("stale"));
  rune->setGenericAttribute("custom_quest", int64_t{42});
  tile->addItem(std::move(rune));

  const PropertyTarget rune_tgt{PropertyTargetKind::Item, pos, tile->getItem(0)->getInstanceId(), {}};
  const auto rune_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *tile->getItem(0), tile, &cat.store, map.getVersion());

  const auto p15 = PropertyPlanner::planItemEdit(map, rune_tgt, rune_caps, {.action_id = 150, .charges = 15});
  require(PropertyApplier::applyItemEdit(doc, doc, p15).applied &&
              doc.notifyCalls() == 1u && doc.lastMutated() == std::vector<Position>{pos},
          "applyItemEdit notifies mutated tiles");
  const Item *live_rune = tile->getItem(0);
  require(live_rune->getActionId() == 150u && live_rune->getCharges() == 15u && live_rune->getSubtype() == 15u &&
              !live_rune->hasGenericAttribute("aid") && !live_rune->hasGenericAttribute("uid") &&
              !live_rune->hasGenericAttribute("text") && !live_rune->hasGenericAttribute("desc") &&
              !live_rune->hasGenericAttribute("tier") && !live_rune->hasGenericAttribute("charges") &&
              live_rune->hasGenericAttribute("custom_quest"),
          "charges=15 sync & V4 mirrored key cleanup");

  // No-op skips history & notifyTilesMutated
  const size_t h_before = doc.getHistoryManager().entryCount();
  const auto noop = PropertyPlanner::planItemEdit(
      map, rune_tgt, rune_caps, PropertyPlanner::readItemProperties(*live_rune));
  require(!noop.has_changes && !PropertyApplier::applyItemEdit(doc, doc, noop).applied &&
              doc.getHistoryManager().entryCount() == h_before && doc.notifyCalls() == 1u,
          "no-op skips history and notifications");

  // charges=0 synchronizes subtype=1
  const auto clr = PropertyPlanner::planItemEdit(map, rune_tgt, rune_caps, {.action_id = 150, .charges = 0});
  require(PropertyApplier::applyItemEdit(doc, doc, clr).applied &&
              live_rune->getCharges() == 0u && live_rune->getSubtype() == 1u,
          "charges=0 must synchronize subtype=1");

  // Tile::setSpawn(nullptr) invalidation + Creature/Spawn edits (incl. unified shrink) + ABA
  tile->setCreature(std::make_unique<Creature>("Dragon", 60, 2, false));
  const PropertyTarget cr_tgt{PropertyTargetKind::Creature, pos, tile->getCreature()->getInstanceId(), {}};
  require(PropertyApplier::applyCreatureEdit(doc, doc, PropertyPlanner::planCreatureEdit(map, cr_tgt, {.spawn_time = 120, .direction = 1})).applied &&
              tile->getCreature()->spawn_time == 120 && tile->getCreature()->direction == 1,
          "applyCreatureEdit");

  auto unified_spawn = std::make_unique<Spawn>(pos, 5, SpawnKind::Monster | SpawnKind::Npc, 5);
  tile->setSpawn(std::move(unified_spawn));
  Chunk *chunk = tile->getParentChunk();
  require(chunk != nullptr && chunk->hasSpawns() && chunk->getSpawnTiles().size() == 1u, "spawn cache populated");
  const PropertyTarget spawn_tgt{PropertyTargetKind::Spawn, pos, tile->getSpawn()->getInstanceId(), {}};
  require(PropertyApplier::applySpawnEdit(doc, doc, PropertyPlanner::planSpawnEdit(map, spawn_tgt, {.radius = 2})).applied &&
              tile->getSpawn()->radius == 2 && tile->getSpawn()->npc_radius == 0,
          "unified applySpawnEdit shrink clears stale npc_radius");
  require(PropertyApplier::applyTileEntityDelete(doc, doc, PropertyPlanner::planTileEntityDelete(map, spawn_tgt)).applied &&
              !tile->hasSpawn() && !chunk->hasSpawns() && chunk->getSpawnTiles().empty(),
          "Tile::setSpawn(nullptr) invalidates chunk spawn cache");
  require(PropertyPlanner::planSpawnEdit(map, spawn_tgt, {.radius = 5}).target_missing,
          "deleted spawn fails ABA check");

  // Stack swap, rotate (fwd/back), door switch, flag toggle + house-PZ lock
  tile->addItem(cat.makeItem(900));
  tile->addItem(cat.makeItem(800));
  require(PropertyApplier::applyTileStackSwap(doc, doc, PropertyPlanner::planTileStackSwap(map, pos, 0, 1)).applied &&
              tile->getItem(0)->getServerId() == 900u,
          "stack swap");
  const PropertyTarget chair_tgt{PropertyTargetKind::Item, pos, tile->getItem(0)->getInstanceId(), {}};
  require(PropertyApplier::applyItemRotate(doc, doc, PropertyPlanner::planItemRotate(map, chair_tgt, &cat.store, false)).applied &&
              tile->getItem(0)->getServerId() == 901u &&
              PropertyApplier::applyItemRotate(doc, doc, PropertyPlanner::planItemRotate(map, chair_tgt, &cat.store, true)).applied &&
              tile->getItem(0)->getServerId() == 900u,
          "item rotate forward & backward");
  const PropertyTarget door_tgt{PropertyTargetKind::Item, pos, tile->getItem(2)->getInstanceId(), {}};
  require(PropertyApplier::applyDoorSwitch(doc, doc, PropertyPlanner::planDoorSwitch(map, door_tgt, nullptr, &client)).applied &&
              tile->getItem(2)->getServerId() == 801u,
          "door switch");
  require(PropertyApplier::applyTileFlagToggle(doc, doc, PropertyPlanner::planTileFlagToggle(map, pos, TileFlag::ProtectionZone, "PZ")).applied &&
              tile->hasFlag(TileFlag::ProtectionZone),
          "PZ toggle on");
  tile->setHouseId(1);
  require(PropertyPlanner::planTileFlagToggle(map, pos, TileFlag::ProtectionZone, "PZ").blocked_by_house_pz,
          "house-PZ lock");
}

void testContainerEditSessionFe5(const TestCatalog &cat) {
  ChunkedMap map;
  map.createNew(64, 64, 1340, toRawOtbmVersion(OtbmVersion::V4), 3, 60);
  ClientDataService client;
  client.getMutableItemDefinitionStore().setItems(cat.store.getItemTypes());
  MockDocumentSession doc(map, &client);

  const Position pos{12, 12, 7};
  Tile *tile = map.getOrCreateTile(pos);
  tile->setGround(cat.makeItem(100));

  // Root Backpack(vol=4) -> [Bag0(vol=2) -> [Sword], Bag1(vol=2) -> [Coin]]
  auto root_bp = cat.makeItem(301);
  auto bag0 = cat.makeItem(302);
  bag0->addContainerItem(cat.makeItem(700));
  auto bag1 = cat.makeItem(302);
  bag1->addContainerItem(cat.makeItem(200));
  root_bp->addContainerItem(std::move(bag0));
  root_bp->addContainerItem(std::move(bag1));
  tile->addItem(std::move(root_bp));

  const Item *live_root = tile->getItem(0);
  const uint64_t root_id = live_root->getInstanceId();
  const uint64_t bag0_id = live_root->getContainerItems()[0]->getInstanceId();
  const uint64_t sword_id = live_root->getContainerItems()[0]->getContainerItems()[0]->getInstanceId();
  const uint64_t bag1_id = live_root->getContainerItems()[1]->getInstanceId();
  const uint64_t coin_id = live_root->getContainerItems()[1]->getContainerItems()[0]->getInstanceId();

  // Rollback (Cancel) leaves map & history untouched
  {
    ContainerEditSession cancelled;
    require(cancelled.open(map, pos, root_id) && cancelled.addItem({}, 200, &cat.store) &&
                cancelled.hasChanges(map),
            "working copy edit");
    cancelled.close();
    require(live_root->getContainerItems().size() == 2u &&
                doc.getHistoryManager().entryCount() == 0u && doc.notifyCalls() == 0u,
            "rollback must not touch map or history");
  }

  // Full FE-5 stack + cross-container move + cycle reject + copy/paste + atomic commit
  ContainerEditSession s;
  require(s.open(map, pos, root_id) &&
              s.openNestedContainer({0}, &cat.store) && s.openNestedContainer({1}, &cat.store) &&
              s.selectActiveItem({0, 0}),
          "open nested backpack stack");
  require(!s.moveItem({}, 0, {0}, 0, &cat.store), "reject self-cycle move");

  // Move Bag0({0}) into Bag1({1}) at slot 0: Bag1 -> {0}, Bag0 -> {0,0}, Sword -> {0,0,0}, Coin -> {0,1}
  require(s.moveItem({}, 0, {1}, 0, &cat.store), "cross-container move");
  require(s.getActiveItemPath() == ContainerPath({0, 0, 0}) &&
              s.getOriginalInstanceId({0, 0, 0}) == sword_id &&
              s.getOriginalInstanceId({0, 0}) == bag0_id &&
              s.getOriginalInstanceId({0}) == bag1_id &&
              s.getOriginalInstanceId({0, 1}) == coin_id &&
              s.getOpenContainers() == std::vector<ContainerPath>({{}, {0}, {0, 0}}),
          "cross-container path remap & parent-first stack invariant");
  require(!s.moveItem({}, 0, {0, 0}, 0, &cat.store), "reject ancestor->descendant cycle");
  require(!s.addItem({0}, 200, &cat.store), "reject add past destination volume");

  require(s.copyContents({0}) == 2u && s.pasteContents({}, &cat.store) == 2u &&
              s.getOriginalInstanceId({1}) == 0u && s.getOriginalInstanceId({2}) == 0u,
          "copy/paste up to volume with original_instance_id == 0");

  const auto sword_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *s.getActiveItem(), tile, &cat.store, map.getVersion());
  require(s.applyEditToItem({0, 0, 0}, sword_caps, {.action_id = 500}), "edit nested active item");
  require(s.closeNestedContainer({0}) &&
              s.getOpenContainers() == std::vector<ContainerPath>{{}} &&
              s.getActiveItemPath() == ContainerPath{0},
          "closeNestedContainer closes descendants & updates active path");

  // Atomic commit: 1 undo entry, surviving original_instance_ids preserved, pasted stamped fresh
  require(PropertyApplier::applyContainerSessionCommit(doc, doc, s).applied &&
              doc.getHistoryManager().entryCount() == 1u && doc.notifyCalls() == 1u,
          "atomic commit pushes 1 undo entry");
  const Item *c_root = tile->getItem(0);
  const Item *c_bag1 = c_root->getContainerItems()[0].get();
  const Item *c_bag0 = c_bag1->getContainerItems()[0].get();
  const Item *c_sword = c_bag0->getContainerItems()[0].get();
  const Item *c_coin = c_bag1->getContainerItems()[1].get();
  const Item *p_a = c_root->getContainerItems()[1].get();
  const Item *p_b = c_root->getContainerItems()[2].get();
  require(c_root->getInstanceId() == root_id && c_bag1->getInstanceId() == bag1_id &&
              c_bag0->getInstanceId() == bag0_id && c_sword->getInstanceId() == sword_id &&
              c_sword->getActionId() == 500u && c_coin->getInstanceId() == coin_id,
          "surviving/moved items preserve original_instance_id");
  require(p_a->getInstanceId() != 0u && p_b->getInstanceId() != 0u &&
              p_a->getInstanceId() != bag0_id && p_b->getInstanceId() != coin_id &&
              p_a->getInstanceId() != p_b->getInstanceId(),
          "pasted items receive fresh unique ABA tokens");

  // Single undo restores pre-session tree; recursive direct item edit + dockable immediate ops
  require(!doc.undo().empty() && tile->getItem(0)->getContainerItems().size() == 2u &&
              tile->getItem(0)->getContainerItems()[0]->getContainerItems()[0]->getActionId() == 0u,
          "1-step undo restores full container tree");
  const Item *restored_sword = tile->getItem(0)->getContainerItems()[0]->getContainerItems()[0].get();
  const PropertyTarget nested_tgt{PropertyTargetKind::Item, pos, restored_sword->getInstanceId(), {}};
  require(PropertyApplier::applyItemEdit(doc, doc, PropertyPlanner::planItemEdit(map, nested_tgt, sword_caps, {.action_id = 777})).applied &&
              restored_sword->getActionId() == 777u,
          "recursive PropertyApplier::applyItemEdit on nested child");
  const uint64_t restored_bag0_id = tile->getItem(0)->getContainerItems()[0]->getInstanceId();
  require(PropertyApplier::addContainerItem(doc, doc, pos, root_id, 200).applied &&
              PropertyApplier::moveContainerItem(doc, doc, pos, root_id, 2, root_id, 0).applied &&
              tile->getItem(0)->getContainerItems()[0]->getServerId() == 200u &&
              !PropertyApplier::moveContainerItem(doc, doc, pos, root_id, 1, restored_bag0_id, 0).applied &&
              PropertyApplier::removeContainerItem(doc, doc, pos, root_id, 0).applied &&
              tile->getItem(0)->getContainerItems().size() == 2u,
          "dockable immediate container add/move/cycle-reject/remove");
}

void testMapPropertyService() {
  ChunkedMap otbm_map;
  otbm_map.createNew(256, 256, 1340);
  otbm_map.setDescriptions({"Primary desc", "Saved with RME", "Extra line"});
  otbm_map.setHouseFile("old-house.xml");
  require(otbm_map.getFilename().empty() && MapPropertyService::isSupported(otbm_map),
          "unsaved new OTBM map must be supported");

  MockDocumentSession doc(otbm_map);
  const auto cur = MapPropertyService::readMapProperties(otbm_map);
  const auto noop = MapPropertyService::planMapProperties(otbm_map, cur);
  require(noop.supported && !noop.has_changes &&
              !MapPropertyService::applyMapProperties(doc, doc, noop) &&
              !doc.isModified() && doc.getHistoryManager().entryCount() == 0u,
          "no-op map properties skips dirty & history");

  MapPropertyEdit next = cur;
  next.description = "Updated primary";
  next.house_file = "world-house.xml";
  next.waypoint_file = "world-waypoints.xml";
  const auto plan = MapPropertyService::planMapProperties(otbm_map, next);
  require(MapPropertyService::applyMapProperties(doc, doc, plan) && doc.isModified() &&
              doc.getHistoryManager().entryCount() == 1u &&
              otbm_map.getDescriptions() ==
                  std::vector<std::string>({"Updated primary", "Saved with RME", "Extra line"}) &&
              otbm_map.getHouseFile() == "world-house.xml",
          "applyMapProperties preserves descriptions_[1..N] & marks modified");
  require(!doc.undo().empty() && otbm_map.getDescriptions()[0] == "Primary desc" &&
              !doc.redo().empty() && otbm_map.getDescriptions()[0] == "Updated primary",
          "MapPropertiesDelta undo/redo");

  ChunkedMap sec_map;
  sec_map.createNew(64, 64, 760);
  auto profile = sec_map.getFormatProfile();
  profile.container_format = MapContainerFormat::Sec;
  sec_map.setFormatProfile(profile);
  require(!MapPropertyService::isSupported(sec_map) &&
              !MapPropertyService::planMapProperties(sec_map, next).supported,
          "SEC map rejected cleanly");
}

} // namespace

int main() {
  try {
    TestCatalog catalog;
    testPositionParser();
    testTargetResolver(catalog);
    testCapabilityResolver(catalog);
    testUniquenessIndexAndValidator(catalog);
    testPlannerApplierAndTileActions(catalog);
    testContainerEditSessionFe5(catalog);
    testMapPropertyService();
    PropertiesServicePolishTests::runAll<decltype(require), MockDocumentSession>(
        catalog.store, require);
    std::cout << "PropertiesServiceTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "PropertiesServiceTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
