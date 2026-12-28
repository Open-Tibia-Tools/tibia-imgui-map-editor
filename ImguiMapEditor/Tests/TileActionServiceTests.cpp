#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/SpawnBrush.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryEntry.h"
#include "Domain/Item.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/ItemFactory.h"
#include "Services/Properties/PropertyApplier.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/Properties/PropertyValidator.h"
#include "Services/Properties/TileActionService.h"
#include "Tests/PropertiesServiceTestFixture.h"
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

namespace {

using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Domain::History;
using namespace MapEditor::Services;
using namespace MapEditor::Services::Properties;
using PropertiesServiceTestSupport::MockDocumentSession;
using PropertiesServiceTestSupport::PropertyServiceCatalog;
using PropertiesServiceTestSupport::require;

void testBorderClassificationAndStackReorder(
    const PropertyServiceCatalog &cat) {
  ChunkedMap map;
  map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V4), 4, 4);
  ClientDataService client;
  client.getMutableItemDefinitionStore().setItems(cat.store.getItemTypes());
  MockDocumentSession doc(map, &client);

  Brushes::BrushRegistry reg;
  reg.setClientDataService(&client);
  reg.registerBorderItemMetadata(
      102u, Brushes::BrushRegistry::BorderItemMetadata{.group = 1u});
  auto ground_brush =
      std::make_unique<Brushes::GroundBrush>("grass_gb", 100u, reg);
  auto *ground_brush_ptr = ground_brush.get();
  reg.addBrush(std::move(ground_brush));
  auto carpet_brush =
      std::make_unique<Brushes::CarpetBrush>("tiny_carpet", 101u, reg);
  auto *carpet_brush_ptr = carpet_brush.get();
  reg.addBrush(std::move(carpet_brush));

  auto flag_border = cat.makeItem(101);
  auto reg_border = ItemFactory::create(102, nullptr);
  auto ground_item = cat.makeItem(100);
  ground_item->setOwnerBrushId(reg.getBrushId(ground_brush_ptr));
  auto carpet_owned_colliding = cat.makeItem(101);
  carpet_owned_colliding->setOwnerBrushId(reg.getBrushId(carpet_brush_ptr));
  auto regular_item = cat.makeItem(34082);

  require(TileActionService::isBorderItem(*flag_border, &cat.store, nullptr),
          "ItemDefinition::isBorder() must classify border without BrushRegistry");
  require(TileActionService::isBorderItem(*flag_border, &cat.store, &reg),
          "flag border must classify as border with BrushRegistry");
  require(!TileActionService::isBorderItem(*reg_border, &cat.store, nullptr) &&
              TileActionService::isBorderItem(*reg_border, &cat.store, &reg),
          "BrushRegistry border metadata must classify registered border item");
  require(!TileActionService::isBorderItem(*ground_item, &cat.store, &reg),
          "Ground item must never be classified as border even with GroundBrush owner");
  require(!TileActionService::isBorderItem(*carpet_owned_colliding, &cat.store,
                                           &reg),
          "CarpetBrush-owned item must not be misclassified as ground border");
  require(!TileActionService::isBorderItem(*regular_item, &cat.store, &reg),
          "regular weapon must not be classified as border");

  const Position mpos{20, 20, 7};
  Tile *mtile = map.getOrCreateTile(mpos);
  mtile->setGround(cat.makeItem(100));
  mtile->addItem(cat.makeItem(101));                       // idx 0: border A (bucket 1)
  mtile->addItem(cat.makeItem(101));                       // idx 1: border B (bucket 1)
  mtile->addItemDirect(ItemFactory::create(102, nullptr)); // idx 2: unknown/null type (bucket 3)
  mtile->addItem(cat.makeItem(900));                       // idx 3: chair (bucket 3)
  mtile->addItem(cat.makeItem(34082));                     // idx 4: sword (bucket 3)
  mtile->addItem(cat.makeItem(401));                       // idx 5: scroll (bucket 3)
  mtile->addItem(cat.makeItem(103));                       // idx 6: arch top (bucket 4)

  const uint64_t gnd_id = mtile->getGround()->getInstanceId();
  const uint64_t b0_id = mtile->getItem(0)->getInstanceId();
  const uint64_t b1_id = mtile->getItem(1)->getInstanceId();
  const uint64_t reg_b_id = mtile->getItem(2)->getInstanceId();
  const uint64_t chair_id = mtile->getItem(3)->getInstanceId();
  const uint64_t sword_id = mtile->getItem(4)->getInstanceId();
  const uint64_t scroll_id = mtile->getItem(5)->getInstanceId();
  const uint64_t top_id = mtile->getItem(6)->getInstanceId();

  // Same-bucket swap records ActionType::Reorder; cross-tier swap is blocked (P1-03)
  require(TileActionService::applyTileStackSwap(
              doc, doc, TileActionService::planTileStackSwap(map, mpos, 3u, 4u))
                  .applied &&
              mtile->getItem(3)->getInstanceId() == sword_id &&
              doc.getHistoryManager().getUndoActionType() == ActionType::Reorder &&
              !doc.undo().empty() &&
              mtile->getItem(3)->getInstanceId() == chair_id,
          "same-tier applyTileStackSwap must record ActionType::Reorder and undo cleanly");

  const auto bad_swap = TileActionService::planTileStackSwap(map, mpos, 0u, 3u);
  require(!bad_swap.has_changes && bad_swap.blocked_by_stack_tier &&
              !bad_swap.block_reason.empty() &&
              !TileActionService::applyTileStackSwap(doc, doc, bad_swap).applied,
          "cross-tier swap (border vs common) must be blocked with reason");
  TileStackSwapPlan bypass_swap = bad_swap;
  bypass_swap.blocked_by_stack_tier = false;
  bypass_swap.has_changes = true;
  bypass_swap.instance_id_a = b0_id;
  bypass_swap.instance_id_b = chair_id;
  require(!TileActionService::applyTileStackSwap(doc, doc, bypass_swap).applied,
          "applyTileStackSwap must re-check stack tier invariant");

  // Ground stays rejected; cross-tier moves blocked; same-tier moves succeed (P1-03)
  const auto gnd_plan =
      TileActionService::planTileStackMove(map, mpos, gnd_id, 2u);
  require(!gnd_plan.has_changes && gnd_plan.blocked_by_ground &&
              !gnd_plan.target_missing &&
              !TileActionService::applyTileStackMove(doc, doc, gnd_plan).applied,
          "planTileStackMove/applyTileStackMove must reject ground item");

  const auto b0_cross = TileActionService::planTileStackMove(map, mpos, b0_id, 3u);
  require(!b0_cross.has_changes && b0_cross.blocked_by_stack_tier &&
              !b0_cross.block_reason.empty() &&
              !TileActionService::applyTileStackMove(doc, doc, b0_cross).applied,
          "border move into common tier must be blocked");
  TileStackMovePlan bypass_move = b0_cross;
  bypass_move.blocked_by_stack_tier = false;
  bypass_move.has_changes = true;
  require(!TileActionService::applyTileStackMove(doc, doc, bypass_move).applied,
          "applyTileStackMove must re-check contiguous bucket span invariant");

  const auto b0_same = TileActionService::planTileStackMove(map, mpos, b0_id, 1u);
  require(b0_same.has_changes && !b0_same.blocked_by_stack_tier &&
              TileActionService::applyTileStackMove(doc, doc, b0_same).applied &&
              doc.getHistoryManager().getUndoActionType() == ActionType::Reorder &&
              mtile->getItem(0)->getInstanceId() == b1_id &&
              mtile->getItem(1)->getInstanceId() == b0_id &&
              !doc.undo().empty() &&
              mtile->getItem(0)->getInstanceId() == b0_id,
          "border must reorder freely within border tier and undo in 1 step");

  // Common -> border (0) and Common -> OnTop (6) are blocked
  require(TileActionService::planTileStackMove(map, mpos, scroll_id, 0u)
              .blocked_by_stack_tier &&
          TileActionService::planTileStackMove(map, mpos, scroll_id, 6u)
              .blocked_by_stack_tier &&
          TileActionService::planTileStackMove(map, mpos, top_id, 5u)
              .blocked_by_stack_tier,
          "moves crossing common/border/on-top boundaries must be blocked");

  // Moving scroll (idx 5) within common span [2..5] to idx 2 syncs SelectionService + Undo/Redo
  doc.getSelectionService().selectItem(&map, mpos, 4u);
  doc.getSelectionService().selectItem(&map, mpos, 5u);
  const size_t notifies_before = doc.notifyCalls();
  const auto common_plan =
      TileActionService::planTileStackMove(map, mpos, scroll_id, 2u);
  require(common_plan.has_changes && !common_plan.blocked_by_stack_tier &&
              common_plan.from_index == 5u && common_plan.target_index == 2u &&
              TileActionService::applyTileStackMove(doc, doc, common_plan).applied &&
              doc.notifyCalls() == notifies_before + 1u &&
              mtile->getItem(2)->getInstanceId() == scroll_id &&
              mtile->getItem(3)->getInstanceId() == reg_b_id &&
              mtile->getItem(4)->getInstanceId() == chair_id &&
              mtile->getItem(5)->getInstanceId() == sword_id &&
              doc.getSelectionService().isItemSelected(mpos, 2u) &&
              doc.getSelectionService().isItemSelected(mpos, 5u) &&
              !doc.getSelectionService().isItemSelected(mpos, 4u),
          "applyTileStackMove must reorder within common tier and sync SelectionService");

  require(!doc.undo().empty() &&
              mtile->getItem(2)->getInstanceId() == reg_b_id &&
              mtile->getItem(5)->getInstanceId() == scroll_id &&
              !doc.redo().empty() &&
              mtile->getItem(2)->getInstanceId() == scroll_id &&
              mtile->getItem(5)->getInstanceId() == sword_id,
          "1-step Undo/Redo must round-trip tile stack move");

  require(TileActionService::planTileStackMove(map, mpos, 999999u, 2u)
              .target_missing,
          "unknown instance_id must report target_missing");
}

void testRotateDoorSwitchFlagsDeleteAndSurvivingTarget(
    const PropertyServiceCatalog &cat) {
  ChunkedMap map;
  map.createNew(64, 64, 1340, toRawOtbmVersion(OtbmVersion::V4), 3, 60);
  ClientDataService client;
  client.getMutableItemDefinitionStore().setItems(cat.store.getItemTypes());
  client.registerDoorTogglePair(800, 801);
  MockDocumentSession doc(map, &client);

  const Position pos{8, 8, 7};
  Tile *tile = map.getOrCreateTile(pos);

  // Flag toggle blocked when ground missing
  require(TileActionService::planTileFlagToggle(map, pos,
                                                TileFlag::ProtectionZone, "PZ")
              .blocked_missing_ground,
          "PZ toggle without ground must set blocked_missing_ground");

  tile->setGround(cat.makeItem(100));
  tile->addItem(cat.makeItem(900)); // idx 0: chair
  tile->addItem(cat.makeItem(800)); // idx 1: door
  tile->addItem(cat.makeItem(700)); // idx 2: sword
  tile->setCreature(std::make_unique<Creature>("Dragon", 75, 1, false));
  tile->setSpawn(std::make_unique<Spawn>(pos, 3));

  const uint64_t gnd_id = tile->getGround()->getInstanceId();
  const uint64_t chair_id = tile->getItem(0)->getInstanceId();
  const uint64_t door_id = tile->getItem(1)->getInstanceId();
  const uint64_t sword_id = tile->getItem(2)->getInstanceId();
  const uint64_t cr_id = tile->getCreature()->getInstanceId();
  const uint64_t sp_id = tile->getSpawn()->getInstanceId();

  // Rotate forward & backward + door switch + flag toggle + house-PZ lock
  const PropertyTarget chair_tgt{PropertyTargetKind::Item, pos, chair_id, {}};
  require(TileActionService::applyItemRotate(
              doc, doc,
              TileActionService::planItemRotate(map, chair_tgt, &cat.store, false))
                  .applied &&
              tile->getItem(0)->getServerId() == 901u &&
              TileActionService::applyItemRotate(
                  doc, doc,
                  TileActionService::planItemRotate(map, chair_tgt, &cat.store,
                                                    true))
                  .applied &&
              tile->getItem(0)->getServerId() == 900u,
          "item rotate forward & backward");

  const PropertyTarget door_tgt{PropertyTargetKind::Item, pos, door_id, {}};
  require(TileActionService::applyDoorSwitch(
              doc, doc,
              TileActionService::planDoorSwitch(map, door_tgt, nullptr, &client))
                  .applied &&
              tile->getItem(1)->getServerId() == 801u,
          "door switch via ClientDataService");

  require(TileActionService::applyTileFlagToggle(
              doc, doc,
              TileActionService::planTileFlagToggle(
                  map, pos, TileFlag::ProtectionZone, "PZ"))
                  .applied &&
              tile->hasFlag(TileFlag::ProtectionZone),
          "PZ toggle on");
  // PvP zone mutual exclusion + owner brush ID clearing (P1-11)
  tile->setZoneBrushId(TileFlag::ProtectionZone, 77u);
  tile->addFlag(TileFlag::NoLogout);
  const auto nopvp_plan = TileActionService::planTileFlagToggle(
      map, pos, TileFlag::NoPvp, "NoPvP");
  require(nopvp_plan.has_changes &&
              Domain::hasFlag(nopvp_plan.resulting_flags, TileFlag::NoPvp) &&
              Domain::hasFlag(nopvp_plan.resulting_flags, TileFlag::NoLogout) &&
              !Domain::hasFlag(nopvp_plan.resulting_flags, TileFlag::ProtectionZone) &&
              TileActionService::applyTileFlagToggle(doc, doc, nopvp_plan).applied &&
              tile->hasFlag(TileFlag::NoPvp) &&
              tile->hasFlag(TileFlag::NoLogout) &&
              !tile->hasFlag(TileFlag::ProtectionZone) &&
              tile->getZoneBrushId(TileFlag::ProtectionZone) == Core::InvalidBrushId &&
              !doc.undo().empty() && tile->hasFlag(TileFlag::ProtectionZone) &&
              !tile->hasFlag(TileFlag::NoPvp),
          "NoPvp toggle must mutually exclude PZ, clear PZ brush ID, and preserve NoLogout");
  tile->removeFlag(TileFlag::NoLogout);
  tile->setHouseId(1);
  require(TileActionService::planTileFlagToggle(map, pos,
                                                TileFlag::ProtectionZone, "PZ")
              .blocked_by_house_pz,
          "house-PZ lock");

  // computeSurvivingTargetAfterDelete across all entity kinds & stack slots
  require(TileActionService::computeSurvivingTargetAfterDelete(
              tile, {PropertyTargetKind::Item, pos, chair_id})
                  .instance_id == door_id,
          "deleting bottom stacked item must advance to next item (i+1)");
  require(TileActionService::computeSurvivingTargetAfterDelete(
              tile, {PropertyTargetKind::Item, pos, sword_id})
                  .instance_id == door_id,
          "deleting top stacked item must fall back to previous item (i-1)");
  require(TileActionService::computeSurvivingTargetAfterDelete(
              tile, {PropertyTargetKind::Item, pos, gnd_id})
                  .instance_id == sword_id,
          "deleting ground must fall back to topmost stacked item");
  require(TileActionService::computeSurvivingTargetAfterDelete(
              tile, {PropertyTargetKind::Creature, pos, cr_id})
                  .instance_id == sword_id,
          "deleting creature must skip creature and select topmost item");
  require(TileActionService::computeSurvivingTargetAfterDelete(
              tile, {PropertyTargetKind::Spawn, pos, sp_id})
                  .instance_id == sword_id,
          "deleting spawn must skip spawn and select topmost item");

  // Delete Ground clears SelectionService + undo restores ground
  doc.getSelectionService().selectGround(&map, pos);
  require(TileActionService::applyTileEntityDelete(
              doc, doc,
              TileActionService::planTileEntityDelete(
                  map, {PropertyTargetKind::Item, pos, gnd_id}))
                  .applied &&
              !tile->hasGround() &&
              !doc.getSelectionService().isGroundSelected(pos) &&
              !doc.undo().empty() && tile->hasGround(),
          "ground delete must clear selection and undo cleanly");

  // Delete Creature & Spawn + chunk spawn cache invalidation + ABA rejection
  const Chunk *chunk = tile->getParentChunk();
  require(chunk != nullptr && chunk->hasSpawns() &&
              chunk->getSpawnTiles().size() == 1u,
          "chunk spawn cache must contain placed spawn");

  const size_t n_before_cr = doc.notifyCalls();
  require(TileActionService::applyTileEntityDelete(
              doc, doc,
              TileActionService::planTileEntityDelete(
                  map, {PropertyTargetKind::Creature, pos, cr_id}))
                  .applied &&
              !tile->hasCreature() && doc.notifyCalls() == n_before_cr + 1u &&
              !doc.undo().empty() && tile->hasCreature() &&
              tile->getCreature()->name == "Dragon",
          "delete creature must commit, notifyTilesMutated, and undo cleanly");

  const size_t n_before_sp = doc.notifyCalls();
  const PropertyTarget sp_tgt{PropertyTargetKind::Spawn, pos, sp_id, {}};
  require(TileActionService::applyTileEntityDelete(
              doc, doc, TileActionService::planTileEntityDelete(map, sp_tgt))
                  .applied &&
              !tile->hasSpawn() && !chunk->hasSpawns() &&
              chunk->getSpawnTiles().empty() &&
              doc.notifyCalls() == n_before_sp + 1u,
          "delete spawn must invalidate chunk spawns and notifyTilesMutated");
  require(PropertyPlanner::planSpawnEdit(map, sp_tgt, {.radius = 5}).target_missing,
          "deleted spawn fails ABA check");
  require(!doc.undo().empty() && tile->hasSpawn() &&
              tile->getSpawn()->radius == 3 &&
              chunk->getSpawnTiles().size() == 1u,
          "1-step Undo must restore deleted spawn and chunk spawn cache");
}

void testUnifiedAndSplitSpawnNormalizationAndBatchEdits(
    const PropertyServiceCatalog &cat) {
  ClientDataService client;
  client.getMutableItemDefinitionStore().setItems(cat.store.getItemTypes());

  // 1. Unified spawn stale npc_radius normalization to 0 & strict no-op once normalized
  {
    ChunkedMap uni_map;
    uni_map.createNew(64, 64, 1340, toRawOtbmVersion(OtbmVersion::V4), 3, 60);
    MockDocumentSession uni_doc(uni_map, &client);
    const Position p{8, 8, 7};
    Tile *t = uni_map.getOrCreateTile(p);
    t->setGround(cat.makeItem(100));
    t->setSpawn(
        std::make_unique<Spawn>(p, 3, SpawnKind::Monster | SpawnKind::Npc, 2));
    const PropertyTarget sp_tgt{PropertyTargetKind::Spawn, p,
                                t->getSpawn()->getInstanceId()};

    const auto norm = PropertyPlanner::planSpawnEdit(uni_map, sp_tgt, {.radius = 3});
    require(norm.has_changes && norm.spawn_changed && norm.radius == 3 &&
                norm.npc_radius == 0 &&
                PropertyApplier::applySpawnEdit(uni_doc, uni_doc, norm).applied &&
                t->getSpawn()->radius == 3 && t->getSpawn()->npc_radius == 0,
            "unified map stale npc_radius=2 with radius=3 must normalize to 0");

    const uint32_t rev0 = uni_map.getRevision();
    const size_t hist0 = uni_doc.getHistoryManager().entryCount();
    const auto noop = PropertyPlanner::planSpawnEdit(uni_map, sp_tgt, {.radius = 3});
    require(!noop.has_changes &&
                !PropertyApplier::applySpawnEdit(uni_doc, uni_doc, noop).applied &&
                uni_doc.getHistoryManager().entryCount() == hist0 &&
                uni_map.getRevision() == rev0,
            "unchanged unified spawn edit with npc_radius==0 must be a strict no-op");

    // Shrink also clears stale npc_radius
    t->getSpawn()->npc_radius = 5;
    require(PropertyApplier::applySpawnEdit(
                uni_doc, uni_doc,
                PropertyPlanner::planSpawnEdit(uni_map, sp_tgt, {.radius = 2}))
                    .applied &&
                t->getSpawn()->radius == 2 && t->getSpawn()->npc_radius == 0,
            "unified spawn shrink must clear stale npc_radius");
  }

  // 2. Split-mode spawn collection, validation, atomic multi-tile commit/undo/redo, ABA
  {
    ChunkedMap sp_map;
    sp_map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V4), 4, 4);
    sp_map.setFormatProfile(MapFormatProfile{
        .otbm_version = OtbmVersion::V4,
        .spawn_mode = SpawnStorageMode::SplitMonsterNpc});
    MockDocumentSession sp_doc(sp_map, &client);

    const Position center{25, 25, 7};
    const Position p_monster_in{28, 25, 7};  // dist 3 <= monster radius 3
    const Position p_npc_in{26, 26, 7};      // dist 1 <= npc_radius 1
    const Position p_npc_out{27, 25, 7};     // dist 2 > npc_radius 1
    const Position p_monster_out{29, 25, 7}; // dist 4 > radius 3

    auto placeTile = [&](Position p) {
      Tile *t = sp_map.getOrCreateTile(p);
      t->setGround(cat.makeItem(100));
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

    SpawnPropertyEdit edit =
        PropertyPlanner::readSpawnProperties(sp_map, *t_center->getSpawn());
    require(edit.creature_edits.size() == 3u &&
                edit.creature_edits[0].name == "alpha wolf" &&
                edit.creature_edits[1].name == "Guard" &&
                edit.creature_edits[1].is_npc &&
                edit.creature_edits[2].name == "Orc",
            "readSpawnProperties must collect within split radii and sort by name");

    require(!PropertyPlanner::planSpawnEdit(sp_map, sp_tgt, edit).has_changes &&
                !sp_doc.canUndo(),
            "unchanged SpawnPropertyEdit must skip history cleanly");

    SpawnPropertyEdit bad_edit = edit;
    bad_edit.creature_edits[0].spawn_time = 0;
    require(PropertyValidator::validateSpawnEdit(bad_edit).hasErrors(),
            "spawn_time=0 must fail validateSpawnEdit");
    bad_edit.creature_edits[0].spawn_time = 86401;
    require(PropertyValidator::validateSpawnEdit(bad_edit).hasErrors(),
            "spawn_time=86401 must fail validateSpawnEdit");

    edit.radius = 4;
    edit.npc_radius = 2;
    edit.creature_edits[0].spawn_time = 120;
    edit.creature_edits[1].spawn_time = 90;
    edit.creature_edits[2].spawn_time = 180;
    require(PropertyValidator::validateSpawnEdit(edit).isValid(),
            "valid spawn + creature_edits must pass validation");

    const size_t notifies_before = sp_doc.notifyCalls();
    const auto plan = PropertyPlanner::planSpawnEdit(sp_map, sp_tgt, edit);
    require(plan.has_changes && plan.spawn_changed &&
                plan.creature_changes.size() == 3u,
            "planSpawnEdit must include spawn + 3 creature diffs");

    const auto apply_res = PropertyApplier::applySpawnEdit(sp_doc, sp_doc, plan);
    require(apply_res.applied && apply_res.mutated_positions.size() == 3u &&
                sp_doc.notifyCalls() == notifies_before + 1u &&
                t_center->getSpawn()->radius == 4 &&
                t_center->getSpawn()->npc_radius == 2 &&
                t_mon_in->getCreature()->spawn_time == 120 &&
                t_npc_in->getCreature()->spawn_time == 90 &&
                t_center->getCreature()->spawn_time == 180 &&
                t_npc_out->getCreature()->spawn_time == 60,
            "applySpawnEdit must update spawn + all edited creatures atomically");

    require(!sp_doc.undo().empty() && t_center->getSpawn()->radius == 3 &&
                t_center->getSpawn()->npc_radius == 1 &&
                t_mon_in->getCreature()->spawn_time == 45 &&
                t_npc_in->getCreature()->spawn_time == 60 &&
                t_center->getCreature()->spawn_time == 50 && !sp_doc.canUndo(),
            "1-step Undo must revert spawn radii and all creature spawn_times");
    require(!sp_doc.redo().empty() && t_center->getSpawn()->radius == 4 &&
                t_center->getSpawn()->npc_radius == 2 &&
                t_mon_in->getCreature()->spawn_time == 120 &&
                t_npc_in->getCreature()->spawn_time == 90 &&
                t_center->getCreature()->spawn_time == 180,
            "1-step Redo must re-apply spawn radii and all creature spawn_times");

    // ABA safety: creature deleted before plan or between plan & apply
    SpawnPropertyEdit aba_edit =
        PropertyPlanner::readSpawnProperties(sp_map, *t_center->getSpawn());
    require(aba_edit.creature_edits.size() == 5u,
            "expanded (4, 2) radii must now collect all 5 creatures");
    for (auto &c : aba_edit.creature_edits) {
      c.spawn_time = 240;
    }
    (void)t_mon_in->removeCreature();
    const auto aba_plan = PropertyPlanner::planSpawnEdit(sp_map, sp_tgt, aba_edit);
    require(aba_plan.has_changes && !aba_plan.spawn_changed &&
                aba_plan.creature_changes.size() == 4u &&
                PropertyApplier::applySpawnEdit(sp_doc, sp_doc, aba_plan).applied &&
                !t_mon_in->hasCreature() &&
                t_npc_in->getCreature()->spawn_time == 240 &&
                t_center->getCreature()->spawn_time == 240 &&
                t_npc_out->getCreature()->spawn_time == 240 &&
                t_mon_out->getCreature()->spawn_time == 240,
            "ABA plan/apply must skip deleted creature and commit survivors");

    SpawnPropertyEdit stale_edit =
        PropertyPlanner::readSpawnProperties(sp_map, *t_center->getSpawn());
    for (auto &c : stale_edit.creature_edits) {
      if (c.pos == p_npc_in) {
        c.spawn_time = 300;
      }
    }
    const auto stale_plan =
        PropertyPlanner::planSpawnEdit(sp_map, sp_tgt, stale_edit);
    (void)t_npc_in->removeCreature();
    const size_t notifies_stale = sp_doc.notifyCalls();
    require(!PropertyApplier::applySpawnEdit(sp_doc, sp_doc, stale_plan).applied &&
                sp_doc.notifyCalls() == notifies_stale,
            "applySpawnEdit must no-op when only edited creature vanished before apply");
  }

  // 3. Split-mode SpawnBrush npc_radius=0 inherit, NPC-only sync, deferred creature delete + Undo/Redo
  {
    ChunkedMap wa_map;
    wa_map.createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 4, 4);
    wa_map.setFormatProfile(MapFormatProfile{
        .otbm_version = OtbmVersion::V5,
        .spawn_mode = SpawnStorageMode::SplitMonsterNpc});
    MockDocumentSession wa_doc(wa_map, &client);

    const Position sb_pos{15, 15, 7};
    Tile *sb_tile = wa_map.getOrCreateTile(sb_pos);
    sb_tile->setGround(cat.makeItem(100));
    Brushes::SpawnBrush spawn_brush;
    Brushes::DrawContext draw_ctx{};
    require(spawn_brush.drawWithRadius(wa_map, sb_tile, draw_ctx, 5) &&
                sb_tile->hasSpawn() && sb_tile->getSpawn()->isMonsterOnly() &&
                sb_tile->getSpawn()->radius == 5 &&
                sb_tile->getSpawn()->npc_radius == 0 &&
                !PropertyPlanner::readSpawnProperties(wa_map, *sb_tile->getSpawn())
                     .separate_npc_radius,
            "SpawnBrush on Split map must create Monster-only spawn with npc_radius=0");

    // Merging NpcSpawnBrush onto the same tile creates a dual spawn with distinct radii
    Brushes::SpawnBrush npc_spawn_brush(SpawnKind::Npc);
    require(npc_spawn_brush.drawWithRadius(wa_map, sb_tile, draw_ctx, 2) &&
                sb_tile->getSpawn()->hasMonsters() &&
                sb_tile->getSpawn()->hasNpcs() &&
                sb_tile->getSpawn()->radius == 5 &&
                sb_tile->getSpawn()->npc_radius == 2 &&
                PropertyPlanner::readSpawnProperties(wa_map, *sb_tile->getSpawn())
                    .separate_npc_radius,
            "NpcSpawnBrush merge with distinct radius must auto-enable separate_npc_radius");

    const Position npc_sp_pos{35, 35, 7};
    Tile *npc_sp_tile = wa_map.getOrCreateTile(npc_sp_pos);
    npc_sp_tile->setGround(cat.makeItem(100));
    npc_sp_tile->setSpawn(std::make_unique<Spawn>(npc_sp_pos, 0, SpawnKind::Npc, 3));
    const PropertyTarget npc_sp_tgt{PropertyTargetKind::Spawn, npc_sp_pos,
                                    npc_sp_tile->getSpawn()->getInstanceId(), {}};
    const auto npc_read =
        PropertyPlanner::readSpawnProperties(wa_map, *npc_sp_tile->getSpawn());
    require(!npc_read.separate_npc_radius && npc_read.radius == 3 &&
                !PropertyPlanner::planSpawnEdit(wa_map, npc_sp_tgt, npc_read)
                     .has_changes,
            "untouched NPC-only spawn must be a no-op with separate_npc_radius=false");
    const auto npc_sync_plan = PropertyPlanner::planSpawnEdit(
        wa_map, npc_sp_tgt, {.radius = 6, .npc_radius = std::nullopt});
    require(npc_sync_plan.has_changes && npc_sync_plan.radius == 0 &&
                npc_sync_plan.npc_radius == 6,
            "NPC-only spawn edit must update npc_radius without leaking into Monster radius");

    const Position cr_del_pos{16, 15, 7};
    const Position cr_keep_pos{15, 16, 7};
    Tile *t_del = wa_map.getOrCreateTile(cr_del_pos);
    t_del->setGround(cat.makeItem(100));
    t_del->setCreature(std::make_unique<Creature>("Amazon", 60, 2, false));
    Tile *t_keep = wa_map.getOrCreateTile(cr_keep_pos);
    t_keep->setGround(cat.makeItem(100));
    t_keep->setCreature(std::make_unique<Creature>("Cyclops", 75, 1, false));

    wa_doc.getSelectionService().selectCreature(&wa_map, cr_del_pos);
    const PropertyTarget sb_tgt{PropertyTargetKind::Spawn, sb_pos,
                                sb_tile->getSpawn()->getInstanceId(), {}};
    SpawnPropertyEdit del_edit =
        PropertyPlanner::readSpawnProperties(wa_map, *sb_tile->getSpawn());
    require(del_edit.creature_edits.size() == 2u &&
                del_edit.creature_edits[0].name == "Amazon" &&
                del_edit.creature_edits[1].name == "Cyclops",
            "spawn read collected both creatures");
    del_edit.radius = 6;
    del_edit.npc_radius = 0;
    del_edit.separate_npc_radius = false;
    del_edit.creature_edits[0].marked_for_delete = true;
    del_edit.creature_edits[0].spawn_time = 0; // skipped for deleted entry
    del_edit.creature_edits[1].spawn_time = 150;

    require(PropertyValidator::validateSpawnEdit(del_edit).isValid(),
            "validateSpawnEdit must skip spawn_time check on marked_for_delete entry");

    // P1-08: separate_npc_radius=true with npc_radius=0 and radius <= 0 must fail validation
    SpawnPropertyEdit bad_sep = del_edit;
    bad_sep.separate_npc_radius = true;
    bad_sep.npc_radius = 0;
    require(PropertyValidator::validateSpawnEdit(bad_sep).hasErrors(),
            "P1-08: separate_npc_radius=true with npc_radius=0 must fail validation");
    SpawnPropertyEdit bad_neg = del_edit;
    bad_neg.radius = -1;
    require(PropertyValidator::validateSpawnEdit(bad_neg).hasErrors(),
            "P1-08: radius=-1 must fail validateSpawnEdit");

    const auto del_plan = PropertyPlanner::planSpawnEdit(wa_map, sb_tgt, del_edit);
    require(del_plan.has_changes && del_plan.spawn_changed &&
                del_plan.creature_deletes.size() == 1u &&
                del_plan.creature_deletes[0].pos == cr_del_pos &&
                del_plan.creature_changes.size() == 1u &&
                del_plan.creature_changes[0].pos == cr_keep_pos,
            "planSpawnEdit must route marked_for_delete to creature_deletes only");

    const size_t hist_before = wa_doc.getHistoryManager().entryCount();
    require(PropertyApplier::applySpawnEdit(wa_doc, wa_doc, del_plan).applied &&
                wa_doc.getHistoryManager().entryCount() == hist_before + 1u &&
                sb_tile->getSpawn()->radius == 6 &&
                sb_tile->getSpawn()->npc_radius == 0 && !t_del->hasCreature() &&
                !wa_doc.getSelectionService().isCreatureSelected(cr_del_pos) &&
                t_keep->getCreature()->spawn_time == 150,
            "applySpawnEdit must commit radius + timer + delete in 1 atomic entry");

    require(!wa_doc.undo().empty() && sb_tile->getSpawn()->radius == 5 &&
                sb_tile->getSpawn()->npc_radius == 2 && t_del->hasCreature() &&
                t_del->getCreature()->name == "Amazon" &&
                wa_doc.getSelectionService().isCreatureSelected(cr_del_pos) &&
                t_keep->getCreature()->spawn_time == 75 &&
                !wa_doc.redo().empty() && !t_del->hasCreature() &&
                sb_tile->getSpawn()->radius == 6 &&
                t_keep->getCreature()->spawn_time == 150,
            "1-step Undo/Redo must round-trip deferred creature delete, selection, timer, and radius");
  }
}

void testRotateCrossTierRebucket() {
  // P2-01: applyItemRotate re-buckets item when rotated target changes stack tier
  ItemDefinitionStore store;
  ItemType ground; ground.server_id = 100; ground.client_id = 100; ground.group = ItemGroup::Ground;
  ItemType common; common.server_id = 950; common.client_id = 950; common.flags = ItemFlag::Rotatable; common.rotateTo = 951;
  ItemType onTop;  onTop.server_id = 951;  onTop.client_id = 951;  onTop.flags = ItemFlag::OnTop | ItemFlag::Rotatable; onTop.rotateTo = 950;
  ItemType other;  other.server_id = 952;  other.client_id = 952;
  store.setItems({ground, common, onTop, other});

  ClientDataService client;
  client.getMutableItemDefinitionStore().setItems(store.getItemTypes());

  ChunkedMap map;
  map.createNew(32, 32, 1098);
  MockDocumentSession doc(map, &client);
  const Position p{5, 5, 7};
  Tile *t = map.getOrCreateTile(p);
  t->emplaceGround(100, store.getItemTypeByServerId(100));
  auto iCommon = ItemFactory::create(950, store.getItemTypeByServerId(950));
  auto iOther = ItemFactory::create(952, store.getItemTypeByServerId(952));
  t->addItem(std::move(iCommon)); // idx 0 (Common)
  t->addItem(std::move(iOther));  // idx 1 (Common)
  const uint64_t rot_id = t->getItem(0)->getInstanceId();

  const PropertyTarget tgt{PropertyTargetKind::Item, p, rot_id, {}};
  const auto plan = TileActionService::planItemRotate(map, tgt, &store, false);
  require(plan.has_changes && TileActionService::applyItemRotate(doc, doc, plan).applied,
          "P2-01: cross-tier rotate failed");
  require(t->getItem(0)->getServerId() == 952u && t->getItem(1)->getServerId() == 951u,
          "P2-01: rotating Common(950) into OnTop(951) must re-bucket after Common(952)");
}

} // namespace

int main() {
  try {
    PropertyServiceCatalog catalog;
    testBorderClassificationAndStackReorder(catalog);
    testRotateDoorSwitchFlagsDeleteAndSurvivingTarget(catalog);
    testUnifiedAndSplitSpawnNormalizationAndBatchEdits(catalog);
    testRotateCrossTierRebucket();
    std::cout << "TileActionServiceTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "TileActionServiceTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
