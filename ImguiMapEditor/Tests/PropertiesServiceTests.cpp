#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/WallNode.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/Creature.h"
#include "Domain/FluidColorMap.h"
#include "Domain/FormatRules.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/MapPropertyService.h"
#include "Services/Properties/PropertyApplier.h"
#include "Services/Properties/PropertyCapabilityResolver.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/PropertyTargetResolver.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/Selection/SelectionService.h"
#include "Tests/PropertiesServiceTestFixture.h"
#include "Utils/PositionParser.h"
#include <cstdint>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Services;
using namespace MapEditor::Services::Properties;
using namespace MapEditor::Services::Selection;
using PropertiesServiceTestSupport::MockDocumentSession;
using PropertiesServiceTestSupport::PropertyServiceCatalog;
using PropertiesServiceTestSupport::require;

static_assert(kMaxOtbmTextLength == 0xFFFEu,
              "kMaxOtbmTextLength must match OTBM u16 string payload ceiling");
static_assert(kMaxItemTier == 255u,
              "kMaxItemTier must match OTBM uint8_t tier ceiling");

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
  require(parsePositionString("99, 200, 7", {.max_width = 100, .max_height = 300}) ==
              Position{99, 200, 7},
          "x < max_width in bounds");
}

void testTargetResolver(const PropertyServiceCatalog &cat) {
  using Domain::Selection::SelectionEntry;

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
              map, nullptr, p1,
              {.show_spawns = true,
               .show_creatures = true,
               .item_store = &cat.store})
                  .kind == PropertyTargetKind::Spawn,
          "fallback picks visible spawn");
  require(PropertyTargetResolver::resolveForTileOpen(
              map, nullptr, p1,
              {.show_spawns = false,
               .show_creatures = true,
               .item_store = &cat.store})
                  .kind == PropertyTargetKind::Creature,
          "fallback picks visible creature");
  const auto top_tgt = PropertyTargetResolver::resolveForTileOpen(
      map, nullptr, p1,
      {.show_spawns = false,
       .show_creatures = false,
       .item_store = &cat.store});
  require(top_tgt.kind == PropertyTargetKind::Item &&
              top_tgt.instance_id == t1->getItem(2)->getInstanceId(),
          "fallback picks OnTop item");

  // Explicit single-entity selection beats visible Spawn/Creature
  sel.selectItem(&map, p1, 1);
  const auto exp_tgt = PropertyTargetResolver::resolveForTileOpen(
      map, &sel, p1,
      {.show_spawns = true,
       .show_creatures = true,
       .pixel_perfect_active = true,
       .item_store = &cat.store});
  require(exp_tgt.kind == PropertyTargetKind::Item &&
              exp_tgt.instance_id == t1->getItem(1)->getInstanceId(),
          "explicit single-item selection honored over spawn/creature");

  // resolveFromSelectionEntry (Ground, Item, Creature, Spawn, out-of-range, invalid)
  const auto r_gnd = PropertyTargetResolver::resolveFromSelectionEntry(
      map, SelectionEntry::forGround(p1, 100));
  const auto r_it1 = PropertyTargetResolver::resolveFromSelectionEntry(
      map, SelectionEntry::forItem(p1, 1u, 200));
  const auto r_cr = PropertyTargetResolver::resolveFromSelectionEntry(
      map, SelectionEntry::forCreature(p1));
  const auto r_sp = PropertyTargetResolver::resolveFromSelectionEntry(
      map, SelectionEntry::forSpawn(p1));
  const auto r_bad_idx = PropertyTargetResolver::resolveFromSelectionEntry(
      map, SelectionEntry::forItem(p1, 99u, 200));
  const auto r_inv = PropertyTargetResolver::resolveFromSelectionEntry(
      map, SelectionEntry::invalid());
  require(r_gnd.kind == PropertyTargetKind::Item &&
              r_gnd.instance_id == t1->getGround()->getInstanceId() &&
              r_it1.kind == PropertyTargetKind::Item &&
              r_it1.instance_id == t1->getItem(1)->getInstanceId() &&
              r_cr.kind == PropertyTargetKind::Creature &&
              r_cr.instance_id == t1->getCreature()->getInstanceId() &&
              r_sp.kind == PropertyTargetKind::Spawn &&
              r_sp.instance_id == t1->getSpawn()->getInstanceId() &&
              !r_bad_idx.isValid() && !r_inv.isValid(),
          "resolveFromSelectionEntry must resolve Ground, Item, Creature, Spawn and reject invalid entries");

  // BORDER_IS_GROUND multi-entry (Ground + border only) -> GroundWithBorders & enabled Properties
  sel.clear();
  sel.selectGroundAndBorders(&map, p2, true);
  require(sel.getEntriesAt(p2).size() == 2u &&
              PropertyTargetResolver::classifyTileSelection(*t2, sel,
                                                            &cat.store) ==
                  TileSelectionClassification::GroundWithBorders,
          "BORDER_IS_GROUND must classify as GroundWithBorders");
  const auto ctx = PropertyTargetResolver::resolveContextMenuCapability(
      map, &sel, p2, {.item_store = &cat.store});
  require(ctx.can_open_properties &&
              ctx.properties_target.instance_id ==
                  t2->getGround()->getInstanceId(),
          "right-click Properties must be enabled on BORDER_IS_GROUND tile");

  // Multi-tile selection: right-click disables Properties; double-click preserves multi-selection
  sel.selectGround(&map, p1);
  require(sel.getUniqueTileCount() == 2u &&
              !PropertyTargetResolver::resolveContextMenuCapability(
                   map, &sel, p2, {.item_store = &cat.store})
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
              map, nullptr, Position{10, 10, 6},
              {.show_all_floors = true, .item_store = &cat.store})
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
  const auto nested = PropertyTargetResolver::resolveByInstanceId(
      map, p2, live_coin->getInstanceId());
  require(nested.isNestedContainerItem() && nested.container_path.size() == 2u &&
              nested.container_path[0] == live_bp->getInstanceId() &&
              nested.container_path[1] == live_bag->getInstanceId(),
          "resolveByInstanceId must record container_path");
}

void testCapabilityResolver(const PropertyServiceCatalog &cat) {
  ChunkedMap map;
  map.createNew(64, 64, 1340, toRawOtbmVersion(OtbmVersion::V4), 3, 60);
  Tile *house_tile = map.getOrCreateTile({5, 5, 7});
  house_tile->setHouseId(1);
  Tile *wild_tile = map.getOrCreateTile({6, 5, 7});

  // Depot + Container coexist
  auto depot = cat.makeItem(300);
  const auto d_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *depot, wild_tile, &cat.store, map.getVersion());
  require(d_caps.is_depot && d_caps.is_container &&
              d_caps.container_volume == 30u &&
              PropertyCapabilityResolver::resolveModalDisplayTitle(d_caps) ==
                  "Depot Properties",
          "Depot + Container orthogonal capabilities");

  // Charges precedence 65500 / 250 / 100 + splash excludes stackable
  require(PropertyCapabilityResolver::resolveItemCapabilities(
              *cat.makeItem(200), wild_tile, &cat.store, map.getVersion())
                  .max_count_or_charges == 100u,
          "stackable max 100");
  require(PropertyCapabilityResolver::resolveItemCapabilities(
              *cat.makeItem(201), wild_tile, &cat.store, map.getVersion())
                  .max_count_or_charges == 250u,
          "ClientCharges max 250");
  require(PropertyCapabilityResolver::resolveItemCapabilities(
              *cat.makeItem(202), wild_tile, &cat.store, map.getVersion())
                  .max_count_or_charges == 65500u,
          "extra_chargeable max 65500");
  const auto s_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *cat.makeItem(203), wild_tile, &cat.store, map.getVersion());
  require(s_caps.is_splash && !s_caps.is_stackable &&
              PropertyCapabilityResolver::resolveModalDisplayTitle(s_caps) ==
                  "Splash Properties",
          "splash excludes stackable");

  // Rotate-to variants cycle (900 -> 901 -> 902 -> 900) and self-cycle exclusion
  require(PropertyCapabilityResolver::resolveItemCapabilities(
              *cat.makeItem(900), wild_tile, &cat.store, map.getVersion())
                  .rotate_variants == std::vector<uint16_t>({900u, 901u, 902u}),
          "rotate_variants must collect full rotateTo cycle");
  require(PropertyCapabilityResolver::resolveItemCapabilities(
              *cat.makeItem(910), wild_tile, &cat.store, map.getVersion())
                  .rotate_variants.empty(),
          "1-item self-rotate must not populate rotate_variants");
  require(PropertyCapabilityResolver::resolveItemCapabilities(
              *cat.makeItem(34082), wild_tile, &cat.store, map.getVersion())
                  .rotate_variants.empty(),
          "non-rotatable item must have empty rotate_variants");

  // WriteOnce capability flag
  const auto scroll_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *cat.makeItem(401), wild_tile, &cat.store, map.getVersion());
  require(scroll_caps.writable_once && !scroll_caps.can_write_text &&
              scroll_caps.can_read_text && scroll_caps.shows_text_section,
          "WriteOnce capability flag must resolve cleanly");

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
  require(checkDoor(800, house_tile).door_id_editable &&
              !checkDoor(800, wild_tile).door_id_editable,
          "normal door editable only on house tile");
  require(!checkDoor(802, house_tile).is_real_door &&
              !checkDoor(802, house_tile).door_id_editable,
          "Archway excluded from real door");
  require(!checkDoor(803, house_tile).is_real_door &&
              !checkDoor(803, house_tile).door_id_editable,
          "Window excluded from real door");
  require(!checkDoor(804, house_tile).is_real_door &&
              !checkDoor(804, house_tile).door_id_editable,
          "HatchWindow excluded from real door");

  // OTBM/OTB version gates for Tier and Podium (including 15.25 Protobuf 4.4)
  const ChunkedMap::MapVersion v4_360{toRawOtbmVersion(OtbmVersion::V4), 1340, 3, 60};
  const ChunkedMap::MapVersion v4_359{toRawOtbmVersion(OtbmVersion::V4), 1280, 3, 59};
  const ChunkedMap::MapVersion v5_360{toRawOtbmVersion(OtbmVersion::V5), 1400, 3, 60};
  const ChunkedMap::MapVersion v4_proto{toRawOtbmVersion(OtbmVersion::V4), 1525, 4, 4};
  const ChunkedMap::MapVersion v5_proto{toRawOtbmVersion(OtbmVersion::V5), 1525, 4, 4};

  auto sword = cat.makeItem(700);
  auto soulcutter = cat.makeItem(34082);
  auto podium = cat.makeItem(600);
  require(PropertyCapabilityResolver::resolveItemCapabilities(*sword, wild_tile, &cat.store, v4_360).supports_tier &&
              !PropertyCapabilityResolver::resolveItemCapabilities(*sword, wild_tile, &cat.store, v4_359).supports_tier &&
              !PropertyCapabilityResolver::resolveItemCapabilities(*sword, wild_tile, &cat.store, v5_360).supports_tier,
          "OTBM/OTB tier gates");
  const auto sc_v4 = PropertyCapabilityResolver::resolveItemCapabilities(
      *soulcutter, wild_tile, &cat.store, v4_proto);
  const auto sc_v5 = PropertyCapabilityResolver::resolveItemCapabilities(
      *soulcutter, wild_tile, &cat.store, v5_proto);
  require(sc_v4.classification == 4u && sc_v4.supports_tier && !sc_v4.tier_omitted_by_format &&
              sc_v5.classification == 4u && !sc_v5.supports_tier && sc_v5.tier_omitted_by_format,
          "Protobuf 4.4 OTBM v4 enables Forge Tier while OTBM v5 hides it");

  const auto pod_v4 = PropertyCapabilityResolver::resolveItemCapabilities(
      *podium, wild_tile, &cat.store, v4_proto);
  const auto pod_v5 = PropertyCapabilityResolver::resolveItemCapabilities(
      *podium, wild_tile, &cat.store, v5_proto);
  require(pod_v4.is_podium && !pod_v4.podium_omitted_by_format &&
              PropertyCapabilityResolver::resolveModalDisplayTitle(pod_v4) == "Podium Properties" &&
              !pod_v5.is_podium && pod_v5.podium_omitted_by_format &&
              PropertyCapabilityResolver::resolveModalDisplayTitle(pod_v5) == "Item Properties",
          "OTBM V5 podium omission hides podium completely");

  // OTBM v5 edit planning silently ignores omitted podium/tier while preserving AID
  const auto pod_v5_plan = PropertyPlanner::planItemEditForItem(
      *podium, pod_v5, {.action_id = 3333, .podium = PodiumData{.look_type = 134}});
  require(pod_v5_plan.has_changes && !pod_v5_plan.update_podium &&
              pod_v5_plan.action_id == 3333u,
          "OTBM v5 podium edit must ignore podium outfit and apply AID cleanly");
  const auto tier_v5_plan = PropertyPlanner::planItemEditForItem(
      *soulcutter, sc_v5, {.action_id = 4444, .tier = 5});
  require(tier_v5_plan.has_changes && !tier_v5_plan.update_tier &&
              tier_v5_plan.action_id == 4444u,
          "OTBM v5 weapon edit must ignore tier and apply AID cleanly");

  // EffectiveFormatRules-driven capabilities across Canary/Crystal/TFS/SRV (P0-03/05/07)
  const MapFormatProfile canary_attr_v5{
      .server_family = ServerFamily::Canary,
      .otbm_version = OtbmVersion::V5,
      .use_attribute_map = true,
      .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
      .fluid_mapping = FluidMapping::Canary,
  };
  const auto rules_canary_attr = resolveFormatRules(canary_attr_v5, nullptr, 4, 4);
  const auto pod_canary_v5 = PropertyCapabilityResolver::resolveItemCapabilities(
      *podium, wild_tile, &cat.store, rules_canary_attr);
  const auto sc_canary_v5 = PropertyCapabilityResolver::resolveItemCapabilities(
      *soulcutter, wild_tile, &cat.store, rules_canary_attr);
  require(pod_canary_v5.is_podium && !pod_canary_v5.podium_omitted_by_format &&
              pod_canary_v5.podium_supports_look_type_ex &&
              pod_canary_v5.default_podium_direction == 2u &&
              pod_canary_v5.fluid_mapping == FluidMapping::Canary &&
              sc_canary_v5.supports_tier && !sc_canary_v5.tier_omitted_by_format,
          "Canary use_attribute_map=true unlocks Podium+LookTypeEx+South and Tier across V5");

  MapFormatProfile crystal_strict = canary_attr_v5;
  crystal_strict.use_attribute_map = false;
  const auto pod_crystal = PropertyCapabilityResolver::resolveItemCapabilities(
      *podium, wild_tile, &cat.store, resolveFormatRules(crystal_strict, nullptr, 4, 4));
  require(!pod_crystal.is_podium && pod_crystal.podium_omitted_by_format &&
              !pod_crystal.podium_omitted_reason.empty() &&
              !pod_crystal.podium_supports_look_type_ex &&
              pod_crystal.default_podium_direction == 2u &&
              pod_crystal.fluid_mapping == FluidMapping::Canary,
          "Canary strict (Crystal) disables podium with explanation and keeps Canary fluid mapping");

  ClientVersion tfs860;
  tfs860.setVersion(860);
  tfs860.setDataSource(ItemDataSource::OTB);
  const MapFormatProfile tfs_prof{.server_family = ServerFamily::Tfs,
                                  .otbm_version = OtbmVersion::V3,
                                  .fluid_mapping = FluidMapping::Tfs};
  const auto pod_tfs860 = PropertyCapabilityResolver::resolveItemCapabilities(
      *podium, wild_tile, &cat.store, resolveFormatRules(tfs_prof, &tfs860, 3, 20));
  require(!pod_tfs860.is_podium && pod_tfs860.podium_omitted_by_format &&
              !pod_tfs860.podium_omitted_reason.empty() &&
              !pod_tfs860.podium_supports_look_type_ex &&
              pod_tfs860.default_podium_direction == 0u &&
              pod_tfs860.fluid_mapping == FluidMapping::Tfs,
          "TFS < 1097 disables podium with explanation and uses North/Tfs fluid mapping");

  ChunkedMap canary_map;
  canary_map.createNew(32, 32, 1525, toRawOtbmVersion(OtbmVersion::V6), 4, 4);
  canary_map.setFormatProfile(canary_attr_v5);
  const auto pod_from_map = PropertyCapabilityResolver::resolveItemCapabilities(
      *podium, wild_tile, &cat.store, canary_map);
  require(pod_from_map.is_podium && pod_from_map.podium_supports_look_type_ex &&
              pod_from_map.default_podium_direction == 2u,
          "ChunkedMap overload resolves EffectiveFormatRules from map profile");
}

void testItemPlannerApplierAndEntityInvariants(
    const PropertyServiceCatalog &cat) {
  ChunkedMap map;
  map.createNew(64, 64, 1340, toRawOtbmVersion(OtbmVersion::V4), 3, 60);
  ClientDataService client;
  client.getMutableItemDefinitionStore().setItems(cat.store.getItemTypes());
  MockDocumentSession doc(map, &client);

  const Position pos{8, 8, 7};
  Tile *tile = map.getOrCreateTile(pos);
  tile->setGround(cat.makeItem(100));

  // Charges sync, V4 mirrored generic key cleanup, no-op skip, charges=0 -> subtype=1
  auto rune = cat.makeItem(201);
  for (std::string_view k : {"aid", "uid", "tier", "charges"}) {
    rune->setGenericAttribute(k, int64_t{99999});
  }
  rune->setGenericAttribute("text", std::string("stale"));
  rune->setGenericAttribute("desc", std::string("stale"));
  rune->setGenericAttribute("custom_quest", int64_t{42});
  tile->addItem(std::move(rune));

  const PropertyTarget rune_tgt{PropertyTargetKind::Item, pos,
                                tile->getItem(0)->getInstanceId(), {}};
  const auto rune_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *tile->getItem(0), tile, &cat.store, map.getVersion());

  const auto p15 = PropertyPlanner::planItemEdit(
      map, rune_tgt, rune_caps, {.action_id = 150, .charges = 15});
  require(PropertyApplier::applyItemEdit(doc, doc, p15).applied &&
              doc.notifyCalls() == 1u &&
              doc.lastMutated() == std::vector<Position>{pos},
          "applyItemEdit notifies mutated tiles");
  const Item *live_rune = tile->getItem(0);
  require(live_rune->getActionId() == 150u && live_rune->getCharges() == 15u &&
              live_rune->getSubtype() == 15u &&
              !live_rune->hasGenericAttribute("aid") &&
              !live_rune->hasGenericAttribute("uid") &&
              !live_rune->hasGenericAttribute("text") &&
              !live_rune->hasGenericAttribute("desc") &&
              !live_rune->hasGenericAttribute("tier") &&
              !live_rune->hasGenericAttribute("charges") &&
              live_rune->hasGenericAttribute("custom_quest"),
          "charges=15 sync & V4 mirrored key cleanup");

  const size_t h_before = doc.getHistoryManager().entryCount();
  const auto noop = PropertyPlanner::planItemEdit(
      map, rune_tgt, rune_caps, PropertyPlanner::readItemProperties(*live_rune));
  require(!noop.has_changes &&
              !PropertyApplier::applyItemEdit(doc, doc, noop).applied &&
              doc.getHistoryManager().entryCount() == h_before &&
              doc.notifyCalls() == 1u,
          "no-op skips history and notifications");

  const auto clr = PropertyPlanner::planItemEdit(
      map, rune_tgt, rune_caps, {.action_id = 150, .charges = 0});
  require(PropertyApplier::applyItemEdit(doc, doc, clr).applied &&
              live_rune->getCharges() == 0u && live_rune->getSubtype() == 1u,
          "charges=0 must synchronize subtype=1");

  // Rotate-to server_id commit + ItemType re-resolution + unlisted rejection + 1-step Undo
  tile->addItem(cat.makeItem(900));
  const PropertyTarget chair_tgt{PropertyTargetKind::Item, pos,
                                 tile->getItem(1)->getInstanceId(), {}};
  const auto chair_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *tile->getItem(1), tile, &cat.store, map.getVersion());
  ItemPropertyEdit rot_edit = PropertyPlanner::readItemProperties(*tile->getItem(1));
  require(rot_edit.server_id == 900u, "readItemProperties must capture server_id");
  rot_edit.server_id = 700u;
  require(!PropertyPlanner::planItemEdit(map, chair_tgt, chair_caps, rot_edit,
                                         &cat.store)
               .has_changes,
          "server_id outside rotate_variants must be ignored");
  rot_edit.server_id = 902u;
  const auto rot_plan = PropertyPlanner::planItemEdit(map, chair_tgt, chair_caps,
                                                      rot_edit, &cat.store);
  require(rot_plan.has_changes && rot_plan.update_server_id &&
              rot_plan.server_id == 902u &&
              PropertyApplier::applyItemEdit(doc, doc, rot_plan).applied &&
              tile->getItem(1)->getServerId() == 902u &&
              tile->getItem(1)->getType() != nullptr &&
              tile->getItem(1)->getType()->name == "chair s" &&
              !doc.undo().empty() && tile->getItem(1)->getServerId() == 900u &&
              tile->getItem(1)->getType()->name == "chair n",
          "Rotate-to edit must update server_id, re-resolve ItemType, and undo in 1 step");

  // Creature self-assign vs copy instance_id + applyCreatureEdit
  tile->setCreature(std::make_unique<Creature>("Dragon", 60, 2, false));
  tile->setSpawn(std::make_unique<Spawn>(pos, 5));
  Creature *cr = tile->getCreature();
  Spawn *sp = tile->getSpawn();
  const uint64_t cr_id = cr->getInstanceId(), sp_id = sp->getInstanceId();
  *cr = static_cast<const Creature &>(*cr);
  *sp = static_cast<const Spawn &>(*sp);
  require(cr->getInstanceId() == cr_id && Creature(*cr).getInstanceId() == 0u &&
              sp->getInstanceId() == sp_id && Spawn(*sp).getInstanceId() == 0u,
          "Creature/Spawn self-assignment must preserve instance_id; copy resets to 0");
  const PropertyTarget cr_tgt{PropertyTargetKind::Creature, pos, cr_id, {}};
  require(PropertyApplier::applyCreatureEdit(
              doc, doc,
              PropertyPlanner::planCreatureEdit(
                  map, cr_tgt, {.spawn_time = 120, .direction = 1}))
                  .applied &&
              tile->getCreature()->spawn_time == 120 &&
              tile->getCreature()->direction == 1,
          "applyCreatureEdit");

  // Zero-alloc traversal/rejection + unset teleport/podium AID-only no-materialize
  tile->addItem(cat.makeItem(700)); // idx 2: plain sword
  tile->addItem(cat.makeItem(500)); // idx 3: unset teleport
  tile->addItem(cat.makeItem(600)); // idx 4: fresh podium
  tile->addItem(cat.makeItem(400)); // idx 5: writable book
  tile->addItem(cat.makeItem(402)); // idx 6: readable-only sign
  auto pre = cat.makeItem(700);
  pre->setText("Preexisting OTBM text");
  tile->addItem(std::move(pre));    // idx 7: item with preexisting text

  const Item *plain = tile->getItem(2);
  const auto plain_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *plain, tile, &cat.store, map.getVersion());
  require(!plain->hasExtendedAttributes() &&
              PropertyPlanner::findItemByInstanceId(map, pos, 999999ULL) == nullptr &&
              !plain->hasExtendedAttributes(),
          "Lookup miss must not allocate ExtendedAttributes on plain item");
  require(!PropertyPlanner::planItemEdit(
               map, {PropertyTargetKind::Item, pos, plain->getInstanceId()},
               plain_caps, {.text = "ignored", .teleport_dest = pos, .door_id = 9})
               .has_changes &&
              !plain->hasExtendedAttributes(),
          "Rejected non-applicable edits must not allocate ExtendedAttributes");

  const Item *tp = tile->getItem(3);
  const auto tp_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *tp, tile, &cat.store, map.getVersion());
  require(PropertyApplier::applyItemEdit(
              doc, doc, PropertyPlanner::planItemEdit(
                            map, {PropertyTargetKind::Item, pos, tp->getInstanceId()},
                            tp_caps, {.action_id = 4001})).applied &&
              tp->getTeleportDestination() == nullptr,
          "Editing AID on unset teleport must not materialize (0,0,0)");

  const Item *pod = tile->getItem(4);
  const auto pod_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *pod, tile, &cat.store, map.getVersion());
  const PropertyTarget pod_tgt{PropertyTargetKind::Item, pos, pod->getInstanceId()};
  require(PropertyApplier::applyItemEdit(
              doc, doc, PropertyPlanner::planItemEdit(
                            map, pod_tgt, pod_caps, {.action_id = 3001})).applied &&
              !pod->hasPodiumOutfit(),
          "Editing AID on fresh podium must not materialize PodiumData");

  // PodiumData::look_type_ex round-trips through clampPodiumData, plan, apply & undo/redo
  const PodiumData ex_pod{.direction = 2u, .show_platform = true, .show_outfit = false,
                          .show_mount = false, .look_type = 0u, .look_type_ex = 35105u};
  require(PropertyApplier::applyItemEdit(
              doc, doc, PropertyPlanner::planItemEdit(
                            map, pod_tgt, pod_caps, {.action_id = 3001, .podium = ex_pod}))
                  .applied &&
              pod->getPodiumData() != nullptr &&
              pod->getPodiumData()->look_type_ex == 35105u &&
              PropertyPlanner::readItemProperties(*pod).podium.has_value() &&
              PropertyPlanner::readItemProperties(*pod).podium->look_type_ex == 35105u &&
              !doc.undo().empty() && !tile->getItem(4)->hasPodiumOutfit() &&
              !doc.redo().empty() && tile->getItem(4)->getPodiumData()->look_type_ex == 35105u,
          "Podium look_type_ex must survive readItemProperties/plan/apply and undo/redo");

  // Lossless >4096B text, readable-only sign, and clearing preexisting text
  const std::string huge_text = std::string(4300, 'T') + "\nEnd";
  const Item *book = tile->getItem(5);
  require(PropertyApplier::applyItemEdit(
              doc, doc,
              PropertyPlanner::planItemEdit(
                  map, {PropertyTargetKind::Item, pos, book->getInstanceId()},
                  PropertyCapabilityResolver::resolveItemCapabilities(
                      *book, tile, &cat.store, map.getVersion()),
                  {.text = huge_text}))
                  .applied &&
              book->getText() == huge_text && !doc.undo().empty() &&
              tile->getItem(5)->getText().empty() && !doc.redo().empty() &&
              tile->getItem(5)->getText() == huge_text,
          ">4096B text must round-trip losslessly through PropertyApplier & undo/redo");

  const Item *sign = tile->getItem(6);
  const auto sign_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *sign, tile, &cat.store, map.getVersion());
  require(sign_caps.shows_text_section &&
              PropertyApplier::applyItemEdit(
                  doc, doc,
                  PropertyPlanner::planItemEdit(
                      map, {PropertyTargetKind::Item, pos, sign->getInstanceId()},
                      sign_caps, {.text = "Readable sign"}))
                  .applied,
          "Readable-only sign must support text edit");

  const Item *pre_item = tile->getItem(7);
  const auto pre_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *pre_item, tile, &cat.store, map.getVersion());
  require(pre_caps.shows_text_section &&
              PropertyApplier::applyItemEdit(
                  doc, doc,
                  PropertyPlanner::planItemEdit(
                      map, {PropertyTargetKind::Item, pos, pre_item->getInstanceId()},
                      pre_caps, {.text = ""}))
                  .applied &&
              !PropertyCapabilityResolver::resolveItemCapabilities(
                   *tile->getItem(7), tile, &cat.store, map.getVersion())
                   .shows_text_section,
          "Clearing preexisting text must downgrade shows_text_section");
}

void testMapPropertyService() {
  ChunkedMap otbm_map;
  otbm_map.createNew(256, 256, 1340);
  otbm_map.setDescriptions({"Primary desc", "Saved with RME", "Extra line"});
  otbm_map.setHouseFile("old-house.xml");
  require(otbm_map.getFilename().empty() &&
              MapPropertyService::isSupported(otbm_map),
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
  require(MapPropertyService::applyMapProperties(doc, doc, plan) &&
              doc.isModified() && doc.getHistoryManager().entryCount() == 1u &&
              otbm_map.getDescriptions() ==
                  std::vector<std::string>(
                      {"Updated primary", "Saved with RME", "Extra line"}) &&
              otbm_map.getHouseFile() == "world-house.xml",
          "applyMapProperties preserves descriptions_[1..N] & marks modified");
  require(!doc.undo().empty() && otbm_map.getDescriptions()[0] == "Primary desc" &&
              !doc.redo().empty() &&
              otbm_map.getDescriptions()[0] == "Updated primary",
          "MapPropertiesDelta undo/redo");

  // 3-axis format profile editing + Undo/Redo + non-destructive attribute preservation (P1-09)
  ChunkedMap fmt_map;
  fmt_map.createNew(256, 256, 1098);
  MockDocumentSession fmt_doc(fmt_map);
  Tile *attr_tile = fmt_map.getOrCreateTile({4, 4, 7});
  auto attr_item = std::make_unique<Item>(2376);
  attr_item->setGenericAttribute("custom_tag", std::string("keep-me"));
  attr_item->addOpaqueAttribute(OpaqueTileAttribute{0x66u, {1u, 2u, 3u}});
  attr_tile->addItemDirect(std::move(attr_item));

  MapPropertyEdit fmt_edit = MapPropertyService::readMapProperties(fmt_map);
  fmt_edit.server_family = ServerFamily::Canary;
  fmt_edit.otbm_version = OtbmVersion::V6;
  fmt_edit.compress_gzip = true;
  fmt_edit.use_attribute_map = true;
  fmt_edit.spawn_mode = SpawnStorageMode::SplitMonsterNpc;
  fmt_edit.zone_system_id = std::string(ZoneSystems::kCanary);
  fmt_edit.fluid_mapping = FluidMapping::Canary;
  fmt_edit.items_major = 4u;
  fmt_edit.items_minor = 4u;

  const auto fmt_plan = MapPropertyService::planMapProperties(fmt_map, fmt_edit);
  require(fmt_plan.supported && fmt_plan.has_changes &&
              MapPropertyService::applyMapProperties(fmt_doc, fmt_doc, fmt_plan),
          "3-axis MapPropertyService edit must apply cleanly");

  const auto meta = MapPropertyService::readMapMetadata(fmt_map);
  const auto reread = MapPropertyService::readMapProperties(fmt_map);
  require(fmt_map.isCompressed() && meta.server_family == ServerFamily::Canary &&
              meta.otbm_version == OtbmVersion::V6 && meta.compress_gzip &&
              meta.use_attribute_map && meta.spawn_mode == SpawnStorageMode::SplitMonsterNpc &&
              meta.spawn_codec_id == SpawnCodecs::kCanarySplit &&
              meta.zone_system_id == ZoneSystems::kCanary &&
              meta.fluid_mapping == FluidMapping::Canary &&
              meta.items_major == 4u && meta.items_minor == 4u &&
              reread.compress_gzip && reread.use_attribute_map &&
              reread.server_family == ServerFamily::Canary,
          "readMapMetadata/readMapProperties must expose all 3-axis format fields");

  // Switching server_family / use_attribute_map must never wipe item attributes in memory
  MapPropertyEdit toggle_back = reread;
  toggle_back.server_family = ServerFamily::Tfs;
  toggle_back.use_attribute_map = false;
  require(MapPropertyService::applyMapProperties(
              fmt_doc, fmt_doc, MapPropertyService::planMapProperties(fmt_map, toggle_back)) &&
              attr_tile->getItem(0)->hasGenericAttribute("custom_tag") &&
              attr_tile->getItem(0)->hasOpaqueAttributes(),
          "format edits must never wipe generic_attributes or opaque_attributes in memory");

  require(!fmt_doc.undo().empty() &&
              fmt_map.getFormatProfile().server_family == ServerFamily::Canary &&
              fmt_map.getFormatProfile().use_attribute_map &&
              !fmt_doc.undo().empty() && !fmt_map.isCompressed() &&
              fmt_map.getFormatProfile().server_family == ServerFamily::Tfs &&
              !fmt_map.getFormatProfile().use_attribute_map &&
              !fmt_doc.redo().empty() && fmt_map.isCompressed() &&
              fmt_map.getFormatProfile().server_family == ServerFamily::Canary &&
              fmt_map.getFormatProfile().otbm_version == OtbmVersion::V6 &&
              fmt_map.getVersion().items_major_version == 4u,
          "3-axis MapPropertyService changes must round-trip Undo/Redo atomically");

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
    PropertyServiceCatalog catalog;
    testPositionParser();
    testTargetResolver(catalog);
    testCapabilityResolver(catalog);
    testItemPlannerApplierAndEntityInvariants(catalog);
    testMapPropertyService();
    std::cout << "PropertiesServiceTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "PropertiesServiceTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
