#include "Core/Tooltips/MapCardLodPolicy.h"
#include "Core/Tooltips/TooltipCardModel.h"
#include "Domain/ChunkedMap.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/ViewOverlayActionTable.h"
#include "Services/Tooltips/MapCardRegistry.h"
#include "Services/Tooltips/Providers/HouseCardProvider.h"
#include "Services/Tooltips/Providers/TileAttributeCardProvider.h"
#include "Services/Tooltips/Providers/TownTempleCardProvider.h"
#include "Services/Tooltips/Providers/WaypointCardProvider.h"
#include "Services/Tooltips/Providers/ZoneCardProvider.h"
#include "Services/ViewSettings.h"
#include "Tests/MapCardFilterCases.h"
#include "Tests/TestEntry.h"

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Core::Tooltips;
using namespace MapEditor::Domain;
using namespace MapEditor::Services;
using namespace MapEditor::Services::Tooltips;

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

[[nodiscard]] bool isAsciiSafe(std::string_view s) noexcept {
  for (const char ch : s) {
    const auto u = static_cast<unsigned char>(ch);
    if (ch == '\n') {
      continue;
    }
    if (u < 32u || u > 126u) {
      return false;
    }
  }
  return true;
}

[[nodiscard]] const TooltipField *findField(const TooltipCardData &card,
                                            std::string_view label) noexcept {
  for (const auto &f : card.leftFields) {
    if (f.label == label) {
      return &f;
    }
  }
  return nullptr;
}

[[nodiscard]] std::vector<MapCardEntry>
collectAll(const MapCardRegistry &registry, const ChunkedMap &map,
           const ClientDataService *cd, const ViewSettings &vs,
           const MapCardRuntimeFlags &flags, const MapCardRegion &region,
           MapCardZoomTier tier) {
  std::vector<Chunk *> chunks;
  map.getVisibleChunks(region.min_x, region.min_y, region.max_x, region.max_y,
                       region.floor, chunks);
  std::vector<MapCardEntry> out;
  MapCardCollectContext ctx{
      .map = map,
      .client_data = cd,
      .view_settings = vs,
      .flags = flags,
      .region = region,
      .zoom_tier = tier,
      .visible_chunks = chunks,
      .out_cards = out,
  };
  for (const auto &provider : registry.getProviders()) {
    if (!provider) {
      continue;
    }
    if (!isMapCardTierVisible(tier, provider->minZoomTier())) {
      continue;
    }
    if (!provider->isEnabled(map, vs, flags)) {
      continue;
    }
    provider->collect(ctx);
  }
  return out;
}

void addGrass(ChunkedMap &map, const ClientDataService &cd, const Position &p) {
  auto *tile = map.getOrCreateTile(p);
  auto g = std::make_unique<Item>(106);
  g->setType(cd.getItemTypeByServerId(106));
  tile->setGround(std::move(g));
}

void populateCatalog(ClientDataService &cd) {
  ItemType grass;
  grass.server_id = grass.client_id = 106;
  grass.group = ItemGroup::Ground;
  grass.name = "grass";

  ItemType marble;
  marble.server_id = marble.client_id = 410;
  marble.group = ItemGroup::Ground;
  marble.name = "black marble floor";

  ItemType statue;
  statue.server_id = statue.client_id = 2027;
  statue.name = "hero statue";

  ItemType book;
  book.server_id = book.client_id = 2821;
  book.name = "book";
  book.flags = ItemFlag::CanWriteText | ItemFlag::CanReadText;
  book.maxTextLen = 1023;

  ItemType door;
  door.server_id = door.client_id = 1628;
  door.name = "closed door";
  door.group = ItemGroup::Door;
  door.item_type = ItemTypeEnum::Door;

  ItemType locker;
  locker.server_id = locker.client_id = 3497;
  locker.name = "locker";
  locker.group = ItemGroup::Container;
  locker.item_type = ItemTypeEnum::Depot;
  locker.volume = 6;

  ItemType depot_chest;
  depot_chest.server_id = depot_chest.client_id = 3502;
  depot_chest.name = "depot chest";
  depot_chest.group = ItemGroup::Container;
  depot_chest.item_type = ItemTypeEnum::Depot;
  depot_chest.volume = 30;

  ItemType tp;
  tp.server_id = tp.client_id = 1949;
  tp.name = "magic forcefield";
  tp.group = ItemGroup::Teleport;
  tp.item_type = ItemTypeEnum::Teleport;

  ItemType coin;
  coin.server_id = coin.client_id = 3031;
  coin.name = "gold coin";
  coin.flags = ItemFlag::Stackable;

  ItemType crystal_coin;
  crystal_coin.server_id = crystal_coin.client_id = 3043;
  crystal_coin.name = "crystal coin";
  crystal_coin.flags = ItemFlag::Stackable;

  ItemType rune;
  rune.server_id = rune.client_id = 2268;
  rune.name = "sudden death rune";
  rune.group = ItemGroup::Charges;
  rune.flags = ItemFlag::ClientCharges;

  ItemType bag20;
  bag20.server_id = bag20.client_id = 2854;
  bag20.name = "backpack";
  bag20.group = ItemGroup::Container;
  bag20.item_type = ItemTypeEnum::Container;
  bag20.volume = 20;

  ItemType bag32;
  bag32.server_id = bag32.client_id = 18339;
  bag32.name = "zaoan chess box";
  bag32.group = ItemGroup::Container;
  bag32.item_type = ItemTypeEnum::Container;
  bag32.volume = 32;

  ItemType lootbag60;
  lootbag60.server_id = lootbag60.client_id = 11698;
  lootbag60.name = "loot bag";
  lootbag60.group = ItemGroup::Container;
  lootbag60.item_type = ItemTypeEnum::Container;
  lootbag60.volume = 60;

  ItemType vial;
  vial.server_id = vial.client_id = 2874;
  vial.name = "vial";
  vial.group = ItemGroup::Fluid;
  vial.flags = ItemFlag::Stackable;

  ItemType splash;
  splash.server_id = splash.client_id = 2886;
  splash.name = "splash";
  splash.group = ItemGroup::Splash;
  splash.flags = ItemFlag::Stackable;

  cd.setItems({grass, marble, statue, book, door, locker, depot_chest, tp, coin,
               crystal_coin, rune, bag20, bag32, lootbag60, vial, splash});
}

void testAllCategoriesProgressiveLodAndPolishRules() {
  ClientDataService cd;
  populateCatalog(cd);
  // Depot and Container must be strictly mutually exclusive (RME parity).
  require(cd.getItemTypeByServerId(3497)->isDepot() &&
              !cd.getItemTypeByServerId(3497)->isContainer(),
          "Locker (3497) must be Depot and NOT Container");
  require(cd.getItemTypeByServerId(3502)->isDepot() &&
              !cd.getItemTypeByServerId(3502)->isContainer(),
          "Depot chest (3502) must be Depot and NOT Container");

  ChunkedMap map;
  map.createNew(128, 128, 1525, toRawOtbmVersion(OtbmVersion::V5), 0, 0);
  map.setFormatProfile(MapFormatProfile{
      .server_family = ServerFamily::Canary,
      .otbm_version = OtbmVersion::V5,
      .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
      .zone_system_id = std::string(ZoneSystems::kCanary),
  });
  map.setZoneStore(std::make_unique<CanaryZoneStore>());

  map.addTown(1, "Showcase City", Position{10, 10, 7});
  require(map.upsertWaypoint("WpAlpha", Position{10, 10, 7}), "upsert WpAlpha failed");
  require(map.upsertWaypoint("WpBeta", Position{10, 10, 7}), "upsert WpBeta failed");
  require(map.upsertWaypoint("Unplaced", Position{0, 0, 0}), "upsert Unplaced failed");
  require(!map.upsertWaypoint("BadZeroX", Position{0, 10, 7}),
          "MapEntityRegistry must reject x==0 placed waypoint");
  require(!map.upsertWaypoint("BadZeroY", Position{10, 0, 7}),
          "MapEntityRegistry must reject y==0 placed waypoint");

  auto cottage = std::make_unique<House>(1);
  cottage->name = "Oak Cottage";
  cottage->town_id = 1;
  cottage->rent = 15000;
  cottage->is_guildhall = false;
  cottage->entry_position = Position{12, 10, 7};
  cottage->addTile(Position{12, 10, 7});
  cottage->addTile(Position{13, 10, 7});
  map.addHouse(std::move(cottage));
  require(map.getHouse(1) != nullptr, "addHouse cottage failed");
  addGrass(map, cd, Position{13, 10, 7});
  map.getTile(Position{13, 10, 7})->setHouseId(1);

  auto gh = std::make_unique<House>(2);
  gh->name = "Crystal Guildhall";
  gh->town_id = 1;
  gh->rent = 120000;
  gh->is_guildhall = true;
  gh->entry_position = Position{16, 10, 7};
  gh->addTile(Position{16, 10, 7});
  map.addHouse(std::move(gh));
  require(map.getHouse(2) != nullptr, "addHouse guildhall failed");
  addGrass(map, cd, Position{16, 10, 7});
  map.getTile(Position{16, 10, 7})->setHouseId(2);

  auto *cz = map.getCanaryZoneStore();
  cz->addZone(5, "Arena Zone");
  cz->addZoneId(Position{20, 10, 7}, 5);
  cz->addZoneId(Position{21, 10, 7}, 5);
  cz->addZoneId(Position{26, 10, 7}, 5);

  // Ground attrs + bare door (suppressed) + scripted door (no House row) + 3 depots + book
  const Position p_ground{12, 10, 7};
  auto *t_ground = map.getOrCreateTile(p_ground);
  auto g_attr = std::make_unique<Item>(410);
  g_attr->setType(cd.getItemTypeByServerId(410));
  g_attr->setClientId(410);
  g_attr->setActionId(1001);
  g_attr->setUniqueId(2001);
  t_ground->setGround(std::move(g_attr));
  const uint64_t ground_instance_id = t_ground->getGround()->getInstanceId();
  t_ground->setHouseId(1);

  auto bare_door = std::make_unique<Item>(1628);
  bare_door->setType(cd.getItemTypeByServerId(1628));
  bare_door->setDoorId(7);
  t_ground->addItem(std::move(bare_door));

  auto scripted_door = std::make_unique<Item>(1628);
  scripted_door->setType(cd.getItemTypeByServerId(1628));
  scripted_door->setDoorId(8);
  scripted_door->setActionId(1201);
  t_ground->addItem(std::move(scripted_door));

  auto depot_resolved = std::make_unique<Item>(3497);
  depot_resolved->setType(cd.getItemTypeByServerId(3497));
  depot_resolved->setDepotId(1); // "Showcase City (#1)"
  t_ground->addItem(std::move(depot_resolved));

  auto depot_missing = std::make_unique<Item>(3497);
  depot_missing->setType(cd.getItemTypeByServerId(3497));
  depot_missing->setDepotId(99); // "Undefined (#99)"
  t_ground->addItem(std::move(depot_missing));

  auto depot_no_town = std::make_unique<Item>(3502);
  depot_no_town->setType(cd.getItemTypeByServerId(3502));
  // Even if someone attaches a child item, depot card must NEVER emit container grid.
  auto sneaky_child = std::make_unique<Item>(3031, 10);
  sneaky_child->setType(cd.getItemTypeByServerId(3031));
  depot_no_town->addContainerItem(std::move(sneaky_child));
  t_ground->addItem(std::move(depot_no_town));

  auto book = std::make_unique<Item>(2821);
  book->setType(cd.getItemTypeByServerId(2821));
  book->setClientId(2821);
  book->setText("Hello\r\nWorld\r!");
  book->setDescription("Desc Line 1\r\nDesc Line 2");
  t_ground->addItem(std::move(book));
  const uint64_t book_instance_id =
      t_ground->getItem(t_ground->getItemCount() - 1)->getInstanceId();

  auto desc_only = std::make_unique<Item>(2027);
  desc_only->setType(cd.getItemTypeByServerId(2027));
  desc_only->setDescription("Should never emit a map card");
  t_ground->addItem(std::move(desc_only));

  auto desc_with_aid = std::make_unique<Item>(2027);
  desc_with_aid->setType(cd.getItemTypeByServerId(2027));
  desc_with_aid->setActionId(1400);
  desc_with_aid->setDescription("Ignored on map card");
  t_ground->addItem(std::move(desc_with_aid));

  // Teleport edge cases: x==0, y==0, and (0,0,7)
  const Position p_tp{14, 10, 7};
  addGrass(map, cd, p_tp);
  auto *t_tp = map.getTile(p_tp);
  for (const Position &dest : {Position{0, 10, 7}, Position{10, 0, 7}, Position{0, 0, 7}}) {
    auto tp = std::make_unique<Item>(1949);
    tp->setType(cd.getItemTypeByServerId(1949));
    tp->setTeleportDestination(dest);
    t_tp->addItem(std::move(tp));
  }

  // Bare count & bare charges MUST be suppressed; real AID unlocks subtitle x<count> & Charges row.
  const Position p_stack{15, 10, 7};
  addGrass(map, cd, p_stack);
  auto *t_stack = map.getTile(p_stack);
  auto c_bare1 = std::make_unique<Item>(3031, 1);
  c_bare1->setType(cd.getItemTypeByServerId(3031));
  t_stack->addItem(std::move(c_bare1));
  auto c_bare25 = std::make_unique<Item>(3031, 25);
  c_bare25->setType(cd.getItemTypeByServerId(3031));
  t_stack->addItem(std::move(c_bare25));
  auto c_aid = std::make_unique<Item>(3043, 5);
  c_aid->setType(cd.getItemTypeByServerId(3043));
  c_aid->setActionId(1505);
  t_stack->addItem(std::move(c_aid));
  auto rune_bare = std::make_unique<Item>(2268, 1);
  rune_bare->setType(cd.getItemTypeByServerId(2268));
  rune_bare->setCharges(3);
  t_stack->addItem(std::move(rune_bare));
  auto rune_aid = std::make_unique<Item>(2268, 1);
  rune_aid->setType(cd.getItemTypeByServerId(2268));
  rune_aid->setCharges(3);
  rune_aid->setActionId(1506);
  t_stack->addItem(std::move(rune_aid));
  // Fluid container / splash flagged Stackable with liquid subtype > 1 + AID
  // must NEVER display "x<subtype>" in headerRightPill.
  auto fluid_aid = std::make_unique<Item>(2874, 3);
  fluid_aid->setType(cd.getItemTypeByServerId(2874));
  fluid_aid->setActionId(1507);
  t_stack->addItem(std::move(fluid_aid));
  auto splash_aid = std::make_unique<Item>(2886, 4);
  splash_aid->setType(cd.getItemTypeByServerId(2886));
  splash_aid->setActionId(1508);
  t_stack->addItem(std::move(splash_aid));

  // Container cases at (18,10,7)
  const Position p_cont{18, 10, 7};
  addGrass(map, cd, p_cont);
  auto *t_cont = map.getTile(p_cont);
  auto empty_plain = std::make_unique<Item>(2854);
  empty_plain->setType(cd.getItemTypeByServerId(2854));
  t_cont->addItem(std::move(empty_plain));
  auto empty_aid = std::make_unique<Item>(2854);
  empty_aid->setType(cd.getItemTypeByServerId(2854));
  empty_aid->setActionId(55);
  t_cont->addItem(std::move(empty_aid));
  auto bag_5 = std::make_unique<Item>(2854);
  bag_5->setType(cd.getItemTypeByServerId(2854));
  for (int i = 0; i < 5; ++i) {
    auto child = std::make_unique<Item>(3031, static_cast<uint16_t>(10 + i));
    child->setType(cd.getItemTypeByServerId(3031));
    bag_5->addContainerItem(std::move(child));
  }
  t_cont->addItem(std::move(bag_5));
  auto bag_exact = std::make_unique<Item>(18339);
  bag_exact->setType(cd.getItemTypeByServerId(18339));
  for (int i = 0; i < 32; ++i) {
    auto child = std::make_unique<Item>(3031, 1);
    child->setType(cd.getItemTypeByServerId(3031));
    bag_exact->addContainerItem(std::move(child));
  }
  t_cont->addItem(std::move(bag_exact));
  auto bag_40 = std::make_unique<Item>(11698);
  bag_40->setType(cd.getItemTypeByServerId(11698));
  for (int i = 0; i < 40; ++i) {
    auto child = std::make_unique<Item>(3031, 2);
    child->setType(cd.getItemTypeByServerId(3031));
    bag_40->addContainerItem(std::move(child));
  }
  t_cont->addItem(std::move(bag_40));

  const auto registry = MapCardRegistry::createDefaults();
  ViewSettings vs;
  vs.show_tooltips = true;
  vs.show_houses = true;
  vs.show_zones = true;
  vs.show_towns = true;
  vs.show_waypoints = true;
  MapCardRuntimeFlags flags;
  const MapCardRegion region{.floor = 7, .min_x = 0, .min_y = 0, .max_x = 40, .max_y = 40};

  // Tier 1: Macro (0.25f) -> compact header-only macro cards, ZERO item cards
  const auto macro_cards =
      collectAll(registry, map, &cd, vs, flags, region, MapCardZoomTier::Macro);
  require(!macro_cards.empty(), "Macro tier must emit macro cards");
  for (const auto &e : macro_cards) {
    require(e.provider_id != TileAttributeCardProvider::kProviderId,
            "Macro tier must NOT emit TileAttribute cards");
    require(e.card.leftFields.empty() && e.card.readableText.empty() &&
                e.card.spatialGrids.empty(),
            "Macro tier cards must be compact header-only (no body rows)");
  }

  // Tier 2: Item (0.50f) -> full macro detail rows, ZERO container grids, ZERO plain container cards
  const auto item_cards =
      collectAll(registry, map, &cd, vs, flags, region, MapCardZoomTier::Item);
  size_t item_tier_containers = 0u;
  for (const auto &e : item_cards) {
    require(e.card.spatialGrids.empty(),
            "Item tier must NOT emit container grids");
    if (e.anchor == p_cont && e.provider_id == TileAttributeCardProvider::kProviderId) {
      ++item_tier_containers;
      require(findField(e.card, "Action ID") != nullptr,
              "Only container WITH real attributes may emit at Item tier");
    }
    if (e.provider_id == HouseCardProvider::kProviderId ||
        e.provider_id == TownTempleCardProvider::kProviderId ||
        e.provider_id == WaypointCardProvider::kProviderId ||
        e.provider_id == ZoneCardProvider::kProviderId) {
      require(!e.card.leftFields.empty(),
              "Item tier must emit full detail rows on macro cards");
    }
  }
  require(item_tier_containers == 1u,
          "Item tier must suppress plain containers without attrs (only empty_aid shown)");

  // Tier 3: ContainerGrid (0.67f) -> full verification of all cards & rules
  const auto cards = collectAll(registry, map, &cd, vs, flags, region,
                                MapCardZoomTier::ContainerGrid);
  size_t wp_same_tile = 0, tp_count = 0, door_count = 0;
  size_t stack_aid_count = 0, charge_aid_count = 0, depot_count = 0;
  size_t fluid_aid_count = 0, splash_aid_count = 0;
  bool saw_unplaced = false, saw_house = false, saw_gh = false, saw_zone = false;
  bool saw_town = false, saw_ground = false, saw_scripted_door = false;
  bool saw_depot_resolved = false, saw_depot_undef = false, saw_depot_none = false;
  bool saw_book_norm = false, saw_desc_with_aid = false;
  size_t statue_count = 0;
  bool saw_empty_aid_plus20 = false, saw_5_plus15 = false, saw_exact32 = false,
       saw_40_plus28 = false;
  size_t container_cards = 0;

  for (const auto &e : cards) {
    require(isAsciiSafe(e.card.title) && isAsciiSafe(e.card.subtitle) &&
                isAsciiSafe(e.card.headerRightPill),
            "Card title/subtitle/headerRightPill must be ASCII-safe");
    for (const auto &f : e.card.leftFields) {
      require(isAsciiSafe(f.label) && isAsciiSafe(f.value),
              "Card field label/value must be ASCII-safe");
    }
    if (e.provider_id == WaypointCardProvider::kProviderId) {
      require(!e.interaction.hasPrimaryProperties() &&
                  e.interaction.copy_name == e.card.title &&
                  e.interaction.item_server_id == 0u &&
                  !e.interaction.jump_destination.has_value(),
              "Waypoint interaction metadata mismatch");
      if (e.card.title == "Unplaced") {
        saw_unplaced = true;
      }
      if (e.anchor == Position{10, 10, 7}) {
        ++wp_same_tile;
      }
    } else if (e.provider_id == TownTempleCardProvider::kProviderId) {
      require(!e.interaction.hasPrimaryProperties() &&
                  e.interaction.copy_name == e.card.title &&
                  e.interaction.item_server_id == 0u,
              "TownTemple interaction metadata mismatch");
      saw_town = (e.card.title == "Showcase City" &&
                  e.card.accent == TooltipCardAccent::TownTemple &&
                  findField(e.card, "Temple") != nullptr);
    } else if (e.provider_id == HouseCardProvider::kProviderId) {
      require(!e.interaction.hasPrimaryProperties() &&
                  e.interaction.copy_name == e.card.title &&
                  e.interaction.item_server_id == 0u,
              "House interaction metadata mismatch");
      if (e.card.title == "Oak Cottage") {
        saw_house = (e.card.headerBadge == TooltipHeaderBadge::House &&
                     findField(e.card, "Town") && findField(e.card, "Town")->value == "Showcase City" &&
                     findField(e.card, "Rent") && findField(e.card, "Rent")->value == "15,000 gp");
      } else if (e.card.title == "Crystal Guildhall") {
        saw_gh = (e.card.headerBadge == TooltipHeaderBadge::GuildHall &&
                  e.card.headerAccentOverride.has_value() &&
                  e.card.headerAccentOverride->r == 255u &&
                  e.card.headerAccentOverride->g == 122u &&
                  e.card.headerAccentOverride->b == 0u);
      }
    } else if (e.provider_id == ZoneCardProvider::kProviderId) {
      saw_zone = true;
      require(!e.interaction.hasPrimaryProperties() &&
                  e.interaction.copy_name == e.card.title &&
                  e.interaction.item_server_id == 0u,
              "Zone interaction metadata mismatch");
      require(e.card.accent == TooltipCardAccent::Zone &&
                  e.card.headerAccentOverride.has_value() &&
                  e.card.headerCustomBadge.has_value() &&
                  e.card.headerCustomBadge->fullLabel == "zone" &&
                  e.card.headerCustomBadge->shortLabel == "z",
              "Zone card must carry dynamic RGB accent and zone/z badge");
      const auto *tot = findField(e.card, "Total");
      require(tot && tot->value == "3 sqm (2 areas)",
              "Zone card must report total sqm and cluster area count");
    } else if (e.provider_id == TileAttributeCardProvider::kProviderId) {
      require(!e.card.leftFields.empty() || !e.card.readableText.empty() ||
                  !e.card.spatialGrids.empty(),
              "TileAttributeCardProvider must never emit zero-body cards");
      require(e.interaction.hasPrimaryProperties() &&
                  e.interaction.properties_target.kind ==
                      Properties::PropertyTargetKind::Item &&
                  e.interaction.properties_target.pos == e.anchor &&
                  e.interaction.properties_target.instance_id != 0u &&
                  e.interaction.item_server_id == e.card.headerItemId &&
                  e.interaction.copy_name == e.card.title,
              "TileAttribute interaction metadata mismatch");
      if (e.card.headerItemId == 410u) {
        require(e.interaction.properties_target.instance_id == ground_instance_id &&
                    e.interaction.item_client_id == 410u &&
                    !e.interaction.jump_destination.has_value(),
                "Ground interaction target/id mismatch");
        saw_ground = (findField(e.card, "Action ID") && findField(e.card, "Unique ID"));
      } else if (e.card.headerItemId == 1628u) {
        ++door_count;
        saw_scripted_door = (e.card.accent == TooltipCardAccent::Door &&
                             findField(e.card, "Door ID") &&
                             findField(e.card, "Door ID")->value == "8" &&
                             findField(e.card, "Action ID") &&
                             findField(e.card, "House") == nullptr);
      } else if (e.card.headerItemId == 3497u || e.card.headerItemId == 3502u) {
        ++depot_count;
        require(e.card.accent == TooltipCardAccent::Depot &&
                    e.card.spatialGrids.empty(),
                "Depot/Locker card must use Depot accent and NEVER emit a container grid");
        const auto *tf = findField(e.card, "Town");
        if (tf && tf->value == "Showcase City (#1)") {
          saw_depot_resolved = true;
        }
        if (tf && tf->value == "Undefined (#99)") {
          saw_depot_undef = true;
        }
        if (tf && tf->value == "No Town" && e.card.headerItemId == 3502u) {
          saw_depot_none = true;
        }
      } else if (e.card.headerItemId == 2821u) {
        require(e.interaction.properties_target.instance_id == book_instance_id &&
                    e.interaction.item_client_id == 2821u,
                "Book interaction instance_id/client_id mismatch");
        saw_book_norm = (e.card.accent == TooltipCardAccent::Text &&
                         e.card.readableText == "Hello\nWorld\n!" &&
                         e.card.maxReadableTextLines == 12u &&
                         findField(e.card, "Description") == nullptr);
      } else if (e.card.headerItemId == 2027u) {
        ++statue_count;
        saw_desc_with_aid = (findField(e.card, "Action ID") != nullptr &&
                             findField(e.card, "Action ID")->value == "1400" &&
                             findField(e.card, "Description") == nullptr);
      } else if (e.card.headerItemId == 1949u) {
        require(e.interaction.jump_destination.has_value() &&
                    e.interaction.jump_destination->isValid(),
                "Teleport interaction must carry valid jump_destination");
        ++tp_count;
      } else if (e.card.headerItemId == 3031u) {
        throw std::runtime_error("Bare stackable gold coin (3031) must never emit card");
      } else if (e.card.headerItemId == 3043u) {
        ++stack_aid_count;
        require(e.card.subtitle.empty() &&
                    e.card.headerRightPill == "#3043 x5" &&
                    findField(e.card, "Count") == nullptr &&
                    findField(e.card, "Action ID") != nullptr,
                "Stackable with AID must show '#3043 x5' in headerRightPill with empty subtitle and omit Count body row");
      } else if (e.card.headerItemId == 2268u) {
        ++charge_aid_count;
        require(findField(e.card, "Action ID") != nullptr &&
                    findField(e.card, "Charges") != nullptr,
                "Only charged rune with real AID may emit card");
      } else if (e.card.headerItemId == 2874u) {
        ++fluid_aid_count;
        require(e.card.headerRightPill == "#2874" &&
                    findField(e.card, "Action ID") != nullptr,
                "Fluid container with AID must NOT show x<subtype> in headerRightPill");
      } else if (e.card.headerItemId == 2886u) {
        ++splash_aid_count;
        require(e.card.headerRightPill == "#2886" &&
                    findField(e.card, "Action ID") != nullptr,
                "Splash with AID must NOT show x<subtype> in headerRightPill");
      } else if (e.anchor == p_cont) {
        ++container_cards;
        require(e.card.spatialGrids.size() == 1u,
                "Non-suppressed container card at ContainerGrid tier must have 1 grid");
        const auto &slots = e.card.spatialGrids[0].slots;
        if (e.card.headerItemId == 2854u && findField(e.card, "Action ID")) {
          saw_empty_aid_plus20 = (slots.size() == 1u &&
                                  slots[0].overflowCount == 20u &&
                                  slots[0].overflowStyle == TooltipOverflowStyle::PrefixPlus);
        } else if (e.card.headerItemId == 2854u) {
          saw_5_plus15 = (slots.size() == 6u && slots[0].stackCount == 10u &&
                          slots[5].overflowCount == 15u &&
                          slots[5].overflowStyle == TooltipOverflowStyle::PrefixPlus);
        } else if (e.card.headerItemId == 18339u) {
          saw_exact32 = (slots.size() == 32u && slots.back().overflowCount == 0u);
        } else if (e.card.headerItemId == 11698u) {
          saw_40_plus28 = (slots.size() == 33u && slots[32].overflowCount == 28u &&
                           slots[32].overflowStyle == TooltipOverflowStyle::PrefixPlus);
        }
      }
    }
  }

  require(!saw_unplaced, "(0,0,0) unplaced waypoint must not emit card");
  require(wp_same_tile == 2u, "Two waypoints on identical tile must emit 2 separate cards");
  require(saw_town, "TownTemple card mismatch");
  require(saw_house && saw_gh, "House / GuildHall card mismatch");
  require(saw_zone, "Zone card missing");
  require(saw_ground, "Ground AID/UID card missing");
  require(door_count == 1u && saw_scripted_door,
          "Bare door_id must be suppressed; scripted door must omit House row");
  require(depot_count == 3u && saw_depot_resolved && saw_depot_undef && saw_depot_none,
          "Depot/Locker Town formatting mismatch (Name (#id) / Undefined (#id) / No Town)");
  require(saw_book_norm, "Book CRLF normalization must omit Description field");
  require(statue_count == 1u && saw_desc_with_aid,
          "Description alone must emit NO card; AID + Description must omit Description field");
  require(tp_count == 3u, "Teleports to {0,10,7}, {10,0,7}, and {0,0,7} must all emit");
  require(stack_aid_count == 1u, "Only stackable with real AID must emit");
  require(charge_aid_count == 1u, "Only charged rune with real AID must emit");
  require(fluid_aid_count == 1u && splash_aid_count == 1u,
          "Fluid and splash items with AID must emit without x<subtype>");
  require(container_cards == 4u, "Empty plain container must be suppressed (4 of 5 emitted)");
  require(saw_empty_aid_plus20, "Empty container with AID must show +20 slot");
  require(saw_5_plus15, "5-of-20 container must show 5 items + +15");
  require(saw_exact32, "32-of-32 container must show 32 slots with no overflow");
  require(saw_40_plus28, "40-of-60 container must show 32 items + +28");
}

void testTfsZonesAndActionToggles() {
  ChunkedMap tfs_map;
  tfs_map.createNew(64, 64, 1098, toRawOtbmVersion(OtbmVersion::V2), 3, 57);
  tfs_map.setFormatProfile(MapFormatProfile{
      .server_family = ServerFamily::Tfs,
      .otbm_version = OtbmVersion::V2,
      .zone_system_id = std::string(ZoneSystems::kTfs),
  });
  tfs_map.setZoneStore(std::make_unique<TfsZoneStore>());
  tfs_map.getTfsZoneStore()->addZoneId(Position{5, 5, 7}, 42);

  const auto registry = MapCardRegistry::createDefaults();
  ViewSettings vs;
  vs.show_tooltips = false;
  vs.show_houses = true;
  vs.show_zones = false; // Zone cards must be decoupled from Shift+Z wash toggle
  vs.show_towns = true;
  vs.show_waypoints = true;
  tfs_map.addTown(1, "TfsTown", Position{5, 5, 7});
  MapCardRuntimeFlags flags;
  const MapCardRegion region{.floor = 7, .min_x = 0, .min_y = 0, .max_x = 20, .max_y = 20};

  require(collectAll(registry, tfs_map, nullptr, vs, flags, region,
                     MapCardZoomTier::ContainerGrid)
              .empty(),
          "Master Switch SHOW_TOOLTIPS=OFF must mute ALL 5 map card providers");
  require(registry.computeEnabledMask(tfs_map, vs, flags,
                                      MapCardZoomTier::ContainerGrid) == 0u,
          "computeEnabledMask must return 0 when SHOW_TOOLTIPS is OFF");

  vs.show_tooltips = true;
  const auto all_on =
      collectAll(registry, tfs_map, nullptr, vs, flags, region, MapCardZoomTier::ContainerGrid);
  require(std::ranges::any_of(all_on, [](const MapCardEntry &e) {
            return e.provider_id == ZoneCardProvider::kProviderId &&
                   e.card.title == "Zone 42" && e.card.subtitle.empty() &&
                   e.card.headerRightPill == "#42";
          }),
          "TFS zone card must emit with fallback 'Zone 42' title even when show_zones is OFF");

  flags.show_as_minimap = true;
  require(collectAll(registry, tfs_map, nullptr, vs, flags, region,
                     MapCardZoomTier::ContainerGrid)
              .empty(),
          "show_as_minimap must suppress ALL map card providers");

  ChunkedMap unzoned;
  unzoned.createNew(64, 64, 1098, toRawOtbmVersion(OtbmVersion::V2), 3, 57);
  unzoned.setFormatProfile(MapFormatProfile{.zone_system_id = ""});
  const auto *zone_prov = registry.findProvider(ZoneCardProvider::kProviderId);
  require(zone_prov && !zone_prov->isEnabled(unzoned, vs, MapCardRuntimeFlags{}),
          "Unzoned map must disable ZoneCardProvider");

  require(kViewOverlayToggleBindings.size() == 5u, "Expected 5 toggle bindings");
  require(findViewOverlayToggleBinding(Domain::Actions::SHOW_TOOLTIPS) != nullptr,
          "SHOW_TOOLTIPS binding missing");
  require(findViewOverlayToggleBinding("UNKNOWN_ACTION") == nullptr,
          "Unknown action must return nullptr");
  vs.show_tooltips = false;
  require(handleViewOverlayToggleAction(Domain::Actions::SHOW_TOOLTIPS, vs) && vs.show_tooltips,
          "handleViewOverlayToggleAction must toggle SHOW_TOOLTIPS");
  require(!handleViewOverlayToggleAction("NO_SUCH_ACTION", vs),
          "Unknown action must return false");
}

} // namespace

TME_TEST_MAIN(MapCardModelTests) try {
  MapCardFilterCases::runAll();
  testAllCategoriesProgressiveLodAndPolishRules();
  testTfsZonesAndActionToggles();
  std::cout << "MapCardModelTests PASSED\n";
  return 0;
} catch (const std::exception &e) {
  std::cerr << "MapCardModelTests FAILED: " << e.what() << '\n';
  return 1;
}
