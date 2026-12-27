#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/DoorBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/SpawnBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/Properties/ContainerEditSession.h"
#include "Services/Properties/EntityBrushResolver.h"
#include "Services/Properties/PropertyApplier.h"
#include "Services/Properties/PropertyCapabilityResolver.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/PropertyTargetResolver.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/Properties/PropertyUniquenessIndex.h"
#include "Services/Properties/PropertyValidator.h"
#include "Services/Properties/TileActionService.h"
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Brushes;
using namespace MapEditor::Domain;
using namespace MapEditor::Services::Properties;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

void testEntityBrushResolver() {
  BrushRegistry reg;

  BorderBlock border_tpl;
  border_tpl.setTemplateId(1u);
  border_tpl.addItem(EdgeType::N, 110u, 10u);
  reg.registerBorderTemplate(1u, border_tpl);

  auto gb = std::make_unique<GroundBrush>("Grass", 100u, reg);
  gb->addGroundItem(100u, 10u);
  GroundBrush::BorderRule br;
  br.block = border_tpl;
  gb->addBorderRule(br);
  IBrush *gb_ptr = gb.get();
  reg.addBrush(std::move(gb));

  IBrush *bb_ptr = reg.getBorderBrush(1u);
  require(bb_ptr != nullptr, "registerBorderTemplate must create BorderBrush");

  auto wb = std::make_unique<WallBrush>("Stone Wall", 200u, reg);
  wb->addWallItem(WallAlign::Horizontal, 200u, 10u);
  wb->addDoorItem(WallAlign::Horizontal,
                  DoorNode{.type = DoorType::Normal,
                           .alignment = WallAlign::Horizontal,
                           .items = {210u},
                           .isOpen = false,
                           .isLocked = false});
  wb->addDoorItem(WallAlign::Horizontal,
                  DoorNode{.type = DoorType::Normal,
                           .alignment = WallAlign::Horizontal,
                           .items = {211u},
                           .isOpen = true,
                           .isLocked = false});
  IBrush *wb_ptr = wb.get();
  reg.addBrush(std::move(wb));

  auto door_b = std::make_unique<DoorBrush>("Normal Door", 210u, DoorType::Normal, reg);
  IBrush *door_ptr = door_b.get();
  reg.addBrush(std::move(door_b));

  auto doodad = std::make_unique<DoodadBrush>("Trees", 300u, reg, true);
  DoodadAlternative alt;
  alt.addSingleItem({.itemId = 300u, .chance = 10u});
  doodad->addAlternative(std::move(alt));
  IBrush *doodad_ptr = doodad.get();
  reg.addBrush(std::move(doodad));

  auto cb = std::make_unique<CarpetBrush>("Red Carpet", 400u, reg);
  cb->addAlignedItem(EdgeType::Center, 400u, 10u);
  IBrush *cb_ptr = cb.get();
  reg.addBrush(std::move(cb));

  auto tb = std::make_unique<TableBrush>("Wood Table", 500u, reg);
  tb->addAlignedItem(TableAlign::Alone, 500u, 10u);
  IBrush *tb_ptr = tb.get();
  reg.addBrush(std::move(tb));

  IBrush *crb_ptr = reg.upsertCreatureBrush("Dragon", Outfit{}, false);
  require(crb_ptr != nullptr, "creature brush must register");

  auto spb = std::make_unique<SpawnBrush>();
  IBrush *spb_ptr = spb.get();
  reg.addBrush(std::move(spb));

  ChunkedMap map;
  map.createNew(64, 64, 1098);
  const Position pos{10, 10, 7};
  Tile *tile = map.getOrCreateTile(pos);

  auto g_item = std::make_unique<Item>(100u);
  g_item->setOwnerBrushId(reg.getBrushId(gb_ptr));
  tile->setGround(std::move(g_item));

  tile->addItemDirect(std::make_unique<Item>(110u));
  tile->addItemDirect(std::make_unique<Item>(200u));
  tile->addItemDirect(std::make_unique<Item>(210u));
  tile->addItemDirect(std::make_unique<Item>(300u));
  tile->addItemDirect(std::make_unique<Item>(400u));
  tile->addItemDirect(std::make_unique<Item>(500u));

  tile->setCreature(std::make_unique<Creature>("Dragon", 60, 2, false));
  tile->setSpawn(std::make_unique<Spawn>(pos, 3));

  // Ground + RAW
  const auto g_groups = EntityBrushResolver::resolveItemBrushGroups(
      *tile, *tile->getGround(), true, &reg, nullptr, /*include_raw=*/true);
  require(g_groups.size() == 2u &&
              g_groups[0].mode == BrushPickMode::Raw &&
              g_groups[0].primary()->rawItemId == 100u &&
              g_groups[1].mode == BrushPickMode::Ground &&
              g_groups[1].primary()->brush == gb_ptr,
          "Ground item must resolve RAW + GroundBrush");

  // Border item resolves both Ground (via border) and Border brush
  const auto border_groups = EntityBrushResolver::resolveItemBrushGroups(
      *tile, *tile->getItem(0), false, &reg);
  require(border_groups.size() == 2u &&
              border_groups[0].mode == BrushPickMode::Ground &&
              border_groups[0].primary()->brush == gb_ptr &&
              border_groups[1].mode == BrushPickMode::Border &&
              border_groups[1].primary()->brush == bb_ptr,
          "Border item must resolve associated GroundBrush and BorderBrush");

  // Wall, Door, Doodad, Carpet, Table
  require(EntityBrushResolver::resolveItemBrushesForMode(
              *tile, *tile->getItem(1), false, BrushPickMode::Wall, &reg)
                  .primary()
                  ->brush == wb_ptr,
          "Wall item must resolve WallBrush");
  require(EntityBrushResolver::resolveItemBrushesForMode(
              *tile, *tile->getItem(2), false, BrushPickMode::Door, &reg)
                  .primary()
                  ->brush == door_ptr,
          "Door item must resolve DoorBrush");
  require(EntityBrushResolver::queryItemDoorOpenState(
              tile, *tile->getItem(2), &reg) == std::optional<bool>(false),
          "Closed door must report open=false");
  require(EntityBrushResolver::resolveItemBrushesForMode(
              *tile, *tile->getItem(3), false, BrushPickMode::Doodad, &reg)
                  .primary()
                  ->brush == doodad_ptr,
          "Doodad item must resolve DoodadBrush");
  require(EntityBrushResolver::resolveItemBrushesForMode(
              *tile, *tile->getItem(4), false, BrushPickMode::Carpet, &reg)
                  .primary()
                  ->brush == cb_ptr,
          "Carpet item must resolve CarpetBrush");
  require(EntityBrushResolver::resolveItemBrushesForMode(
              *tile, *tile->getItem(5), false, BrushPickMode::Table, &reg)
                  .primary()
                  ->brush == tb_ptr,
          "Table item must resolve TableBrush");

  // Tile-wide registry fallback + Creature & Spawn
  const auto cr_sel = EntityBrushResolver::resolveCreatureBrushSelection(
      *tile, *tile->getCreature(), &reg);
  require(cr_sel.has_value() && cr_sel->brush == crb_ptr,
          "Creature must resolve CreatureBrush");
  const auto sp_sel =
      EntityBrushResolver::resolveSpawnBrushSelection(*tile, &reg);
  require(sp_sel.has_value() && sp_sel->brush == spb_ptr,
          "Spawn must resolve SpawnBrush");
  require(EntityBrushResolver::resolveTileBrushesForMode(
              *tile, BrushPickMode::Creature, nullptr, &reg)
                  .primary()
                  ->brush == crb_ptr,
          "resolveTileBrushesForMode Creature fallback");
  require(EntityBrushResolver::resolveTileBrushesForMode(
              *tile, BrushPickMode::Spawn, nullptr, &reg)
                  .primary()
                  ->brush == spb_ptr,
          "resolveTileBrushesForMode Spawn fallback");
}

void testSubtreeUidExclusionAndSessionSnapshotIds() {
  ItemDefinitionStore store;
  {
    std::vector<ItemType> items;
    ItemType bp;
    bp.server_id = 1988;
    bp.client_id = 1988;
    bp.name = "backpack";
    bp.item_type = ItemTypeEnum::Container;
    bp.flags = ItemFlag::Pickupable;
    bp.volume = 20;
    items.push_back(std::move(bp));

    ItemType sword;
    sword.server_id = 2376;
    sword.client_id = 2376;
    sword.name = "sword";
    sword.flags = ItemFlag::Pickupable;
    items.push_back(std::move(sword));
    store.setItems(std::move(items));
  }

  ChunkedMap map;
  map.createNew(64, 64, 1098);
  const Position p_cont{10, 10, 7};
  const Position p_other{12, 12, 7};

  Tile *t_cont = map.getOrCreateTile(p_cont);
  auto bp = std::make_unique<Item>(1988);
  bp->setType(store.getItemTypeByServerId(1988));
  auto child_a = std::make_unique<Item>(2376);
  child_a->setType(store.getItemTypeByServerId(2376));
  child_a->setUniqueId(5000);
  auto child_b = std::make_unique<Item>(2376);
  child_b->setType(store.getItemTypeByServerId(2376));
  child_b->setUniqueId(5001);
  bp->addContainerItem(std::move(child_a));
  bp->addContainerItem(std::move(child_b));
  t_cont->addItem(std::move(bp));

  Tile *t_other = map.getOrCreateTile(p_other);
  auto ext_item = std::make_unique<Item>(2376);
  ext_item->setType(store.getItemTypeByServerId(2376));
  ext_item->setUniqueId(6000);
  t_other->addItem(std::move(ext_item));

  const Item *live_bp = t_cont->getItem(0);
  const uint64_t root_id = live_bp->getInstanceId();
  const uint64_t a_id = live_bp->getContainerItems()[0]->getInstanceId();
  const uint64_t b_id = live_bp->getContainerItems()[1]->getInstanceId();

  PropertyUniquenessIndex uid_index;
  uid_index.rebuild(map);

  ContainerEditSession session;
  require(session.open(map, p_cont, root_id, &store), "open session");

  // Remove child_a so only child_b remains in working tree
  require(session.removeItem({}, 0), "remove original child_a");
  const std::vector<uint64_t> orig_ids = session.collectOriginalInstanceIds();
  require(orig_ids.size() == 3u &&
              std::ranges::find(orig_ids, root_id) != orig_ids.end() &&
              std::ranges::find(orig_ids, a_id) != orig_ids.end() &&
              std::ranges::find(orig_ids, b_id) != orig_ids.end(),
          "collectOriginalInstanceIds() must preserve removed original child IDs");

  // Without excluded_instance_ids, reusing 5000 on child_b falsely collides with p_cont
  require(uid_index.findConflict(5000, p_cont, b_id).has_value(),
          "baseline conflict expected without subtree exclusion");
  // With excluded_instance_ids, reusing 5000 produces NO false conflict, while external 6000 still conflicts!
  require(!uid_index.findConflict(5000, p_cont, b_id, orig_ids).has_value(),
          "excluded_instance_ids must suppress pre-commit container subtree UID conflict");
  require(uid_index.findConflict(6000, p_cont, b_id, orig_ids) == p_other,
          "external map UID conflict must still be reported");

  // PropertyValidator forwards excluded_uid_instance_ids cleanly
  const Item *working_b = session.getItemAt({0});
  const auto caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *working_b, t_cont, &store, map.getVersion());
  const ItemValidationOptions opts{
      .warn_duplicate_door_id = true,
      .uniqueness_index = &uid_index,
      .excluded_uid_instance_ids = orig_ids,
  };
  const auto val_ok = PropertyValidator::validateItemEdit(
      map, t_cont, *working_b, caps, {.unique_id = 5000}, opts);
  require(!val_ok.hasErrors() && !val_ok.hasConfirmations(),
          "validateItemEdit must accept reused container-subtree UID with excluded_uid_instance_ids");
  const auto val_ext = PropertyValidator::validateItemEdit(
      map, t_cont, *working_b, caps, {.unique_id = 6000}, opts);
  require(!val_ext.hasErrors() && val_ext.hasConfirmations(),
          "validateItemEdit must still warn on external map UID conflict");
}

void testTextLengthTierAndUnifiedNpcRadius() {
  ChunkedMap map;
  map.createNew(64, 64, 1098);
  const Position pos{8, 8, 7};
  Tile *tile = map.getOrCreateTile(pos);

  // #8: kMaxOtbmTextLength (65534) boundary
  Item book(1950);
  ItemPropertyCapabilities book_caps{};
  book_caps.shows_text_section = true;
  book_caps.can_write_text = true;
  const auto exact_max = PropertyValidator::validateItemEdit(
      map, tile, book, book_caps,
      {.text = std::string(kMaxOtbmTextLength, 'A')});
  require(!exact_max.hasErrors(),
          "Text of exact kMaxOtbmTextLength (65534) must be valid");
  const auto over_max = PropertyValidator::validateItemEdit(
      map, tile, book, book_caps,
      {.text = std::string(kMaxOtbmTextLength + 1u, 'A')});
  require(over_max.hasErrors(),
          "Text exceeding kMaxOtbmTextLength (65535) must fail validation");

  // #15: kMaxItemTier clamp
  ItemPropertyCapabilities tier_caps{};
  tier_caps.supports_tier = true;
  const auto tier_plan = PropertyPlanner::planItemEditForItem(
      book, tier_caps, {.tier = kMaxItemTier + 50});
  require(tier_plan.update_tier &&
              tier_plan.tier == static_cast<uint8_t>(kMaxItemTier),
          "Item tier must clamp cleanly to kMaxItemTier (255)");

  // #7: Unified map stale npc_radius (radius=3, npc_radius=2) must normalize to 0
  tile->setSpawn(
      std::make_unique<Spawn>(pos, 3, SpawnKind::Monster | SpawnKind::Npc, 2));
  const PropertyTarget sp_tgt{PropertyTargetKind::Spawn, pos,
                              tile->getSpawn()->getInstanceId()};
  const auto sp_plan = PropertyPlanner::planSpawnEdit(map, sp_tgt, {.radius = 3});
  require(sp_plan.has_changes && sp_plan.spawn_changed &&
              sp_plan.radius == 3 && sp_plan.npc_radius == 0,
          "Unified map stale npc_radius=2 with radius=3 must plan normalization to 0");
  const auto sp_res = PropertyApplier::applySpawnEdit(map, nullptr, nullptr, sp_plan);
  require(sp_res.applied && tile->getSpawn()->radius == 3 &&
              tile->getSpawn()->npc_radius == 0,
          "Unified map applySpawnEdit must clear stale npc_radius to 0");
  const auto sp_noop = PropertyPlanner::planSpawnEdit(map, sp_tgt, {.radius = 3});
  require(!sp_noop.has_changes && !sp_noop.spawn_changed,
          "Unified map spawn with npc_radius==0 and same radius must be no-op");
}

void testWaveR3ServicesRegressions() {
  using Domain::Selection::SelectionEntry;

  ItemDefinitionStore store;
  std::vector<ItemType> items;
  auto reg = [&](uint16_t sid, const char *name, auto &&cfg) {
    ItemType t{};
    t.server_id = sid;
    t.client_id = sid;
    t.name = name;
    cfg(t);
    items.push_back(std::move(t));
  };
  reg(100, "grass", [](ItemType &t) { t.group = ItemGroup::Ground; });
  reg(1988, "backpack", [](ItemType &t) {
    t.group = ItemGroup::Container;
    t.item_type = ItemTypeEnum::Container;
    t.flags = ItemFlag::Pickupable;
    t.volume = 20;
  });
  reg(1387, "magic forcefield", [](ItemType &t) {
    t.item_type = ItemTypeEnum::Teleport;
    t.flags = ItemFlag::Pickupable;
  });
  reg(2376, "sword", [](ItemType &t) { t.flags = ItemFlag::Pickupable; });
  store.setItems(std::move(items));

  auto make = [&](uint16_t sid) {
    auto it = std::make_unique<Item>(sid);
    it->setType(store.getItemTypeByServerId(sid));
    return it;
  };

  ChunkedMap map;
  map.createNew(64, 64, 1098);
  const Position p{6, 6, 7};
  Tile *tile = map.getOrCreateTile(p);
  tile->setGround(make(100));
  tile->addItem(make(2376)); // idx 0
  tile->addItem(make(2376)); // idx 1
  tile->addItem(make(1988)); // idx 2 (backpack)
  tile->setCreature(std::make_unique<Creature>("Dragon", 60, 2, false));
  tile->setSpawn(std::make_unique<Spawn>(p, 3));

  const uint64_t gnd_id = tile->getGround()->getInstanceId();
  const uint64_t item0_id = tile->getItem(0)->getInstanceId();
  const uint64_t item1_id = tile->getItem(1)->getInstanceId();
  const uint64_t bp_id = tile->getItem(2)->getInstanceId();
  const uint64_t cr_id = tile->getCreature()->getInstanceId();
  const uint64_t sp_id = tile->getSpawn()->getInstanceId();

  // 1) PropertyTargetResolver::resolveFromSelectionEntry (Ground, Item, Creature, Spawn)
  const auto r_gnd = PropertyTargetResolver::resolveFromSelectionEntry(
      map, SelectionEntry::forGround(p, 100));
  const auto r_it1 = PropertyTargetResolver::resolveFromSelectionEntry(
      map, SelectionEntry::forItem(p, 1u, 2376));
  const auto r_cr = PropertyTargetResolver::resolveFromSelectionEntry(
      map, SelectionEntry::forCreature(p));
  const auto r_sp = PropertyTargetResolver::resolveFromSelectionEntry(
      map, SelectionEntry::forSpawn(p));
  const auto r_bad_idx = PropertyTargetResolver::resolveFromSelectionEntry(
      map, SelectionEntry::forItem(p, 99u, 2376));
  const auto r_inv = PropertyTargetResolver::resolveFromSelectionEntry(
      map, SelectionEntry::invalid());
  require(r_gnd.kind == PropertyTargetKind::Item && r_gnd.instance_id == gnd_id &&
              r_it1.kind == PropertyTargetKind::Item && r_it1.instance_id == item1_id &&
              r_cr.kind == PropertyTargetKind::Creature && r_cr.instance_id == cr_id &&
              r_sp.kind == PropertyTargetKind::Spawn && r_sp.instance_id == sp_id &&
              !r_bad_idx.isValid() && !r_inv.isValid(),
          "resolveFromSelectionEntry must resolve Ground, Item, Creature, Spawn and reject invalid entries");

  // 2) TileActionService::computeSurvivingTargetAfterDelete
  require(TileActionService::computeSurvivingTargetAfterDelete(
              tile, {PropertyTargetKind::Item, p, item0_id})
                  .instance_id == item1_id,
          "Deleting bottom stacked item must advance to next item (i+1)");
  require(TileActionService::computeSurvivingTargetAfterDelete(
              tile, {PropertyTargetKind::Item, p, bp_id})
                  .instance_id == item1_id,
          "Deleting top stacked item must fall back to previous item (i-1)");
  require(TileActionService::computeSurvivingTargetAfterDelete(
              tile, {PropertyTargetKind::Item, p, gnd_id})
                  .instance_id == bp_id,
          "Deleting ground must fall back to topmost stacked item");
  require(TileActionService::computeSurvivingTargetAfterDelete(
              tile, {PropertyTargetKind::Creature, p, cr_id})
                  .instance_id == bp_id,
          "Deleting creature must skip creature and select topmost item");
  require(TileActionService::computeSurvivingTargetAfterDelete(
              tile, {PropertyTargetKind::Spawn, p, sp_id})
                  .instance_id == bp_id,
          "Deleting spawn must skip spawn and select topmost item");

  // 3) ContainerEditSession::hasExternalSubtreeDiverged, hasWorkingTreeChanges, setItemTeleportDestination
  Item *live_bp = tile->getItem(2);
  tile->addContainerItem(*live_bp, make(1387)); // child 0: teleport inside backpack
  ContainerEditSession sess;
  require(sess.open(map, p, bp_id, &store) &&
              !sess.hasExternalSubtreeDiverged(map) &&
              !sess.hasWorkingTreeChanges(),
          "Freshly opened container session must report no external divergence and no working changes");

  const Position dest{12, 12, 7};
  require(sess.setItemTeleportDestination({0u}, dest) &&
              sess.hasWorkingTreeChanges() &&
              !sess.hasExternalSubtreeDiverged(map) &&
              sess.getItemAt({0u})->getTeleportDestination() != nullptr &&
              *sess.getItemAt({0u})->getTeleportDestination() == dest &&
              sess.getItemAt({0u})->getActionId() == 0u,
          "setItemTeleportDestination must patch only teleport_dest and mark working tree changed");

  tile->addContainerItem(*live_bp, make(2376));
  require(sess.hasExternalSubtreeDiverged(map),
          "hasExternalSubtreeDiverged must detect external child addition");
  require(sess.open(map, p, bp_id, &store) && !sess.hasExternalSubtreeDiverged(map),
          "Re-opening resets snapshot to latest live container");

  live_bp->mutableContainerItems()[1]->setActionId(444);
  require(sess.hasExternalSubtreeDiverged(map),
          "hasExternalSubtreeDiverged must detect external child attribute edit");
  require(sess.open(map, p, bp_id, &store) && !sess.hasExternalSubtreeDiverged(map),
          "Re-opening resets snapshot after external edit");

  live_bp->mutableContainerItems().pop_back();
  require(sess.hasExternalSubtreeDiverged(map),
          "hasExternalSubtreeDiverged must detect external child removal");
}

} // namespace

int main() {
  try {
    testEntityBrushResolver();
    testSubtreeUidExclusionAndSessionSnapshotIds();
    testTextLengthTierAndUnifiedNpcRadius();
    testWaveR3ServicesRegressions();
    std::cout << "EntityBrushResolverTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "EntityBrushResolverTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
