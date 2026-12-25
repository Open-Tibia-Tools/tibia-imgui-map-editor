#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/ImportMonstersController.h"
#include "Services/ClientDataService.h"
#include "Tests/TestTempDir.h"
#include "UI/Dialogs/Import/ImportMonstersDialog.h"
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace MapEditor;
using MergeMode = UI::ImportMonstersDialog::MergeMode;
using ImportOptions = UI::ImportMonstersDialog::ImportOptions;
using Controller = Presentation::ImportMonstersController;

void require(bool cond, const char *msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

std::filesystem::path writeTempFile(const std::filesystem::path &dir,
                                    const std::string &name,
                                    const std::string &content) {
  const auto path = dir / name;
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out.is_open()) {
    throw std::runtime_error("Failed to create temp XML file");
  }
  out << content;
  out.close();
  return path;
}

void putGround(Domain::ChunkedMap &map, const Domain::Position &pos,
               const Domain::ItemType *ground_type) {
  Domain::Tile *tile = map.getOrCreateTile(pos);
  auto ground = std::make_unique<Domain::Item>(ground_type->server_id);
  ground->setType(ground_type);
  tile->setGround(std::move(ground));
}

Domain::ItemType makeGroundType(uint32_t server_id) {
  Domain::ItemType type;
  type.server_id = server_id;
  type.client_id = server_id;
  type.group = Domain::ItemGroup::Ground;
  return type;
}

void populateClientCreatures(const std::filesystem::path &dir,
                             Services::ClientDataService &client_data) {
  const auto creatures_path = writeTempFile(
      dir, "creatures.xml",
      R"xml(<?xml version="1.0" encoding="UTF-8"?>
<creatures>
  <creature name="Rat" type="monster" looktype="21"/>
  <creature name="Sam" type="npc" looktype="128"/>
  <creature name="Shadow" type="monster" looktype="300"/>
  <creature name="Shadow" type="npc" looktype="400"/>
</creatures>
)xml");
  require(client_data.loadCreatureData(creatures_path),
          "Failed to load test creatures.xml");
}

void verifyReplaceAllPostState(const Domain::ChunkedMap &map,
                               const Domain::Position &old_pos,
                               const Domain::Position &overlap_center,
                               const Domain::Position &overlap_offset,
                               const Domain::Position &npc_pos,
                               const Domain::Position &new_tile_pos) {
  const auto *old_tile = map.getTile(old_pos);
  require(old_tile && old_tile->hasGround(), "Old tile ground should remain");
  require(!old_tile->hasSpawn() && !old_tile->hasCreature(),
          "Old spawn and creature should be removed");

  const auto *center_tile = map.getTile(overlap_center);
  require(center_tile && center_tile->hasSpawn() &&
              center_tile->getSpawn()->radius == 2,
          "Overlap spawn radius should be replaced with 2");
  require(center_tile->hasCreature() &&
              center_tile->getCreature()->name == "Rat" &&
              center_tile->getCreature()->spawn_time == 45 &&
              center_tile->getCreature()->direction == 1 &&
              center_tile->getCreature()->outfit.lookType == 21,
          "Rat creature attributes or outfit mismatch");

  const auto *offset_tile = map.getTile(overlap_offset);
  require(offset_tile && offset_tile->hasCreature() &&
              offset_tile->getCreature()->name == "Orc" &&
              offset_tile->getCreature()->alternatives.empty(),
          "Offset creature should be replaced with Orc");

  const auto *npc_tile = map.getTile(npc_pos);
  require(npc_tile && npc_tile->hasSpawn() && npc_tile->hasCreature() &&
              npc_tile->getCreature()->name == "Sam" &&
              npc_tile->getCreature()->is_npc &&
              npc_tile->getCreature()->outfit.lookType == 128,
          "NPC Sam mismatch");

  const auto *new_tile = map.getTile(new_tile_pos);
  require(new_tile && new_tile->hasSpawn() && new_tile->hasCreature() &&
              new_tile->getCreature()->name == "Shadow" &&
              new_tile->getCreature()->is_npc &&
              new_tile->getCreature()->outfit.lookType == 400,
          "Kind-strict NPC outfit stamping failed for colliding name");
}

void testReplaceAllAndUndoRedo(const std::filesystem::path &dir) {
  Domain::ItemDefinitionStore store;
  store.setItems({makeGroundType(100)});
  const Domain::ItemType *ground_type = store.getItemTypeByServerId(100);
  require(ground_type != nullptr, "Ground type missing from store");

  Services::ClientDataService client_data;
  populateClientCreatures(dir, client_data);

  Domain::ChunkedMap map;
  Domain::History::HistoryManager history;

  const Domain::Position old_pos{50, 50, 7};
  const Domain::Position overlap_center{100, 100, 7};
  const Domain::Position overlap_offset{101, 100, 7};
  const Domain::Position npc_pos{200, 200, 7};
  const Domain::Position new_tile_pos{250, 250, 7};

  for (const auto &p : {old_pos, overlap_center, overlap_offset, npc_pos}) {
    putGround(map, p, ground_type);
  }

  map.getTile(old_pos)->setSpawn(std::make_unique<Domain::Spawn>(old_pos, 4));
  map.getTile(old_pos)->setCreature(
      std::make_unique<Domain::Creature>("OldSpider", 60, 2, false));
  map.getTile(overlap_center)
      ->setSpawn(std::make_unique<Domain::Spawn>(overlap_center, 5));
  map.getTile(overlap_offset)
      ->setCreature(std::make_unique<Domain::Creature>("OldDragon", 120, 0, false));
  map.clearChanges();

  const auto xml_path = writeTempFile(
      dir, "replace_all.xml",
      R"xml(<?xml version="1.0" encoding="UTF-8"?>
<spawns>
  <spawn centerx="100" centery="100" centerz="7" radius="2">
    <monster name="Rat" x="0" y="0" spawntime="45" direction="1"/>
    <monster name="Orc" x="1" y="0" spawntime="70" direction="3"/>
  </spawn>
  <spawn centerx="200" centery="200" centerz="7" radius="3">
    <npc name="Sam" x="0" y="0" spawntime="60" direction="2"/>
  </spawn>
  <spawn centerx="250" centery="250" centerz="7" radius="2">
    <npc name="Shadow" x="0" y="0" spawntime="60" direction="0"/>
  </spawn>
</spawns>
)xml");

  const ImportOptions opts{.source_path = xml_path,
                           .merge_mode = MergeMode::ReplaceAll};
  const auto res = Controller::importSpawns(map, history, opts, &client_data);

  require(res.success && res.hasMutations(), "ReplaceAll import failed");
  require(res.spawns_removed == 2 && res.creatures_removed == 2,
          "ReplaceAll removed counts mismatch");
  require(res.spawns_imported == 3 && res.creatures_imported == 4,
          "ReplaceAll imported counts mismatch");
  require(map.hasChanges() && history.entryCount() == 1,
          "ReplaceAll map dirty or history count mismatch");

  verifyReplaceAllPostState(map, old_pos, overlap_center, overlap_offset,
                            npc_pos, new_tile_pos);
  const std::string summary =
      Controller::formatSummaryMessage(res, MergeMode::ReplaceAll);
  require(summary.find("Replaced 2 spawn(s)") != std::string::npos,
          "ReplaceAll summary message mismatch");

  // Undo restores exact pre-import state and removes newly created tile
  require(!history.undo(&map, &store).empty(), "ReplaceAll undo failed");
  require(!history.canUndo() && history.canRedo(),
          "History pointers after ReplaceAll undo mismatch");
  require(map.getTile(old_pos)->getSpawn()->radius == 4 &&
              map.getTile(old_pos)->getCreature()->name == "OldSpider",
          "Undo failed to restore old spawn/creature");
  require(map.getTile(overlap_center)->getSpawn()->radius == 5 &&
              !map.getTile(overlap_center)->hasCreature() &&
              map.getTile(overlap_offset)->getCreature()->name == "OldDragon",
          "Undo failed to restore overlap tiles");
  require(!map.getTile(npc_pos)->hasSpawn() &&
              !map.getTile(npc_pos)->hasCreature() &&
              map.getTile(npc_pos)->hasGround() &&
              map.getTile(new_tile_pos) == nullptr,
          "Undo failed to revert imported NPC / newly created tile");

  // Redo reproduces exact post-import state
  require(!history.redo(&map, &store).empty(), "ReplaceAll redo failed");
  require(history.canUndo() && !history.canRedo(),
          "History pointers after ReplaceAll redo mismatch");
  verifyReplaceAllPostState(map, old_pos, overlap_center, overlap_offset,
                            npc_pos, new_tile_pos);
}

void testMergeModeAndUndoRedo(const std::filesystem::path &dir) {
  Domain::ItemDefinitionStore store;
  const Domain::ItemType ground_def = makeGroundType(100);
  store.setItems({ground_def});
  const Domain::ItemType *ground_type = store.getItemTypeByServerId(100);

  Domain::ChunkedMap map;
  Domain::History::HistoryManager history;

  const Domain::Position untouched_pos{50, 50, 7};
  const Domain::Position merge_center{100, 100, 7};
  const Domain::Position merge_empty_offset{101, 100, 7};
  const Domain::Position merge_npc_conflict{102, 100, 7};
  const Domain::Position added_center{200, 200, 7};

  for (const auto &p : {untouched_pos, merge_center, merge_empty_offset,
                        merge_npc_conflict, added_center}) {
    putGround(map, p, ground_type);
  }

  map.getTile(untouched_pos)
      ->setSpawn(std::make_unique<Domain::Spawn>(untouched_pos, 2));
  map.getTile(untouched_pos)
      ->setCreature(std::make_unique<Domain::Creature>("Spider", 60, 2, false));

  map.getTile(merge_center)
      ->setSpawn(std::make_unique<Domain::Spawn>(merge_center, 3,
                                                 Domain::SpawnKind::Monster, 0));
  map.getTile(merge_center)
      ->setCreature(std::make_unique<Domain::Creature>("Bug", 60, 2, false));
  map.getTile(merge_npc_conflict)
      ->setCreature(std::make_unique<Domain::Creature>("Guide", 60, 2, true));
  map.clearChanges();

  const auto xml_path = writeTempFile(
      dir, "merge_spawns.xml",
      R"xml(<?xml version="1.0" encoding="UTF-8"?>
<spawns>
  <spawn centerx="100" centery="100" centerz="7" radius="6">
    <monster name="Rat" x="0" y="0" spawntime="50" direction="1" weight="25"/>
    <monster name="Troll" x="1" y="0" spawntime="60"/>
    <monster name="Orc" x="2" y="0" spawntime="60"/>
  </spawn>
  <spawn centerx="200" centery="200" centerz="7" radius="2">
    <monster name="Wolf" x="0" y="0" spawntime="60"/>
  </spawn>
</spawns>
)xml");

  const ImportOptions opts{.source_path = xml_path,
                           .merge_mode = MergeMode::Merge};
  const auto res = Controller::importSpawns(map, history, opts);

  require(res.success && res.hasMutations(), "Merge import should succeed");
  require(res.spawns_imported == 1, "Merge should add 1 new spawn");
  require(res.spawns_merged == 1, "Merge should expand 1 existing spawn");
  require(res.creatures_imported == 3,
          "Merge should import 3 creatures (1 alternative + 2 new)");
  require(res.creatures_skipped == 1,
          "Merge should skip monster colliding with existing NPC");
  require(history.entryCount() == 1,
          "Merge should commit exactly one history transaction");

  // Existing untouched spawn remains intact
  require(map.getTile(untouched_pos)->getSpawn()->radius == 2 &&
              map.getTile(untouched_pos)->getCreature()->name == "Spider",
          "Merge should preserve untouched spawns");

  // Overlapping spawn expanded 3 -> 6 and Rat appended as alternative to Bug
  const auto *mc_tile = map.getTile(merge_center);
  require(mc_tile->getSpawn()->radius == 6,
          "Merge should expand overlapping spawn radius to 6");
  require(mc_tile->getCreature()->name == "Bug" &&
              mc_tile->getCreature()->alternatives.size() == 1 &&
              mc_tile->getCreature()->alternatives[0].name == "Rat" &&
              mc_tile->getCreature()->alternatives[0].weight == 25u &&
              mc_tile->getCreature()->alternatives[0].spawn_time == 50,
          "Merge should append colliding monster as alternative");

  require(map.getTile(merge_empty_offset)->hasCreature() &&
              map.getTile(merge_empty_offset)->getCreature()->name == "Troll",
          "Merge should add Troll to empty tile");
  require(map.getTile(merge_npc_conflict)->getCreature()->name == "Guide" &&
              map.getTile(merge_npc_conflict)->getCreature()->is_npc,
          "Merge should preserve existing NPC on conflict");
  require(map.getTile(added_center)->hasSpawn() &&
              map.getTile(added_center)->getSpawn()->radius == 2 &&
              map.getTile(added_center)->getCreature()->name == "Wolf",
          "Merge should add non-overlapping Wolf spawn");

  // Undo restores original radius 3, empty alternatives, removes Troll & Wolf
  require(!history.undo(&map, &store).empty(), "Merge undo failed");
  require(map.getTile(merge_center)->getSpawn()->radius == 3,
          "Merge undo did not restore radius 3");
  require(map.getTile(merge_center)->getCreature()->name == "Bug" &&
              map.getTile(merge_center)->getCreature()->alternatives.empty(),
          "Merge undo did not remove appended alternative");
  require(!map.getTile(merge_empty_offset)->hasCreature(),
          "Merge undo did not remove Troll");
  require(!map.getTile(added_center)->hasSpawn() &&
              !map.getTile(added_center)->hasCreature(),
          "Merge undo did not remove added Wolf spawn");
  require(map.getTile(untouched_pos)->getCreature()->name == "Spider",
          "Merge undo altered untouched Spider");

  // Redo restores merged state
  require(!history.redo(&map, &store).empty(), "Merge redo failed");
  require(map.getTile(merge_center)->getSpawn()->radius == 6 &&
              map.getTile(merge_center)->getCreature()->alternatives.size() == 1,
          "Merge redo failed on merged spawn/alternative");
  require(map.getTile(merge_empty_offset)->getCreature()->name == "Troll" &&
              map.getTile(added_center)->getCreature()->name == "Wolf",
          "Merge redo failed on added creatures");
}

void testSkipDuplicatesAndUndoRedo(const std::filesystem::path &dir) {
  Domain::ItemDefinitionStore store;
  const Domain::ItemType ground_def = makeGroundType(100);
  store.setItems({ground_def});
  const Domain::ItemType *ground_type = store.getItemTypeByServerId(100);

  Domain::ChunkedMap map;
  Domain::History::HistoryManager history;

  const Domain::Position conflict_center{100, 100, 7};
  const Domain::Position orphan_offset{104, 100, 7};
  const Domain::Position fresh_center{200, 200, 7};
  const Domain::Position creature_conflict{201, 200, 7};

  for (const auto &p :
       {conflict_center, orphan_offset, fresh_center, creature_conflict}) {
    putGround(map, p, ground_type);
  }

  // Existing radius-1 spawn at (100, 100, 7) and existing creature at (201, 200, 7)
  map.getTile(conflict_center)
      ->setSpawn(std::make_unique<Domain::Spawn>(conflict_center, 1));
  map.getTile(conflict_center)
      ->setCreature(std::make_unique<Domain::Creature>("Rat", 60, 2, false));
  map.getTile(creature_conflict)
      ->setCreature(std::make_unique<Domain::Creature>("Bear", 60, 2, false));
  map.clearChanges();

  const auto xml_path = writeTempFile(
      dir, "skip_duplicates.xml",
      R"xml(<?xml version="1.0" encoding="UTF-8"?>
<spawns>
  <spawn centerx="100" centery="100" centerz="7" radius="5">
    <monster name="Orc" x="0" y="0" spawntime="60"/>
    <monster name="Troll" x="4" y="0" spawntime="60"/>
  </spawn>
  <spawn centerx="200" centery="200" centerz="7" radius="2">
    <monster name="Wolf" x="0" y="0" spawntime="60"/>
    <monster name="Deer" x="1" y="0" spawntime="60"/>
  </spawn>
</spawns>
)xml");

  const ImportOptions opts{.source_path = xml_path,
                           .merge_mode = MergeMode::SkipDuplicates};
  const auto res = Controller::importSpawns(map, history, opts);

  require(res.success && res.hasMutations(),
          "SkipDuplicates import should succeed");
  require(res.spawns_skipped == 1 && res.spawns_imported == 1,
          "SkipDuplicates spawn counts mismatch");
  require(res.creatures_skipped == 3 && res.creatures_imported == 1,
          "SkipDuplicates creature counts mismatch");
  require(history.entryCount() == 1,
          "SkipDuplicates should record one history transaction");

  // Conflicting spawn untouched (radius stays 1, no alternatives, no orphan Troll)
  require(map.getTile(conflict_center)->getSpawn()->radius == 1,
          "SkipDuplicates must not expand conflicting spawn radius");
  require(map.getTile(conflict_center)->getCreature()->name == "Rat" &&
              map.getTile(conflict_center)->getCreature()->alternatives.empty(),
          "SkipDuplicates must not modify creature on conflicting spawn");
  require(!map.getTile(orphan_offset)->hasCreature(),
          "SkipDuplicates must not place orphan creature from skipped spawn");

  // Non-conflicting spawn & creature imported; existing Bear untouched
  require(map.getTile(fresh_center)->hasSpawn() &&
              map.getTile(fresh_center)->getSpawn()->radius == 2 &&
              map.getTile(fresh_center)->hasCreature() &&
              map.getTile(fresh_center)->getCreature()->name == "Wolf",
          "SkipDuplicates failed to import non-conflicting Wolf spawn");
  require(map.getTile(creature_conflict)->getCreature()->name == "Bear" &&
              map.getTile(creature_conflict)->getCreature()->alternatives.empty(),
          "SkipDuplicates must not append alternatives onto existing Bear");

  // Re-importing identical file in SkipDuplicates mode must be a clean no-op
  const auto repeat = Controller::importSpawns(map, history, opts);
  require(repeat.success && !repeat.hasMutations(),
          "Repeat SkipDuplicates import should produce zero mutations");
  require(repeat.spawns_skipped == 2 && repeat.creatures_skipped == 4,
          "Repeat SkipDuplicates should skip all 2 spawns and 4 creatures");
  require(history.entryCount() == 1,
          "No-op SkipDuplicates import must not push a history entry");
  const std::string noop_summary =
      Controller::formatSummaryMessage(repeat, MergeMode::SkipDuplicates);
  require(noop_summary.find("No changes applied") != std::string::npos,
          "No-op summary message mismatch");

  // Undo & redo of the first import
  require(!history.undo(&map, &store).empty(), "SkipDuplicates undo failed");
  require(!map.getTile(fresh_center)->hasSpawn() &&
              !map.getTile(fresh_center)->hasCreature(),
          "SkipDuplicates undo did not remove Wolf spawn");
  require(map.getTile(conflict_center)->getSpawn()->radius == 1 &&
              map.getTile(creature_conflict)->getCreature()->name == "Bear",
          "SkipDuplicates undo disturbed pre-existing entities");

  require(!history.redo(&map, &store).empty(), "SkipDuplicates redo failed");
  require(map.getTile(fresh_center)->hasSpawn() &&
              map.getTile(fresh_center)->getCreature()->name == "Wolf",
          "SkipDuplicates redo did not restore Wolf spawn");
}

void testSplitMonsterAndNpcXmlFormats(const std::filesystem::path &dir) {
  Domain::ItemDefinitionStore store;
  const Domain::ItemType ground_def = makeGroundType(100);
  store.setItems({ground_def});
  const Domain::ItemType *ground_type = store.getItemTypeByServerId(100);

  Domain::ChunkedMap map;
  Domain::History::HistoryManager history;

  const Domain::Position center{120, 120, 7};
  const Domain::Position npc_offset{121, 120, 7};
  putGround(map, center, ground_type);
  putGround(map, npc_offset, ground_type);

  const auto monster_xml = writeTempFile(
      dir, "split-monster.xml",
      R"xml(<?xml version="1.0" encoding="UTF-8"?>
<monsters>
  <monster centerx="120" centery="120" centerz="7" radius="2">
    <monster name="Demon" x="0" y="0" z="7" spawntime="90" weight="100"/>
  </monster>
</monsters>
)xml");

  const auto npc_xml = writeTempFile(
      dir, "split-npc.xml",
      R"xml(<?xml version="1.0" encoding="UTF-8"?>
<npcs>
  <npc centerx="120" centery="120" centerz="7" radius="4">
    <npc name="Eremo" x="1" y="0" z="7" spawntime="60"/>
  </npc>
</npcs>
)xml");

  const auto r1 = Controller::importSpawns(
      map, history, {.source_path = monster_xml, .merge_mode = MergeMode::Merge});
  require(r1.success && r1.spawns_imported == 1 && r1.creatures_imported == 1,
          "Split <monsters> import failed");
  require(map.getTile(center)->getSpawn()->hasMonsters() &&
              !map.getTile(center)->getSpawn()->hasNpcs() &&
              map.getTile(center)->getCreature()->weight == 100u,
          "Split <monsters> spawn kinds or weight mismatch");

  const auto r2 = Controller::importSpawns(
      map, history, {.source_path = npc_xml, .merge_mode = MergeMode::Merge});
  require(r2.success && r2.spawns_merged == 1 && r2.creatures_imported == 1,
          "Split <npcs> merge import failed");

  const auto *spawn = map.getTile(center)->getSpawn();
  require(spawn && spawn->hasMonsters() && spawn->hasNpcs() &&
              spawn->radius == 2 && spawn->npc_radius == 4,
          "Merged monster + NPC split spawn radii/kinds mismatch");
  require(map.getTile(npc_offset)->hasCreature() &&
              map.getTile(npc_offset)->getCreature()->name == "Eremo" &&
              map.getTile(npc_offset)->getCreature()->is_npc,
          "Split NPC Eremo not placed");

  // Undo second import restores monster-only spawn and removes Eremo
  require(!history.undo(&map, &store).empty(), "Split NPC undo failed");
  require(map.getTile(center)->getSpawn()->hasMonsters() &&
              !map.getTile(center)->getSpawn()->hasNpcs() &&
              !map.getTile(npc_offset)->hasCreature(),
          "Split NPC undo did not revert spawn kinds / NPC");

  // Redo restores merged spawn and Eremo
  require(!history.redo(&map, &store).empty(), "Split NPC redo failed");
  require(map.getTile(center)->getSpawn()->hasNpcs() &&
              map.getTile(center)->getSpawn()->npc_radius == 4 &&
              map.getTile(npc_offset)->hasCreature(),
          "Split NPC redo failed");
}

void testErrorHandlingAndEdgeCases(const std::filesystem::path &dir) {
  Domain::ItemDefinitionStore store;
  const Domain::ItemType ground_def = makeGroundType(100);
  store.setItems({ground_def});
  const Domain::ItemType *ground_type = store.getItemTypeByServerId(100);

  Domain::ChunkedMap map;
  Domain::History::HistoryManager history;

  const Domain::Position keep_pos{10, 10, 7};
  putGround(map, keep_pos, ground_type);
  map.getTile(keep_pos)->setSpawn(std::make_unique<Domain::Spawn>(keep_pos, 3));
  map.getTile(keep_pos)->setCreature(
      std::make_unique<Domain::Creature>("Rat", 60, 2, false));
  map.clearChanges();

  auto assertUnchanged = [&]() {
    require(map.getTile(keep_pos)->hasSpawn() &&
                map.getTile(keep_pos)->getSpawn()->radius == 3 &&
                map.getTile(keep_pos)->hasCreature() &&
                map.getTile(keep_pos)->getCreature()->name == "Rat",
            "Failed import must not mutate existing map spawns/creatures");
    require(!map.hasChanges(), "Failed import must not mark map dirty");
    require(history.entryCount() == 0 && !history.canUndo(),
            "Failed import must not push history entry");
  };

  // 1. Empty path
  const auto empty_path_res = Controller::importSpawns(
      map, history, {.source_path = {}, .merge_mode = MergeMode::ReplaceAll});
  require(!empty_path_res.success && !empty_path_res.error.empty(),
          "Empty path should fail with error message");
  assertUnchanged();

  // 2. Missing file in ReplaceAll mode must not clear existing spawns
  const auto missing_res = Controller::importSpawns(
      map, history,
      {.source_path = dir / "nonexistent.xml",
       .merge_mode = MergeMode::ReplaceAll});
  require(!missing_res.success && !missing_res.error.empty(),
          "Missing file should fail with error message");
  assertUnchanged();

  // 3. Malformed XML in ReplaceAll mode must not clear existing spawns
  const auto malformed_path =
      writeTempFile(dir, "malformed.xml", "<spawns><spawn centerx=\"10\"");
  const auto malformed_res = Controller::importSpawns(
      map, history,
      {.source_path = malformed_path, .merge_mode = MergeMode::ReplaceAll});
  require(!malformed_res.success && !malformed_res.error.empty(),
          "Malformed XML should fail with error message");
  assertUnchanged();

  // 4. Wrong root element in ReplaceAll mode must not clear existing spawns
  const auto wrong_root_path = writeTempFile(
      dir, "wrong_root.xml",
      "<?xml version=\"1.0\"?><houses><house houseid=\"1\"/></houses>");
  const auto wrong_root_res = Controller::importSpawns(
      map, history,
      {.source_path = wrong_root_path, .merge_mode = MergeMode::ReplaceAll});
  require(!wrong_root_res.success && !wrong_root_res.error.empty(),
          "Wrong XML root tag should fail with error message");
  assertUnchanged();

  // 5. Empty valid <spawns/> in Merge mode -> success, zero mutations, no history
  const auto empty_xml =
      writeTempFile(dir, "empty.xml", "<?xml version=\"1.0\"?><spawns/>");
  const auto empty_merge_res = Controller::importSpawns(
      map, history,
      {.source_path = empty_xml, .merge_mode = MergeMode::Merge});
  require(empty_merge_res.success && !empty_merge_res.hasMutations(),
          "Empty <spawns/> in Merge mode should succeed with no mutations");
  assertUnchanged();

  // 6. Empty valid <spawns/> in ReplaceAll mode clears existing spawns & is undoable
  const auto empty_replace_res = Controller::importSpawns(
      map, history,
      {.source_path = empty_xml, .merge_mode = MergeMode::ReplaceAll});
  require(empty_replace_res.success && empty_replace_res.hasMutations() &&
              empty_replace_res.spawns_removed == 1 &&
              empty_replace_res.creatures_removed == 1,
          "Empty <spawns/> in ReplaceAll mode should clear existing spawns");
  require(!map.getTile(keep_pos)->hasSpawn() &&
              !map.getTile(keep_pos)->hasCreature(),
          "ReplaceAll with empty <spawns/> did not clear tile");
  require(history.entryCount() == 1, "ReplaceAll empty should push 1 undo step");
  require(!history.undo(&map, &store).empty(), "Undo of empty ReplaceAll failed");
  require(map.getTile(keep_pos)->hasSpawn() &&
              map.getTile(keep_pos)->hasCreature(),
          "Undo of empty ReplaceAll did not restore existing spawn/creature");
  require(!history.redo(&map, &store).empty(), "Redo of empty ReplaceAll failed");
  require(!map.getTile(keep_pos)->hasSpawn() &&
              !map.getTile(keep_pos)->hasCreature(),
          "Redo of empty ReplaceAll did not re-clear tile");

  // 7. Creature referencing a missing (void) tile is skipped cleanly
  const auto missing_tile_xml = writeTempFile(
      dir, "missing_tile.xml",
      R"xml(<?xml version="1.0" encoding="UTF-8"?>
<spawns>
  <spawn centerx="300" centery="300" centerz="7" radius="3">
    <monster name="Rat" x="0" y="0" spawntime="60"/>
    <monster name="Ghost" x="2" y="0" spawntime="60"/>
  </spawn>
</spawns>
)xml");
  const auto void_res = Controller::importSpawns(
      map, history,
      {.source_path = missing_tile_xml, .merge_mode = MergeMode::Merge});
  require(void_res.success && void_res.spawns_imported == 1 &&
              void_res.creatures_imported == 1,
          "Creature on missing tile should be skipped while center imports");
  require(map.getTile({300, 300, 7}) != nullptr &&
              map.getTile({300, 300, 7})->hasCreature() &&
              map.getTile({302, 300, 7}) == nullptr,
          "Missing tile should remain null");
}

} // namespace

int main() {
  try {
    TestHarness::ScopedTempDir temp("import_monsters_tests");
    testReplaceAllAndUndoRedo(temp.path);
    testMergeModeAndUndoRedo(temp.path);
    testSkipDuplicatesAndUndoRedo(temp.path);
    testSplitMonsterAndNpcXmlFormats(temp.path);
    testErrorHandlingAndEdgeCases(temp.path);
    std::cout << "ImportMonstersTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "ImportMonstersTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
