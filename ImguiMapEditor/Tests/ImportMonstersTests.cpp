#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "IO/SpawnXmlReader.h"
#include "Presentation/Dialogs/ImportMonstersController.h"
#include "Services/ClientDataService.h"
#include "Services/Selection/SelectionService.h"
#include "Tests/TestTempDir.h"
#include "UI/Dialogs/Import/ImportMonstersDialog.h"
#include <array>
#include <exception>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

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
  return path;
}

Domain::ItemType makeItemType(uint32_t server_id, Domain::ItemGroup group) {
  Domain::ItemType type;
  type.server_id = server_id;
  type.client_id = server_id;
  type.group = group;
  return type;
}

struct GroundFixture {
  Domain::ItemDefinitionStore store;
  const Domain::ItemType *ground = nullptr;
  const Domain::ItemType *item = nullptr;

  GroundFixture() {
    store.setItems({makeItemType(100, Domain::ItemGroup::Ground),
                    makeItemType(200, Domain::ItemGroup::None)});
    ground = store.getItemTypeByServerId(100);
    item = store.getItemTypeByServerId(200);
    require(ground != nullptr && item != nullptr, "Fixture item types missing");
  }

  void putGround(Domain::ChunkedMap &map, const Domain::Position &pos) const {
    auto g = std::make_unique<Domain::Item>(ground->server_id);
    g->setType(ground);
    map.getOrCreateTile(pos)->setGround(std::move(g));
  }

  void putGrounds(Domain::ChunkedMap &map,
                  std::initializer_list<Domain::Position> positions) const {
    for (const auto &p : positions) {
      putGround(map, p);
    }
  }
};

void putSpawn(Domain::ChunkedMap &map, const Domain::Position &pos,
              int32_t radius,
              Domain::SpawnKind kind = Domain::SpawnKind::Monster |
                                       Domain::SpawnKind::Npc,
              int32_t npc_radius = 0) {
  map.getTile(pos)->setSpawn(
      std::make_unique<Domain::Spawn>(pos, radius, kind, npc_radius));
}

void putCreature(Domain::ChunkedMap &map, const Domain::Position &pos,
                 const std::string &name, bool is_npc = false,
                 int32_t spawn_time = 60, int32_t dir = 2) {
  map.getTile(pos)->setCreature(
      std::make_unique<Domain::Creature>(name, spawn_time, dir, is_npc));
}

void populateClientCreatures(const std::filesystem::path &dir,
                             Services::ClientDataService &client_data) {
  const auto creatures_path = writeTempFile(
      dir, "creatures.xml",
      R"xml(<?xml version="1.0" encoding="UTF-8"?><creatures>
  <creature name="Rat" type="monster" looktype="21"/>
  <creature name="Sam" type="npc" looktype="128"/>
  <creature name="Shadow" type="monster" looktype="300"/>
  <creature name="Shadow" type="npc" looktype="400"/>
</creatures>)xml");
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
  require(old_tile && old_tile->hasGround() && !old_tile->hasSpawn() &&
              !old_tile->hasCreature(),
          "Old tile ground must remain while spawn/creature are removed");

  const auto *center_tile = map.getTile(overlap_center);
  require(center_tile && center_tile->hasSpawn() &&
              center_tile->getSpawn()->radius == 2 &&
              center_tile->hasCreature() &&
              center_tile->getCreature()->name == "Rat" &&
              center_tile->getCreature()->spawn_time == 45 &&
              center_tile->getCreature()->direction == 1 &&
              center_tile->getCreature()->outfit.lookType == 21,
          "Overlap center spawn or Rat attributes/outfit mismatch");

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
  GroundFixture fx;
  Services::ClientDataService client_data;
  populateClientCreatures(dir, client_data);
  Domain::ChunkedMap map;
  Domain::History::HistoryManager history;

  const Domain::Position old_pos{50, 50, 7};
  const Domain::Position overlap_center{100, 100, 7};
  const Domain::Position overlap_offset{101, 100, 7};
  const Domain::Position npc_pos{200, 200, 7};
  const Domain::Position new_tile_pos{250, 250, 7};
  fx.putGrounds(map, {old_pos, overlap_center, overlap_offset, npc_pos});
  putSpawn(map, old_pos, 4);
  putCreature(map, old_pos, "OldSpider");
  putSpawn(map, overlap_center, 5);
  putCreature(map, overlap_offset, "OldDragon", false, 120, 0);
  map.clearChanges();

  const auto xml_path = writeTempFile(
      dir, "replace_all.xml",
      R"xml(<?xml version="1.0" encoding="UTF-8"?><spawns>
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
</spawns>)xml");

  const auto res = Controller::importSpawns(
      map, history, {.source_path = xml_path, .merge_mode = MergeMode::ReplaceAll},
      &client_data);
  require(res.success && res.hasMutations() && res.spawns_removed == 2 &&
              res.creatures_removed == 2 && res.spawns_imported == 3 &&
              res.creatures_imported == 4 && map.hasChanges() &&
              history.entryCount() == 1,
          "ReplaceAll import result or history mismatch");
  verifyReplaceAllPostState(map, old_pos, overlap_center, overlap_offset,
                            npc_pos, new_tile_pos);
  require(Controller::formatSummaryMessage(res, MergeMode::ReplaceAll)
              .find("Replaced 2 spawn(s)") != std::string::npos,
          "ReplaceAll summary message mismatch");

  require(!history.undo(&map, &fx.store).empty() && !history.canUndo() &&
              history.canRedo(),
          "ReplaceAll undo failed");
  require(map.getTile(old_pos)->getSpawn()->radius == 4 &&
              map.getTile(old_pos)->getCreature()->name == "OldSpider" &&
              map.getTile(overlap_center)->getSpawn()->radius == 5 &&
              !map.getTile(overlap_center)->hasCreature() &&
              map.getTile(overlap_offset)->getCreature()->name == "OldDragon" &&
              !map.getTile(npc_pos)->hasSpawn() &&
              !map.getTile(npc_pos)->hasCreature() &&
              map.getTile(npc_pos)->hasGround() &&
              map.getTile(new_tile_pos) == nullptr,
          "ReplaceAll undo did not restore exact pre-import state");

  require(!history.redo(&map, &fx.store).empty() && history.canUndo() &&
              !history.canRedo(),
          "ReplaceAll redo failed");
  verifyReplaceAllPostState(map, old_pos, overlap_center, overlap_offset,
                            npc_pos, new_tile_pos);
}

void testMergeModeAndUndoRedo(const std::filesystem::path &dir) {
  GroundFixture fx;
  Domain::ChunkedMap map;
  Domain::History::HistoryManager history;

  const Domain::Position untouched_pos{50, 50, 7};
  const Domain::Position merge_center{100, 100, 7};
  const Domain::Position merge_empty_offset{101, 100, 7};
  const Domain::Position merge_npc_conflict{102, 100, 7};
  const Domain::Position added_center{200, 200, 7};
  fx.putGrounds(map, {untouched_pos, merge_center, merge_empty_offset,
                      merge_npc_conflict, added_center});
  putSpawn(map, untouched_pos, 2);
  putCreature(map, untouched_pos, "Spider");
  putSpawn(map, merge_center, 3, Domain::SpawnKind::Monster, 0);
  putCreature(map, merge_center, "Bug");
  putCreature(map, merge_npc_conflict, "Guide", true);
  map.clearChanges();

  const auto xml_path = writeTempFile(
      dir, "merge_spawns.xml",
      R"xml(<?xml version="1.0" encoding="UTF-8"?><spawns>
  <spawn centerx="100" centery="100" centerz="7" radius="6">
    <monster name="Rat" x="0" y="0" spawntime="50" direction="1" weight="25"/>
    <monster name="Troll" x="1" y="0" spawntime="60"/>
    <monster name="Orc" x="2" y="0" spawntime="60"/>
  </spawn>
  <spawn centerx="200" centery="200" centerz="7" radius="2">
    <monster name="Wolf" x="0" y="0" spawntime="60"/>
  </spawn>
</spawns>)xml");

  const auto res = Controller::importSpawns(
      map, history, {.source_path = xml_path, .merge_mode = MergeMode::Merge});
  require(res.success && res.hasMutations() && res.spawns_imported == 1 &&
              res.spawns_merged == 1 && res.creatures_imported == 3 &&
              res.creatures_skipped == 1 && history.entryCount() == 1,
          "Merge import counts or history mismatch");
  require(map.getTile(untouched_pos)->getSpawn()->radius == 2 &&
              map.getTile(untouched_pos)->getCreature()->name == "Spider",
          "Merge should preserve untouched spawns");

  const auto *mc_tile = map.getTile(merge_center);
  require(mc_tile->getSpawn()->radius == 6 &&
              mc_tile->getCreature()->name == "Bug" &&
              mc_tile->getCreature()->alternatives.size() == 1 &&
              mc_tile->getCreature()->alternatives[0].name == "Rat" &&
              mc_tile->getCreature()->alternatives[0].weight == 25u &&
              mc_tile->getCreature()->alternatives[0].spawn_time == 50,
          "Merge should expand radius and append colliding monster alternative");
  require(map.getTile(merge_empty_offset)->hasCreature() &&
              map.getTile(merge_empty_offset)->getCreature()->name == "Troll" &&
              map.getTile(merge_npc_conflict)->getCreature()->name == "Guide" &&
              map.getTile(merge_npc_conflict)->getCreature()->is_npc &&
              map.getTile(added_center)->hasSpawn() &&
              map.getTile(added_center)->getSpawn()->radius == 2 &&
              map.getTile(added_center)->getCreature()->name == "Wolf",
          "Merge tile placement or NPC conflict state mismatch");

  require(!history.undo(&map, &fx.store).empty() &&
              map.getTile(merge_center)->getSpawn()->radius == 3 &&
              map.getTile(merge_center)->getCreature()->name == "Bug" &&
              map.getTile(merge_center)->getCreature()->alternatives.empty() &&
              !map.getTile(merge_empty_offset)->hasCreature() &&
              !map.getTile(added_center)->hasSpawn() &&
              !map.getTile(added_center)->hasCreature() &&
              map.getTile(untouched_pos)->getCreature()->name == "Spider",
          "Merge undo state mismatch");
  require(!history.redo(&map, &fx.store).empty() &&
              map.getTile(merge_center)->getSpawn()->radius == 6 &&
              map.getTile(merge_center)->getCreature()->alternatives.size() == 1 &&
              map.getTile(merge_empty_offset)->getCreature()->name == "Troll" &&
              map.getTile(added_center)->getCreature()->name == "Wolf",
          "Merge redo state mismatch");
}

void testSkipDuplicatesAndUndoRedo(const std::filesystem::path &dir) {
  GroundFixture fx;
  Domain::ChunkedMap map;
  Domain::History::HistoryManager history;

  const Domain::Position conflict_center{100, 100, 7};
  const Domain::Position orphan_offset{104, 100, 7};
  const Domain::Position fresh_center{200, 200, 7};
  const Domain::Position creature_conflict{201, 200, 7};
  fx.putGrounds(map, {conflict_center, orphan_offset, fresh_center,
                      creature_conflict});
  putSpawn(map, conflict_center, 1);
  putCreature(map, conflict_center, "Rat");
  putCreature(map, creature_conflict, "Bear");
  map.clearChanges();

  const auto xml_path = writeTempFile(
      dir, "skip_duplicates.xml",
      R"xml(<?xml version="1.0" encoding="UTF-8"?><spawns>
  <spawn centerx="100" centery="100" centerz="7" radius="5">
    <monster name="Orc" x="0" y="0" spawntime="60"/>
    <monster name="Troll" x="4" y="0" spawntime="60"/>
  </spawn>
  <spawn centerx="200" centery="200" centerz="7" radius="2">
    <monster name="Wolf" x="0" y="0" spawntime="60"/>
    <monster name="Deer" x="1" y="0" spawntime="60"/>
  </spawn>
</spawns>)xml");

  const ImportOptions opts{.source_path = xml_path,
                           .merge_mode = MergeMode::SkipDuplicates};
  const auto res = Controller::importSpawns(map, history, opts);
  require(res.success && res.hasMutations() && res.spawns_skipped == 1 &&
              res.spawns_imported == 1 && res.creatures_skipped == 3 &&
              res.creatures_imported == 1 && history.entryCount() == 1,
          "SkipDuplicates counts or history mismatch");
  require(map.getTile(conflict_center)->getSpawn()->radius == 1 &&
              map.getTile(conflict_center)->getCreature()->name == "Rat" &&
              map.getTile(conflict_center)->getCreature()->alternatives.empty() &&
              !map.getTile(orphan_offset)->hasCreature() &&
              map.getTile(fresh_center)->hasSpawn() &&
              map.getTile(fresh_center)->getSpawn()->radius == 2 &&
              map.getTile(fresh_center)->getCreature()->name == "Wolf" &&
              map.getTile(creature_conflict)->getCreature()->name == "Bear" &&
              map.getTile(creature_conflict)->getCreature()->alternatives.empty(),
          "SkipDuplicates post-import map state mismatch");

  const auto repeat = Controller::importSpawns(map, history, opts);
  require(repeat.success && !repeat.hasMutations() &&
              repeat.spawns_skipped == 2 && repeat.creatures_skipped == 4 &&
              history.entryCount() == 1 &&
              Controller::formatSummaryMessage(repeat, MergeMode::SkipDuplicates)
                      .find("No changes applied") != std::string::npos,
          "Repeat SkipDuplicates import should be a zero-mutation no-op");

  require(!history.undo(&map, &fx.store).empty() &&
              !map.getTile(fresh_center)->hasSpawn() &&
              !map.getTile(fresh_center)->hasCreature() &&
              map.getTile(conflict_center)->getSpawn()->radius == 1 &&
              map.getTile(creature_conflict)->getCreature()->name == "Bear",
          "SkipDuplicates undo state mismatch");
  require(!history.redo(&map, &fx.store).empty() &&
              map.getTile(fresh_center)->hasSpawn() &&
              map.getTile(fresh_center)->getCreature()->name == "Wolf",
          "SkipDuplicates redo state mismatch");
}

void testSplitMonsterAndNpcXmlFormats(const std::filesystem::path &dir) {
  GroundFixture fx;
  Domain::ChunkedMap map;
  Domain::History::HistoryManager history;

  const Domain::Position center{120, 120, 7};
  const Domain::Position npc_offset{121, 120, 7};
  fx.putGrounds(map, {center, npc_offset});

  const auto monster_xml = writeTempFile(
      dir, "split-monster.xml",
      R"xml(<?xml version="1.0"?><monsters><monster centerx="120" centery="120" centerz="7" radius="2"><monster name="Demon" x="0" y="0" z="7" spawntime="90" weight="100"/></monster></monsters>)xml");
  const auto npc_xml = writeTempFile(
      dir, "split-npc.xml",
      R"xml(<?xml version="1.0"?><npcs><npc centerx="120" centery="120" centerz="7" radius="4"><npc name="Eremo" x="1" y="0" z="7" spawntime="60"/></npc></npcs>)xml");

  const auto r1 = Controller::importSpawns(
      map, history, {.source_path = monster_xml, .merge_mode = MergeMode::Merge});
  require(r1.success && r1.spawns_imported == 1 && r1.creatures_imported == 1 &&
              map.getTile(center)->getSpawn()->hasMonsters() &&
              !map.getTile(center)->getSpawn()->hasNpcs() &&
              map.getTile(center)->getCreature()->weight == 100u,
          "Split <monsters> import mismatch");

  const auto r2 = Controller::importSpawns(
      map, history, {.source_path = npc_xml, .merge_mode = MergeMode::Merge});
  const auto *spawn = map.getTile(center)->getSpawn();
  require(r2.success && r2.spawns_merged == 1 && r2.creatures_imported == 1 &&
              spawn && spawn->hasMonsters() && spawn->hasNpcs() &&
              spawn->radius == 2 && spawn->npc_radius == 4 &&
              map.getTile(npc_offset)->hasCreature() &&
              map.getTile(npc_offset)->getCreature()->name == "Eremo" &&
              map.getTile(npc_offset)->getCreature()->is_npc,
          "Split <npcs> merge import mismatch");

  require(!history.undo(&map, &fx.store).empty() &&
              map.getTile(center)->getSpawn()->hasMonsters() &&
              !map.getTile(center)->getSpawn()->hasNpcs() &&
              !map.getTile(npc_offset)->hasCreature(),
          "Split NPC undo mismatch");
  require(!history.redo(&map, &fx.store).empty() &&
              map.getTile(center)->getSpawn()->hasNpcs() &&
              map.getTile(center)->getSpawn()->npc_radius == 4 &&
              map.getTile(npc_offset)->hasCreature(),
          "Split NPC redo mismatch");
}

void testErrorHandlingAndEdgeCases(const std::filesystem::path &dir) {
  GroundFixture fx;
  Domain::ChunkedMap map;
  Domain::History::HistoryManager history;

  const Domain::Position keep_pos{10, 10, 7};
  fx.putGround(map, keep_pos);
  putSpawn(map, keep_pos, 3);
  putCreature(map, keep_pos, "Rat");
  map.clearChanges();

  auto assertUnchanged = [&]() {
    require(map.getTile(keep_pos)->hasSpawn() &&
                map.getTile(keep_pos)->getSpawn()->radius == 3 &&
                map.getTile(keep_pos)->hasCreature() &&
                map.getTile(keep_pos)->getCreature()->name == "Rat" &&
                !map.hasChanges() && history.entryCount() == 0 &&
                !history.canUndo(),
            "Failed or empty-merge import must not mutate map or history");
  };

  const auto malformed_path =
      writeTempFile(dir, "malformed.xml", "<spawns><spawn centerx=\"10\"");
  const auto wrong_root_path = writeTempFile(
      dir, "wrong_root.xml",
      "<?xml version=\"1.0\"?><houses><house houseid=\"1\"/></houses>");
  for (const auto &bad_path :
       {std::filesystem::path{}, dir / "nonexistent.xml", malformed_path,
        wrong_root_path}) {
    const auto bad = Controller::importSpawns(
        map, history,
        {.source_path = bad_path, .merge_mode = MergeMode::ReplaceAll});
    require(!bad.success && !bad.error.empty(),
            "Invalid input must fail with an error message");
    assertUnchanged();
  }

  const auto empty_xml =
      writeTempFile(dir, "empty.xml", "<?xml version=\"1.0\"?><spawns/>");
  const auto empty_merge = Controller::importSpawns(
      map, history, {.source_path = empty_xml, .merge_mode = MergeMode::Merge});
  require(empty_merge.success && !empty_merge.hasMutations(),
          "Empty <spawns/> in Merge mode should be a no-op");
  assertUnchanged();

  const auto empty_replace = Controller::importSpawns(
      map, history,
      {.source_path = empty_xml, .merge_mode = MergeMode::ReplaceAll});
  require(empty_replace.success && empty_replace.hasMutations() &&
              empty_replace.spawns_removed == 1 &&
              empty_replace.creatures_removed == 1 &&
              !map.getTile(keep_pos)->hasSpawn() &&
              !map.getTile(keep_pos)->hasCreature() && history.entryCount() == 1,
          "Empty <spawns/> in ReplaceAll mode should clear existing spawns");
  require(!history.undo(&map, &fx.store).empty() &&
              map.getTile(keep_pos)->hasSpawn() &&
              map.getTile(keep_pos)->hasCreature() &&
              !history.redo(&map, &fx.store).empty() &&
              !map.getTile(keep_pos)->hasSpawn() &&
              !map.getTile(keep_pos)->hasCreature(),
          "Empty ReplaceAll undo/redo failed");

  const auto missing_tile_xml = writeTempFile(
      dir, "missing_tile.xml",
      R"xml(<?xml version="1.0"?><spawns><spawn centerx="300" centery="300" centerz="7" radius="3"><monster name="Rat" x="0" y="0" spawntime="60"/><monster name="Ghost" x="2" y="0" spawntime="60"/></spawn></spawns>)xml");
  const auto void_res = Controller::importSpawns(
      map, history,
      {.source_path = missing_tile_xml, .merge_mode = MergeMode::Merge});
  require(void_res.success && void_res.spawns_imported == 1 &&
              void_res.creatures_imported == 1 &&
              map.getTile({300, 300, 7}) != nullptr &&
              map.getTile({300, 300, 7})->hasCreature() &&
              map.getTile({302, 300, 7}) == nullptr,
          "Creature on missing tile should be skipped while center imports");
}

void testMergeIdempotencyAndAlternativeDeduplication(
    const std::filesystem::path &dir) {
  GroundFixture fx;
  Domain::ChunkedMap map;
  Domain::History::HistoryManager history;

  const Domain::Position overlap_pos{150, 150, 7};
  const Domain::Position fresh_pos{151, 150, 7};
  fx.putGrounds(map, {overlap_pos, fresh_pos});
  putSpawn(map, overlap_pos, 2);
  putCreature(map, overlap_pos, "Bug");
  map.clearChanges();

  const auto xml_path = writeTempFile(
      dir, "idempotent_merge.xml",
      R"xml(<?xml version="1.0" encoding="UTF-8"?><spawns>
  <spawn centerx="150" centery="150" centerz="7" radius="2">
    <monster name="Bug" x="0" y="0" spawntime="60" direction="2"/>
    <monster name="Rat" x="0" y="0" spawntime="50" direction="1" weight="60"/>
    <monster name="Cave Rat" x="0" y="0" spawntime="70" direction="3" weight="40"/>
    <monster name="Wolf" x="1" y="0" spawntime="60" direction="2" weight="70"/>
    <monster name="Dire Wolf" x="1" y="0" spawntime="60" direction="1" weight="30"/>
  </spawn>
</spawns>)xml");

  const ImportOptions opts{.source_path = xml_path,
                           .merge_mode = MergeMode::Merge};
  const auto first = Controller::importSpawns(map, history, opts);
  require(first.success && first.hasMutations() &&
              first.creatures_imported == 4 && first.creatures_skipped == 1 &&
              history.entryCount() == 1,
          "Initial Merge import mismatch");

  const auto *ov = map.getTile(overlap_pos)->getCreature();
  const auto *fr = map.getTile(fresh_pos)->getCreature();
  require(ov && ov->name == "Bug" && ov->alternatives.size() == 2 &&
              ov->alternatives[0].name == "Rat" &&
              ov->alternatives[1].name == "Cave Rat" && fr &&
              fr->name == "Wolf" && fr->weight == 70u &&
              fr->alternatives.size() == 1 &&
              fr->alternatives[0].name == "Dire Wolf",
          "Initial Merge primary/alternatives mismatch");

  map.clearChanges();
  const auto repeat = Controller::importSpawns(map, history, opts);
  require(repeat.success && !repeat.hasMutations() &&
              repeat.creatures_imported == 0 && repeat.creatures_skipped == 5 &&
              repeat.spawns_skipped == 1 && !map.hasChanges() &&
              history.entryCount() == 1 &&
              map.getTile(overlap_pos)->getCreature()->alternatives.size() == 2 &&
              map.getTile(fresh_pos)->getCreature()->alternatives.size() == 1,
          "Repeat Merge of identical XML must be idempotent without duplicate alternatives");

  const auto extra_xml = writeTempFile(
      dir, "idempotent_merge_variant.xml",
      R"xml(<?xml version="1.0"?><spawns><spawn centerx="150" centery="150" centerz="7" radius="2"><monster name="Rat" x="0" y="0" spawntime="50" direction="1" weight="60"/><monster name="Rat" x="0" y="0" spawntime="50" direction="1" weight="90"/></spawn></spawns>)xml");
  const ImportOptions extra_opts{.source_path = extra_xml,
                                 .merge_mode = MergeMode::Merge};
  const auto third = Controller::importSpawns(map, history, extra_opts);
  const auto fourth = Controller::importSpawns(map, history, extra_opts);
  require(third.success && third.hasMutations() &&
              third.creatures_imported == 1 && third.creatures_skipped == 1 &&
              fourth.success && !fourth.hasMutations() &&
              map.getTile(overlap_pos)->getCreature()->alternatives.size() == 3 &&
              history.entryCount() == 2,
          "Distinct weight tuple must append once and stay idempotent");

  require(!history.undo(&map, &fx.store).empty() &&
              map.getTile(overlap_pos)->getCreature()->alternatives.size() == 2 &&
              !history.undo(&map, &fx.store).empty() &&
              map.getTile(overlap_pos)->getCreature()->alternatives.empty() &&
              !map.getTile(fresh_pos)->hasCreature(),
          "Idempotent Merge undo failed");
  require(!history.redo(&map, &fx.store).empty() &&
              map.getTile(overlap_pos)->getCreature()->alternatives.size() == 2 &&
              map.getTile(fresh_pos)->getCreature()->alternatives.size() == 1 &&
              !history.redo(&map, &fx.store).empty() &&
              map.getTile(overlap_pos)->getCreature()->alternatives.size() == 3,
          "Idempotent Merge redo failed");
}

void testCaseInsensitiveTagsAndKindStrictAlternatives(
    const std::filesystem::path &dir) {
  GroundFixture fx;
  Services::ClientDataService client_data;
  populateClientCreatures(dir, client_data);
  Domain::ChunkedMap map;
  Domain::History::HistoryManager history;

  const Domain::Position mon_pos{180, 180, 7};
  const Domain::Position npc_pos{181, 180, 7};
  fx.putGrounds(map, {mon_pos, npc_pos});

  const auto upper_monsters_xml = writeTempFile(
      dir, "UPPER_MONSTERS.xml",
      R"xml(<?xml version="1.0" encoding="UTF-8"?><MONSTERS>
  <MONSTER centerx="180" centery="180" centerz="7" radius="2">
    <MONSTER name="Rat" x="0" y="0" z="7" spawntime="60" weight="50"/>
    <MONSTER name="Shadow" x="0" y="0" z="7" spawntime="60" weight="25"/>
    <MONSTER name="Sam" x="0" y="0" z="7" spawntime="60" weight="15"/>
    <MONSTER name="UnknownAlt" x="0" y="0" z="7" spawntime="60" weight="10"/>
  </MONSTER>
</MONSTERS>)xml");
  const auto upper_npcs_xml = writeTempFile(
      dir, "UPPER_NPCS.xml",
      R"xml(<?xml version="1.0" encoding="UTF-8"?><NPCS>
  <NPC centerx="180" centery="180" centerz="7" radius="3">
    <NPC name="Shadow" x="1" y="0" z="7" spawntime="60"/>
  </NPC>
</NPCS>)xml");
  const auto upper_spawns_xml = writeTempFile(
      dir, "UPPER_SPAWNS.xml",
      R"xml(<?xml version="1.0"?><SPAWNS><SPAWN centerx="180" centery="180" centerz="7" radius="2"><MONSTER name="Rat" x="0" y="0" spawntime="60"/><NPC name="Sam" x="1" y="0" spawntime="60"/></SPAWN></SPAWNS>)xml");

  const auto parsed_mon = IO::SpawnXmlReader::parseFile(upper_monsters_xml);
  const auto parsed_npc = IO::SpawnXmlReader::parseFile(upper_npcs_xml);
  const auto parsed_spawns = IO::SpawnXmlReader::parseFile(upper_spawns_xml);
  require(parsed_mon.success && parsed_mon.spawns.size() == 1 &&
              parsed_mon.spawns[0].creatures.size() == 4 &&
              parsed_mon.incoming_kind == Domain::SpawnKind::Monster &&
              !parsed_mon.npc_split_context,
          "parseFile failed on uppercase <MONSTERS>");
  require(parsed_npc.success && parsed_npc.spawns.size() == 1 &&
              parsed_npc.spawns[0].creatures.size() == 1 &&
              parsed_npc.incoming_kind == Domain::SpawnKind::Npc &&
              parsed_npc.npc_split_context &&
              parsed_npc.spawns[0].creatures[0].is_npc,
          "parseFile failed on uppercase <NPCS>");
  require(parsed_spawns.success && parsed_spawns.spawns.size() == 1 &&
              parsed_spawns.spawns[0].creatures.size() == 2 &&
              !parsed_spawns.spawns[0].creatures[0].is_npc &&
              parsed_spawns.spawns[0].creatures[1].is_npc &&
              !map.getTile(mon_pos)->hasSpawn() &&
              !map.getTile(npc_pos)->hasCreature(),
          "parseFile failed on uppercase <SPAWNS> or mutated map");

  const auto mon_res = Controller::importSpawns(
      map, history,
      {.source_path = upper_monsters_xml, .merge_mode = MergeMode::Merge},
      &client_data);
  const auto *mon = map.getTile(mon_pos)->getCreature();
  require(mon_res.success && mon_res.spawns_imported == 1 &&
              mon_res.creatures_imported == 4 && mon && !mon->is_npc &&
              mon->name == "Rat" && mon->outfit.lookType == 21 &&
              mon->alternatives.size() == 3,
          "Uppercase <MONSTERS> import or alternatives mismatch");

  const auto *shadow_mon = client_data.getCreatureType("Shadow", false);
  const auto *shadow_npc = client_data.getCreatureType("Shadow", true);
  const auto *sam_mon = client_data.getCreatureType("Sam", false);
  const auto *sam_npc = client_data.getCreatureType("Sam", true);
  const auto *unknown_mon = client_data.getCreatureType("UnknownAlt", false);
  require(shadow_mon && shadow_mon->outfit.lookType == 300 && shadow_npc &&
              shadow_npc->outfit.lookType == 400 && sam_mon &&
              !sam_mon->is_npc && sam_mon->outfit.lookType == 0 && sam_npc &&
              sam_npc->is_npc && sam_npc->outfit.lookType == 128 &&
              unknown_mon && !unknown_mon->is_npc &&
              client_data.getCreatureType("UnknownAlt", true) == nullptr,
          "Kind-strict alternative outfit/type stamping mismatch");

  const auto npc_res = Controller::importSpawns(
      map, history,
      {.source_path = upper_npcs_xml, .merge_mode = MergeMode::Merge},
      &client_data);
  const auto *npc = map.getTile(npc_pos)->getCreature();
  require(npc_res.success && npc_res.spawns_merged == 1 &&
              npc_res.creatures_imported == 1 && npc && npc->is_npc &&
              npc->name == "Shadow" && npc->outfit.lookType == 400,
          "Uppercase <NPCS> Shadow must receive NPC outfit 400");

  require(!history.undo(&map, &fx.store).empty() &&
              !map.getTile(npc_pos)->hasCreature() &&
              !map.getTile(mon_pos)->getSpawn()->hasNpcs() &&
              !history.undo(&map, &fx.store).empty() &&
              !map.getTile(mon_pos)->hasSpawn() &&
              !map.getTile(mon_pos)->hasCreature(),
          "Undo of uppercase <MONSTERS>/<NPCS> failed");
  require(!history.redo(&map, &fx.store).empty() &&
              map.getTile(mon_pos)->getCreature()->alternatives.size() == 3 &&
              !history.redo(&map, &fx.store).empty() &&
              map.getTile(npc_pos)->getCreature()->is_npc &&
              map.getTile(npc_pos)->getCreature()->outfit.lookType == 400,
          "Redo of uppercase <MONSTERS>/<NPCS> failed");
}

void testPruneStaleSelectionPreservesGroundAndItems(
    const std::filesystem::path &dir) {
  GroundFixture fx;
  Domain::ChunkedMap map;
  Domain::History::HistoryManager history;
  Services::Selection::SelectionService selection;

  const Domain::Position old_pos{60, 60, 7};
  const Domain::Position other_pos{61, 60, 7};
  fx.putGrounds(map, {old_pos, other_pos});
  for (const auto &p : {old_pos, other_pos}) {
    auto stacked = std::make_unique<Domain::Item>(fx.item->server_id);
    stacked->setType(fx.item);
    map.getTile(p)->addItem(std::move(stacked));
  }
  putSpawn(map, old_pos, 2);
  putCreature(map, old_pos, "OldRat");
  selection.selectTile(&map, old_pos);
  selection.selectTile(&map, other_pos);

  // Merge mode keeps existing selected spawn/creature intact
  const std::array<Domain::Position, 1> merge_positions{old_pos};
  Controller::pruneStaleSelection(selection, map, merge_positions,
                                  MergeMode::Merge);
  require(selection.isSpawnSelected(old_pos) &&
              selection.isCreatureSelected(old_pos),
          "Merge prune must preserve surviving spawn and creature selection");

  const auto empty_xml =
      writeTempFile(dir, "empty_prune.xml", "<?xml version=\"1.0\"?><spawns/>");
  const auto res = Controller::importSpawns(
      map, history,
      {.source_path = empty_xml, .merge_mode = MergeMode::ReplaceAll});
  require(res.success && res.hasMutations(), "ReplaceAll prune setup failed");

  Controller::pruneStaleSelection(selection, map, res.affected_positions,
                                  MergeMode::ReplaceAll);
  require(!selection.isSpawnSelected(old_pos) &&
              !selection.isCreatureSelected(old_pos) &&
              selection.isGroundSelected(old_pos) &&
              selection.isItemSelected(old_pos, 0) &&
              selection.isGroundSelected(other_pos) &&
              selection.isItemSelected(other_pos, 0),
          "ReplaceAll prune must drop removed spawn/creature while keeping ground/items");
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
    testMergeIdempotencyAndAlternativeDeduplication(temp.path);
    testCaseInsensitiveTagsAndKindStrictAlternatives(temp.path);
    testPruneStaleSelectionPreservesGroundAndItems(temp.path);
    std::cout << "ImportMonstersTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "ImportMonstersTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
