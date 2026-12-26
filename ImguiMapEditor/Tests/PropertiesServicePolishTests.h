#pragma once

#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/SpawnBrush.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/ItemFactory.h"
#include "Services/Properties/ContainerEditSession.h"
#include "Services/Properties/PropertyApplier.h"
#include "Services/Properties/PropertyCapabilityResolver.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/Properties/PropertyValidator.h"
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace PropertiesServicePolishTests {

template <typename RequireFn, typename MockDocT>
void runAll(const MapEditor::Domain::ItemDefinitionStore &base_store,
            RequireFn &&require) {
  using namespace MapEditor;
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services;
  using namespace MapEditor::Services::Properties;

  // Build extended catalog including WriteOnce, 1-step self-rotate, and 4-step cycle
  ItemDefinitionStore store;
  std::vector<ItemType> items = base_store.getItemTypes();
  auto add = [&](uint16_t sid, uint16_t cid, const char *name, auto &&cfg) {
    ItemType t;
    t.server_id = sid;
    t.client_id = cid;
    t.name = name;
    cfg(t);
    items.push_back(std::move(t));
  };
  add(401, 401, "scroll", [](ItemType &t) {
    t.flags = ItemFlag::CanReadText | ItemFlag::WriteOnce;
    t.maxTextLen = 64;
  });
  add(910, 910, "self rot", [](ItemType &t) {
    t.flags = ItemFlag::Rotatable;
    t.rotateTo = 910;
  });
  add(34082, 34082, "soulcutter", [](ItemType &t) {
    t.weapon_type = WeaponType::Sword;
    t.classification = 4;
  });
  store.setItems(std::move(items));

  auto makeItem = [&](uint16_t sid) {
    return ItemFactory::create(sid, store.getItemTypeByServerId(sid));
  };

  ChunkedMap map;
  map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V4), 4, 4);
  ClientDataService client;
  client.getMutableItemDefinitionStore().setItems(store.getItemTypes());
  MockDocT doc(map, &client);

  const Position pos{10, 10, 7};
  Tile *tile = map.getOrCreateTile(pos);
  tile->setGround(makeItem(100));

  // 1. Rotate-to variants resolution (cycle 900 -> 901 -> 902 -> 900, self-cycle excluded)
  auto chair = makeItem(900);
  const auto chair_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *chair, tile, &store, map.getVersion());
  require(chair_caps.rotate_variants == std::vector<uint16_t>({900u, 901u, 902u}),
          "Polish: rotate_variants must collect full rotateTo cycle");
  const auto self_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *makeItem(910), tile, &store, map.getVersion());
  require(self_caps.rotate_variants.empty(),
          "Polish: 1-item self-rotate must not populate rotate_variants");
  const auto sword_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *makeItem(34082), tile, &store, map.getVersion());
  require(sword_caps.rotate_variants.empty(),
          "Polish: non-rotatable item must have empty rotate_variants");

  // 2. Rotate-to server_id commit + ItemType re-resolution + 1-step Undo (tile item)
  tile->addItem(std::move(chair));
  const uint64_t chair_id = tile->getItem(0)->getInstanceId();
  const PropertyTarget chair_tgt{PropertyTargetKind::Item, pos, chair_id, {}};
  ItemPropertyEdit rot_edit = PropertyPlanner::readItemProperties(*tile->getItem(0));
  require(rot_edit.server_id == 900u, "Polish: readItemProperties must capture server_id");

  // Unlisted server_id is ignored for safety
  rot_edit.server_id = 700u;
  require(!PropertyPlanner::planItemEdit(map, chair_tgt, chair_caps, rot_edit, &store).has_changes,
          "Polish: server_id outside rotate_variants must be ignored");

  rot_edit.server_id = 902u;
  const auto rot_plan =
      PropertyPlanner::planItemEdit(map, chair_tgt, chair_caps, rot_edit, &store);
  require(rot_plan.has_changes && rot_plan.update_server_id && rot_plan.server_id == 902u,
          "Polish: planItemEdit must plan valid rotate variant change");
  require(PropertyApplier::applyItemEdit(doc, doc, rot_plan).applied &&
              tile->getItem(0)->getServerId() == 902u &&
              tile->getItem(0)->getType() != nullptr &&
              tile->getItem(0)->getType()->name == "chair s",
          "Polish: applyItemEdit must update server_id and re-resolve ItemType");
  require(!doc.undo().empty() && tile->getItem(0)->getServerId() == 900u &&
              tile->getItem(0)->getType()->name == "chair n",
          "Polish: 1-step Undo must restore original server_id and ItemType");

  // 3. WriteOnce capability flag
  const auto scroll_caps = PropertyCapabilityResolver::resolveItemCapabilities(
      *makeItem(401), tile, &store, map.getVersion());
  require(scroll_caps.writable_once && !scroll_caps.can_write_text &&
              scroll_caps.can_read_text && scroll_caps.shows_text_section,
          "Polish: WriteOnce capability flag must resolve cleanly");

  // 4. Forge Classification + Tier diagnosis (OTBM v4 vs OTBM v5 on 15.25 Protobuf 4.4)
  const ChunkedMap::MapVersion v4_proto{toRawOtbmVersion(OtbmVersion::V4), 1525, 4, 4};
  const ChunkedMap::MapVersion v5_proto{toRawOtbmVersion(OtbmVersion::V5), 1525, 4, 4};
  auto soulcutter = makeItem(34082);
  const auto sc_v4 = PropertyCapabilityResolver::resolveItemCapabilities(
      *soulcutter, tile, &store, v4_proto);
  const auto sc_v5 = PropertyCapabilityResolver::resolveItemCapabilities(
      *soulcutter, tile, &store, v5_proto);
  require(sc_v4.classification == 4u && sc_v4.supports_tier && !sc_v4.tier_omitted_by_format,
          "Polish: soulcutter (34082) on OTBM v4 (4.4) must enable Forge Classification + Tier");
  require(sc_v5.classification == 4u && !sc_v5.supports_tier && sc_v5.tier_omitted_by_format,
          "Polish: soulcutter (34082) on OTBM v5 (4.4) must hide Tier");
  auto pod_item = makeItem(600);
  const auto pod_v4 = PropertyCapabilityResolver::resolveItemCapabilities(
      *pod_item, tile, &store, v4_proto);
  const auto pod_v5 = PropertyCapabilityResolver::resolveItemCapabilities(
      *pod_item, tile, &store, v5_proto);
  require(pod_v4.is_podium && !pod_v4.podium_omitted_by_format &&
              PropertyCapabilityResolver::resolveModalDisplayTitle(pod_v4) == "Podium Properties" &&
              !pod_v5.is_podium && pod_v5.podium_omitted_by_format &&
              PropertyCapabilityResolver::resolveModalDisplayTitle(pod_v5) == "Item Properties",
          "Round4 #6: OTBM v5 must disable caps.is_podium and title as Item Properties");
  const auto pod_v5_plan = PropertyPlanner::planItemEditForItem(
      *pod_item, pod_v5, {.action_id = 3333, .podium = PodiumData{.look_type = 134}});
  require(pod_v5_plan.has_changes && !pod_v5_plan.update_podium &&
              pod_v5_plan.action_id == 3333u,
          "Round4 #6: OTBM v5 podium edit must ignore podium outfit and apply AID cleanly");
  const auto tier_v5_plan = PropertyPlanner::planItemEditForItem(
      *soulcutter, sc_v5, {.action_id = 4444, .tier = 5});
  require(tier_v5_plan.has_changes && !tier_v5_plan.update_tier &&
              tier_v5_plan.action_id == 4444u,
          "Round4 #6: OTBM v5 weapon edit must ignore tier and apply AID cleanly");

  // 5. ContainerEditSession auto-expand nested containers (DFS pre-order) + nested rotate commit/undo
  const Position cpos{14, 14, 7};
  Tile *ctile = map.getOrCreateTile(cpos);
  ctile->setGround(makeItem(100));
  auto root_bp = makeItem(301);
  auto bag_a = makeItem(302);
  auto bag_a_inner = makeItem(302);
  bag_a_inner->addContainerItem(makeItem(900)); // rotatable chair deeply nested
  bag_a->addContainerItem(std::move(bag_a_inner));
  auto bag_b = makeItem(302);
  root_bp->addContainerItem(std::move(bag_a));
  root_bp->addContainerItem(std::move(bag_b));
  ctile->addItem(std::move(root_bp));

  const uint64_t bp_id = ctile->getItem(0)->getInstanceId();
  ContainerEditSession sess;
  require(sess.open(map, cpos, bp_id, &store), "Polish: open nested container session");
  const std::vector<ContainerPath> expected_dfs = {{}, {0}, {0, 0}, {1}};
  require(sess.getOpenContainers() == expected_dfs,
          "Polish: ContainerEditSession::open must auto-expand ALL nested containers in DFS pre-order");
  require(sess.closeNestedContainer({0}) &&
              sess.getOpenContainers() == std::vector<ContainerPath>({{}, {1}}),
          "Polish: manual close of auto-expanded parent must also close its descendants");
  require(sess.openNestedContainer({0}, &store) &&
              sess.getOpenContainers() == std::vector<ContainerPath>({{}, {1}, {0}}),
          "Polish: re-opening closed nested container must work cleanly");

  // Rotate deeply nested chair {0, 0, 0} -> 901 inside container session & commit/undo
  ItemPropertyEdit nested_rot =
      PropertyPlanner::readItemProperties(*sess.getItemAt({0, 0, 0}));
  nested_rot.server_id = 901u;
  require(sess.applyEditToItem({0, 0, 0}, chair_caps, nested_rot, map.getWidth(),
                               map.getHeight(), &store) &&
              sess.getItemAt({0, 0, 0})->getServerId() == 901u,
          "Polish: ContainerEditSession must apply Rotate-to edit to nested child");
  require(PropertyApplier::applyContainerSessionCommit(doc, doc, sess).applied &&
              ctile->getItem(0)->getContainerItems()[0]->getContainerItems()[0]
                      ->getContainerItems()[0]->getServerId() == 901u,
          "Polish: atomic container commit must persist rotated nested item");
  require(!doc.undo().empty() &&
              ctile->getItem(0)->getContainerItems()[0]->getContainerItems()[0]
                      ->getContainerItems()[0]->getServerId() == 900u,
          "Polish: single undo must revert rotated nested container item");

  // 6. UX Polish Round 2: Canonical isBorderItem + planTileStackMove / applyTileStackMove
  {
    Brushes::BrushRegistry reg;
    reg.setClientDataService(&client);
    // Register SID 102 as a border item via BorderMetadataStore (even without AlwaysOnBottom)
    reg.registerBorderItemMetadata(
        102u, Brushes::BrushRegistry::BorderItemMetadata{.group = 1u});
    auto ground_brush = std::make_unique<Brushes::GroundBrush>("grass_gb", 100u, reg);
    auto *ground_brush_ptr = ground_brush.get();
    reg.addBrush(std::move(ground_brush));
    auto carpet_brush = std::make_unique<Brushes::CarpetBrush>("tiny_carpet", 101u, reg);
    auto *carpet_brush_ptr = carpet_brush.get();
    reg.addBrush(std::move(carpet_brush));

    // SID 101 in base_store has AlwaysOnBottom + always_on_top_order == 1
    auto flag_border = makeItem(101);
    auto reg_border = ItemFactory::create(102, nullptr);
    auto ground_item = makeItem(100);
    ground_item->setOwnerBrushId(reg.getBrushId(ground_brush_ptr));
    auto carpet_owned_colliding = makeItem(101);
    carpet_owned_colliding->setOwnerBrushId(reg.getBrushId(carpet_brush_ptr));
    auto regular_item = makeItem(34082);

    require(PropertyPlanner::isBorderItem(*flag_border, &store, nullptr),
            "Round2: ItemDefinition::isBorder() must classify border without BrushRegistry");
    require(PropertyPlanner::isBorderItem(*flag_border, &store, &reg),
            "Round2: flag border must classify as border with BrushRegistry");
    require(!PropertyPlanner::isBorderItem(*reg_border, &store, nullptr) &&
                PropertyPlanner::isBorderItem(*reg_border, &store, &reg),
            "Round2: BrushRegistry border metadata must classify registered border item");
    require(!PropertyPlanner::isBorderItem(*ground_item, &store, &reg),
            "Round2: Ground item must never be classified as border even with GroundBrush owner");
    require(!PropertyPlanner::isBorderItem(*carpet_owned_colliding, &store, &reg),
            "Round2: CarpetBrush-owned item must not be misclassified as ground border");
    require(!PropertyPlanner::isBorderItem(*regular_item, &store, &reg),
            "Round2: regular weapon must not be classified as border");

    const Position mpos{20, 20, 7};
    Tile *mtile = map.getOrCreateTile(mpos);
    mtile->setGround(makeItem(100));
    mtile->addItem(makeItem(101)); // idx 0: border (flag)
    mtile->addItemDirect(ItemFactory::create(102, nullptr)); // idx 1: border (registry)
    mtile->addItem(makeItem(900));   // idx 2: chair
    mtile->addItem(makeItem(34082)); // idx 3: sword
    mtile->addItem(makeItem(401));   // idx 4: scroll

    const uint64_t gnd_id = mtile->getGround()->getInstanceId();
    const uint64_t b0_id = mtile->getItem(0)->getInstanceId();
    const uint64_t b1_id = mtile->getItem(1)->getInstanceId();
    const uint64_t chair_mv_id = mtile->getItem(2)->getInstanceId();
    const uint64_t sword_mv_id = mtile->getItem(3)->getInstanceId();
    const uint64_t scroll_mv_id = mtile->getItem(4)->getInstanceId();

    // Ground stays rejected; border items CAN now be reordered freely (Round 3B)
    const auto gnd_plan =
        PropertyPlanner::planTileStackMove(map, mpos, gnd_id, 2u, &store, &reg);
    require(!gnd_plan.has_changes && gnd_plan.blocked_by_ground && !gnd_plan.target_missing,
            "Round3B: planTileStackMove must still reject ground item");
    require(!PropertyApplier::applyTileStackMove(doc, doc, gnd_plan).applied,
            "Round3B: applyTileStackMove must not apply rejected ground plan");

    // Flag border (idx 0) moves freely to idx 3 + 1-step Undo/Redo
    const auto b0_plan =
        PropertyPlanner::planTileStackMove(map, mpos, b0_id, 3u, &store, &reg);
    require(b0_plan.has_changes && !b0_plan.blocked_by_ground &&
                b0_plan.from_index == 0u && b0_plan.target_index == 3u,
            "Round3B: planTileStackMove must allow moving flag border freely");
    require(PropertyApplier::applyTileStackMove(doc, doc, b0_plan).applied &&
                mtile->getItem(0)->getInstanceId() == b1_id &&
                mtile->getItem(3)->getInstanceId() == b0_id,
            "Round3B: applyTileStackMove must move flag border to target index");
    require(!doc.undo().empty() && mtile->getItem(0)->getInstanceId() == b0_id,
            "Round3B: 1-step Undo must revert flag border move");

    // Registry border (idx 1) moves freely to idx 4 + Undo
    const auto b1_plan =
        PropertyPlanner::planTileStackMove(map, mpos, b1_id, 4u, &store, &reg);
    require(b1_plan.has_changes && b1_plan.target_index == 4u &&
                PropertyApplier::applyTileStackMove(doc, doc, b1_plan).applied &&
                mtile->getItem(4)->getInstanceId() == b1_id &&
                !doc.undo().empty() && mtile->getItem(1)->getInstanceId() == b1_id,
            "Round3B: registry border must move freely and undo cleanly");

    // Moving last item (idx 4) to target 0 moves past borders all the way to idx 0
    doc.getSelectionService().selectItem(&map, mpos, 3u);
    doc.getSelectionService().selectItem(&map, mpos, 4u);
    const size_t notifies_before = doc.notifyCalls();
    const auto top_plan =
        PropertyPlanner::planTileStackMove(map, mpos, scroll_mv_id, 0u, &store, &reg);
    require(top_plan.has_changes && top_plan.from_index == 4u &&
                top_plan.target_index == 0u,
            "Round3B: non-border item must be allowed to move all the way to index 0 past borders");
    const auto move_res = PropertyApplier::applyTileStackMove(doc, doc, top_plan);
    require(move_res.applied && doc.notifyCalls() == notifies_before + 1u &&
                mtile->getItem(0)->getInstanceId() == scroll_mv_id &&
                mtile->getItem(1)->getInstanceId() == b0_id &&
                mtile->getItem(2)->getInstanceId() == b1_id &&
                mtile->getItem(3)->getInstanceId() == chair_mv_id &&
                mtile->getItem(4)->getInstanceId() == sword_mv_id,
            "Round3B: applyTileStackMove must reorder items freely across borders");
    require(doc.getSelectionService().isItemSelected(mpos, 0u) &&
                doc.getSelectionService().isItemSelected(mpos, 4u) &&
                !doc.getSelectionService().isItemSelected(mpos, 3u),
            "Round3B: SelectionService indices must stay synced after tile stack move");

    // 1-step Undo / Redo restores exact order
    require(!doc.undo().empty() &&
                mtile->getItem(0)->getInstanceId() == b0_id &&
                mtile->getItem(1)->getInstanceId() == b1_id &&
                mtile->getItem(2)->getInstanceId() == chair_mv_id &&
                mtile->getItem(3)->getInstanceId() == sword_mv_id &&
                mtile->getItem(4)->getInstanceId() == scroll_mv_id,
            "Round3B: 1-step Undo must revert tile stack move");
    require(!doc.redo().empty() &&
                mtile->getItem(0)->getInstanceId() == scroll_mv_id &&
                mtile->getItem(4)->getInstanceId() == sword_mv_id,
            "Round3B: Redo must re-apply tile stack move");

    // Missing instance_id -> target_missing
    require(PropertyPlanner::planTileStackMove(map, mpos, 999999u, 2u, &store, &reg)
                .target_missing,
            "Round2: unknown instance_id must report target_missing");

    // Creature & Spawn delete via planTileEntityDelete / applyTileEntityDelete
    mtile->setCreature(std::make_unique<Creature>("Dragon", 75, 1, false));
    mtile->setSpawn(std::make_unique<Spawn>(mpos, 3));
    const uint64_t cr_id = mtile->getCreature()->getInstanceId();
    const uint64_t sp_id = mtile->getSpawn()->getInstanceId();
    const Chunk *chunk = mtile->getParentChunk();
    require(chunk != nullptr && chunk->getSpawnTiles().size() == 1u,
            "Round2: chunk spawn cache must contain placed spawn");

    const size_t n_before_cr = doc.notifyCalls();
    const auto cr_del = PropertyApplier::applyTileEntityDelete(
        doc, doc,
        PropertyPlanner::planTileEntityDelete(
            map, {.kind = PropertyTargetKind::Creature, .pos = mpos, .instance_id = cr_id}));
    require(cr_del.applied && !mtile->hasCreature() &&
                doc.notifyCalls() == n_before_cr + 1u,
            "Round2: delete creature must commit and notifyTilesMutated");
    require(!doc.undo().empty() && mtile->hasCreature() &&
                mtile->getCreature()->name == "Dragon",
            "Round2: 1-step Undo must restore deleted creature");

    const size_t n_before_sp = doc.notifyCalls();
    const auto sp_del = PropertyApplier::applyTileEntityDelete(
        doc, doc,
        PropertyPlanner::planTileEntityDelete(
            map, {.kind = PropertyTargetKind::Spawn, .pos = mpos, .instance_id = sp_id}));
    require(sp_del.applied && !mtile->hasSpawn() &&
                chunk->getSpawnTiles().empty() &&
                doc.notifyCalls() == n_before_sp + 1u,
            "Round2: delete spawn must invalidate chunk spawns and notifyTilesMutated");
    require(!doc.undo().empty() && mtile->hasSpawn() &&
                mtile->getSpawn()->radius == 3 &&
                chunk->getSpawnTiles().size() == 1u,
            "Round2: 1-step Undo must restore deleted spawn and chunk spawn cache");
  }

  // 7. UX Polish Round 3A: Spawn creature list collection, validation, atomic
  //    multi-tile spawn + creature_time commit/undo/redo, ABA safety & no-op skip
  {
    ChunkedMap sp_map;
    sp_map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V4), 4, 4);
    sp_map.setFormatProfile(MapFormatProfile{
        .otbm_version = 4, .spawn_mode = SpawnStorageMode::SplitMonsterNpc});
    MockDocT sp_doc(sp_map, &client);

    const Position center{25, 25, 7};
    const Position p_monster_in{28, 25, 7};  // dist 3 <= monster radius 3
    const Position p_npc_in{26, 26, 7};      // dist 1 <= npc_radius 1
    const Position p_npc_out{27, 25, 7};     // dist 2 > npc_radius 1 (excluded)
    const Position p_monster_out{29, 25, 7}; // dist 4 > radius 3 (excluded)

    auto placeTile = [&](Position p) {
      Tile *t = sp_map.getOrCreateTile(p);
      t->setGround(makeItem(100));
      return t;
    };
    Tile *t_center = placeTile(center);
    Tile *t_mon_in = placeTile(p_monster_in);
    Tile *t_npc_in = placeTile(p_npc_in);
    Tile *t_npc_out = placeTile(p_npc_out);
    Tile *t_mon_out = placeTile(p_monster_out);

    t_center->setSpawn(std::make_unique<Spawn>(
        center, 3, SpawnKind::Monster | SpawnKind::Npc, 1));
    t_center->setCreature(std::make_unique<Creature>("Orc", 50, 2, false));
    t_mon_in->setCreature(std::make_unique<Creature>("alpha wolf", 45, 0, false));
    t_npc_in->setCreature(std::make_unique<Creature>("Guard", 60, 1, true));
    t_npc_out->setCreature(std::make_unique<Creature>("Far NPC", 60, 2, true));
    t_mon_out->setCreature(std::make_unique<Creature>("Far Dragon", 80, 2, false));

    const PropertyTarget sp_tgt{PropertyTargetKind::Spawn, center,
                                t_center->getSpawn()->getInstanceId(), {}};

    // Collect respects split monster radius (3) vs npc_radius (1) and sorts by name
    SpawnPropertyEdit edit =
        PropertyPlanner::readSpawnProperties(sp_map, *t_center->getSpawn());
    require(edit.creature_edits.size() == 3u &&
                edit.creature_edits[0].name == "alpha wolf" &&
                edit.creature_edits[1].name == "Guard" &&
                edit.creature_edits[1].is_npc &&
                edit.creature_edits[2].name == "Orc",
            "Round3A: readSpawnProperties must collect within split radii and sort by name");

    // No-op plan skips history cleanly
    const auto noop_plan = PropertyPlanner::planSpawnEdit(sp_map, sp_tgt, edit);
    require(!noop_plan.has_changes &&
                !PropertyApplier::applySpawnEdit(sp_doc, sp_doc, noop_plan).applied &&
                !sp_doc.canUndo(),
            "Round3A: unchanged SpawnPropertyEdit must skip history cleanly");

    // Validation catches out-of-range creature spawn_time
    SpawnPropertyEdit bad_edit = edit;
    bad_edit.creature_edits[0].spawn_time = 0;
    require(PropertyValidator::validateSpawnEdit(bad_edit).hasErrors(),
            "Round3A: spawn_time=0 must fail validateSpawnEdit");
    bad_edit.creature_edits[0].spawn_time = 86401;
    require(PropertyValidator::validateSpawnEdit(bad_edit).hasErrors(),
            "Round3A: spawn_time=86401 must fail validateSpawnEdit");

    // Update spawn radius + all 3 creatures' spawn_time in ONE atomic Undo/Redo step
    edit.radius = 4;
    edit.npc_radius = 2;
    edit.creature_edits[0].spawn_time = 120; // alpha wolf
    edit.creature_edits[1].spawn_time = 90;  // Guard (NPC)
    edit.creature_edits[2].spawn_time = 180; // Orc (on spawn center tile)
    require(PropertyValidator::validateSpawnEdit(edit).isValid(),
            "Round3A: valid spawn + creature_edits must pass validation");

    const size_t notifies_before = sp_doc.notifyCalls();
    const auto plan = PropertyPlanner::planSpawnEdit(sp_map, sp_tgt, edit);
    require(plan.has_changes && plan.spawn_changed &&
                plan.creature_changes.size() == 3u,
            "Round3A: planSpawnEdit must include spawn + 3 creature diffs");

    const auto apply_res = PropertyApplier::applySpawnEdit(sp_doc, sp_doc, plan);
    require(apply_res.applied && apply_res.mutated_positions.size() == 3u &&
                sp_doc.notifyCalls() == notifies_before + 1u &&
                t_center->getSpawn()->radius == 4 &&
                t_center->getSpawn()->npc_radius == 2 &&
                t_mon_in->getCreature()->spawn_time == 120 &&
                t_npc_in->getCreature()->spawn_time == 90 &&
                t_center->getCreature()->spawn_time == 180 &&
                t_npc_out->getCreature()->spawn_time == 60,
            "Round3A: applySpawnEdit must update spawn + all edited creatures atomically");

    // Single Undo reverts BOTH spawn radii and all 3 creatures
    require(!sp_doc.undo().empty() &&
                t_center->getSpawn()->radius == 3 &&
                t_center->getSpawn()->npc_radius == 1 &&
                t_mon_in->getCreature()->spawn_time == 45 &&
                t_npc_in->getCreature()->spawn_time == 60 &&
                t_center->getCreature()->spawn_time == 50 &&
                !sp_doc.canUndo(),
            "Round3A: 1-step Undo must revert spawn radii and all creature spawn_times");

    // Single Redo restores ALL of them
    require(!sp_doc.redo().empty() &&
                t_center->getSpawn()->radius == 4 &&
                t_center->getSpawn()->npc_radius == 2 &&
                t_mon_in->getCreature()->spawn_time == 120 &&
                t_npc_in->getCreature()->spawn_time == 90 &&
                t_center->getCreature()->spawn_time == 180,
            "Round3A: 1-step Redo must re-apply spawn radii and all creature spawn_times");

    // ABA safety: after expanding to (radius=4, npc_radius=2), all 5 creatures
    // are inside the spawn; deleting alpha wolf before OK skips it safely.
    SpawnPropertyEdit aba_edit =
        PropertyPlanner::readSpawnProperties(sp_map, *t_center->getSpawn());
    require(aba_edit.creature_edits.size() == 5u,
            "Round3A: expanded (4, 2) radii must now collect all 5 creatures");
    for (auto &c : aba_edit.creature_edits) {
      c.spawn_time = 240;
    }
    (void)t_mon_in->removeCreature();
    const auto aba_plan = PropertyPlanner::planSpawnEdit(sp_map, sp_tgt, aba_edit);
    require(aba_plan.has_changes && !aba_plan.spawn_changed &&
                aba_plan.creature_changes.size() == 4u,
            "Round3A: ABA plan must safely skip deleted creature");
    const auto aba_res = PropertyApplier::applySpawnEdit(sp_doc, sp_doc, aba_plan);
    require(aba_res.applied && !t_mon_in->hasCreature() &&
                t_npc_in->getCreature()->spawn_time == 240 &&
                t_center->getCreature()->spawn_time == 240 &&
                t_npc_out->getCreature()->spawn_time == 240 &&
                t_mon_out->getCreature()->spawn_time == 240,
            "Round3A: ABA apply must commit surviving creatures safely");

    // If ONLY a deleted creature had edits between plan & apply, apply skips history
    SpawnPropertyEdit stale_edit =
        PropertyPlanner::readSpawnProperties(sp_map, *t_center->getSpawn());
    // Find Guard specifically by position
    for (auto &c : stale_edit.creature_edits) {
      if (c.pos == p_npc_in) {
        c.spawn_time = 300;
      }
    }
    const auto stale_plan = PropertyPlanner::planSpawnEdit(sp_map, sp_tgt, stale_edit);
    require(stale_plan.has_changes && stale_plan.creature_changes.size() == 1u,
            "Round3A: stale plan captured Guard edit");
    (void)t_npc_in->removeCreature();
    const size_t notifies_stale = sp_doc.notifyCalls();
    const auto stale_res = PropertyApplier::applySpawnEdit(sp_doc, sp_doc, stale_plan);
    require(!stale_res.applied && sp_doc.notifyCalls() == notifies_stale,
            "Round3A: applySpawnEdit must no-op when only edited creature vanished before apply");

    // Wave A (#5 & #6): SpawnBrush npc_radius=0, NPC-only sync, deferred creature delete + 1-step Undo/Redo
    {
      ChunkedMap wa_map;
      wa_map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 4, 4);
      wa_map.setFormatProfile(MapFormatProfile{
          .otbm_version = toRawOtbmVersion(OtbmVersion::V5),
          .spawn_mode = SpawnStorageMode::SplitMonsterNpc});
      MockDocT wa_doc(wa_map, &client);

      const Position sb_pos{15, 15, 7};
      Tile *sb_tile = wa_map.getOrCreateTile(sb_pos);
      sb_tile->setGround(makeItem(100));
      Brushes::SpawnBrush spawn_brush;
      Brushes::DrawContext draw_ctx{};
      require(spawn_brush.drawWithRadius(wa_map, sb_tile, draw_ctx, 5) &&
                  sb_tile->hasSpawn() && sb_tile->getSpawn()->radius == 5 &&
                  sb_tile->getSpawn()->npc_radius == 0,
              "WaveA #6: SpawnBrush on Split map must initialize npc_radius=0 (inherit)");
      const auto sb_read = PropertyPlanner::readSpawnProperties(wa_map, *sb_tile->getSpawn());
      require(!sb_read.separate_npc_radius,
              "WaveA #6: inherited npc_radius=0 must default separate_npc_radius=false");

      // Distinct radii (5, 2) auto-enables separate_npc_radius
      sb_tile->getSpawn()->npc_radius = 2;
      require(PropertyPlanner::readSpawnProperties(wa_map, *sb_tile->getSpawn()).separate_npc_radius,
              "WaveA #6: distinct Monster/NPC radii must auto-enable separate_npc_radius");

      // NPC-only spawn (3, 3) syncs npc_radius when radius edited
      const Position npc_sp_pos{35, 35, 7};
      Tile *npc_sp_tile = wa_map.getOrCreateTile(npc_sp_pos);
      npc_sp_tile->setGround(makeItem(100));
      npc_sp_tile->setSpawn(std::make_unique<Spawn>(npc_sp_pos, 3, SpawnKind::Npc, 3));
      const PropertyTarget npc_sp_tgt{PropertyTargetKind::Spawn, npc_sp_pos,
                                      npc_sp_tile->getSpawn()->getInstanceId(), {}};
      const auto npc_read = PropertyPlanner::readSpawnProperties(wa_map, *npc_sp_tile->getSpawn());
      require(!npc_read.separate_npc_radius &&
                  !PropertyPlanner::planSpawnEdit(wa_map, npc_sp_tgt, npc_read).has_changes,
              "WaveA #6: untouched NPC-only spawn must be a no-op with separate_npc_radius=false");
      const auto npc_sync_plan = PropertyPlanner::planSpawnEdit(
          wa_map, npc_sp_tgt, {.radius = 6, .npc_radius = std::nullopt});
      require(npc_sync_plan.has_changes && npc_sync_plan.radius == 6 &&
                  npc_sync_plan.npc_radius == 6,
              "WaveA #6: NPC-only spawn edit must sync radius and npc_radius cleanly");

      // Deferred creature deletion: skip validation, remove selection, 1 atomic Undo/Redo
      const Position cr_del_pos{16, 15, 7};
      const Position cr_keep_pos{15, 16, 7};
      Tile *t_del = wa_map.getOrCreateTile(cr_del_pos);
      t_del->setGround(makeItem(100));
      t_del->setCreature(std::make_unique<Creature>("Amazon", 60, 2, false));
      Tile *t_keep = wa_map.getOrCreateTile(cr_keep_pos);
      t_keep->setGround(makeItem(100));
      t_keep->setCreature(std::make_unique<Creature>("Cyclops", 75, 1, false));

      wa_doc.getSelectionService().selectCreature(&wa_map, cr_del_pos);
      require(wa_doc.getSelectionService().isCreatureSelected(cr_del_pos),
              "WaveA #5: precondition creature selected");

      const PropertyTarget sb_tgt{PropertyTargetKind::Spawn, sb_pos,
                                  sb_tile->getSpawn()->getInstanceId(), {}};
      SpawnPropertyEdit del_edit =
          PropertyPlanner::readSpawnProperties(wa_map, *sb_tile->getSpawn());
      require(del_edit.creature_edits.size() == 2u &&
                  del_edit.creature_edits[0].name == "Amazon" &&
                  del_edit.creature_edits[1].name == "Cyclops",
              "WaveA #5: spawn read collected both creatures");
      del_edit.radius = 6;
      del_edit.npc_radius = 0;
      del_edit.creature_edits[0].marked_for_delete = true;
      del_edit.creature_edits[0].spawn_time = 0; // invalid timer must be ignored on deleted entry
      del_edit.creature_edits[1].spawn_time = 150;

      require(PropertyValidator::validateSpawnEdit(del_edit).isValid(),
              "WaveA #5: validateSpawnEdit must skip spawn_time check on marked_for_delete entry");

      const auto del_plan = PropertyPlanner::planSpawnEdit(wa_map, sb_tgt, del_edit);
      require(del_plan.has_changes && del_plan.spawn_changed &&
                  del_plan.creature_deletes.size() == 1u &&
                  del_plan.creature_deletes[0].pos == cr_del_pos &&
                  del_plan.creature_changes.size() == 1u &&
                  del_plan.creature_changes[0].pos == cr_keep_pos,
              "WaveA #5: planSpawnEdit must route marked_for_delete to creature_deletes only");

      const size_t hist_before = wa_doc.getHistoryManager().entryCount();
      const auto del_res = PropertyApplier::applySpawnEdit(wa_doc, wa_doc, del_plan);
      require(del_res.applied &&
                  wa_doc.getHistoryManager().entryCount() == hist_before + 1u &&
                  sb_tile->getSpawn()->radius == 6 && sb_tile->getSpawn()->npc_radius == 0 &&
                  !t_del->hasCreature() &&
                  !wa_doc.getSelectionService().isCreatureSelected(cr_del_pos) &&
                  t_keep->getCreature()->spawn_time == 150,
              "WaveA #5: applySpawnEdit must commit radius + timer + delete in 1 atomic entry");

      require(!wa_doc.undo().empty() && sb_tile->getSpawn()->radius == 5 &&
                  sb_tile->getSpawn()->npc_radius == 2 &&
                  t_del->hasCreature() && t_del->getCreature()->name == "Amazon" &&
                  wa_doc.getSelectionService().isCreatureSelected(cr_del_pos) &&
                  t_keep->getCreature()->spawn_time == 75,
              "WaveA #5: 1-step Undo must restore deleted creature, selection, timer, and radius");
      require(!wa_doc.redo().empty() && !t_del->hasCreature() &&
                  sb_tile->getSpawn()->radius == 6 &&
                  t_keep->getCreature()->spawn_time == 150,
              "WaveA #5: 1-step Redo must reapply deferred creature delete and edits");
    }
  }

  // 8. UX Polish Round 3B: Pickupable-only container inserts/pastes while
  //    preserving pre-existing non-pickupable items already inside containers
  {
    const Position ppos{30, 30, 7};
    Tile *ptile = map.getOrCreateTile(ppos);
    ptile->setGround(makeItem(100));
    auto bp = makeItem(301); // Backpack (vol=4, pickupable)
    // Simulate a legacy map loaded from disk containing a non-pickupable rock (102)
    bp->addContainerItem(makeItem(102));
    bp->addContainerItem(makeItem(200)); // pickupable gold coin
    ptile->addItem(std::move(bp));
    const uint64_t p_bp_id = ptile->getItem(0)->getInstanceId();

    // Direct PropertyApplier::addContainerItem rejects non-pickupable items cleanly
    const size_t h_before = doc.getHistoryManager().entryCount();
    const size_t n_before = doc.notifyCalls();
    const auto bad_direct =
        PropertyApplier::addContainerItem(doc, doc, ppos, p_bp_id, 102u);
    require(!bad_direct.applied && bad_direct.rejected_not_pickupable &&
                !bad_direct.target_missing &&
                doc.getHistoryManager().entryCount() == h_before &&
                doc.notifyCalls() == n_before &&
                ptile->getItem(0)->getContainerItems().size() == 2u,
            "Round3B: PropertyApplier::addContainerItem must reject non-pickupable item");

    // Direct PropertyApplier::addContainerItem allows pickupable item + Undo/Redo
    const auto good_direct =
        PropertyApplier::addContainerItem(doc, doc, ppos, p_bp_id, 200u);
    require(good_direct.applied && !good_direct.rejected_not_pickupable &&
                ptile->getItem(0)->getContainerItems().size() == 3u &&
                !doc.undo().empty() &&
                ptile->getItem(0)->getContainerItems().size() == 2u,
            "Round3B: PropertyApplier::addContainerItem must allow pickupable item with Undo");

    // ContainerEditSession: rejects non-pickupable addItem & pasteContents,
    // allows pickupable addItem, and preserves existing non-pickupable edit/reorder/delete!
    ContainerEditSession psess;
    require(psess.open(map, ppos, p_bp_id, &store),
            "Round3B: ContainerEditSession must open container with legacy non-pickupable child");
    require(!psess.addItem({}, 102u, &store) && !psess.addItem({}, 500u, &store) &&
                !psess.addItem({}, 100u, &store) &&
                psess.getWorkingRoot()->getContainerItems().size() == 2u,
            "Round3B: ContainerEditSession::addItem must reject non-pickupable items");

    // Existing non-pickupable item (slot 0) can still be edited & reordered cleanly
    const auto rock_caps = PropertyCapabilityResolver::resolveItemCapabilities(
        *psess.getItemAt({0}), ptile, &store, map.getVersion());
    require(psess.applyEditToItem({0}, rock_caps, {.action_id = 4444},
                                  map.getWidth(), map.getHeight(), &store) &&
                psess.moveItem({}, 0, {}, 1, &store) &&
                psess.getItemAt({1})->getServerId() == 102u &&
                psess.getItemAt({1})->getActionId() == 4444u,
            "Round3B: legacy non-pickupable item in container must edit & reorder cleanly");

    // Copy contents [coin(pickupable), rock(non-pickupable)] -> paste skips rock & reports rejected=1
    require(psess.copyContents({}) == 2u, "Round3B: copyContents copies existing children");
    size_t rejected_cnt = 0u;
    require(psess.pasteContents({}, &store, &rejected_cnt) == 1u &&
                rejected_cnt == 1u &&
                psess.getWorkingRoot()->getContainerItems().size() == 3u &&
                psess.getItemAt({2})->getServerId() == 200u,
            "Round3B: pasteContents must paste pickupable items and reject non-pickupable items");

    // Pickupable addItem succeeds, and deleting legacy non-pickupable item succeeds
    require(psess.addItem({}, 302u, &store) &&
                psess.getWorkingRoot()->getContainerItems().size() == 4u &&
                psess.removeItem({}, 1) &&
                psess.getWorkingRoot()->getContainerItems().size() == 3u,
            "Round3B: pickupable addItem and legacy non-pickupable removeItem must succeed");
    require(PropertyApplier::applyContainerSessionCommit(doc, doc, psess).applied &&
                ptile->getItem(0)->getContainerItems().size() == 3u,
            "Round3B: atomic container commit after pickupable adds & legacy delete must succeed");
    require(!doc.undo().empty() &&
                ptile->getItem(0)->getContainerItems().size() == 2u &&
                ptile->getItem(0)->getContainerItems()[0]->getServerId() == 102u,
            "Round3B: 1-step Undo restores original legacy container contents");
  }
}

} // namespace PropertiesServicePolishTests
