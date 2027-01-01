#include "Application/Coordination/OperationCoordinator.h"
#include "Application/MapTabManager.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/MapInstance.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "IO/SpawnXmlReader.h"
#include "Presentation/Dialogs/ImportMonstersController.h"
#include "Services/ClientDataService.h"
#include "Services/CreatureImportService.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/Selection/SelectionService.h"
#include "Tests/FeedbackTestSupport.h"
#include "Tests/ImportMonstersMergeCases.h"
#include "Tests/TestTempDir.h"
#include "UI/Dialogs/Import/ImportMonstersDialog.h"
#include "Tests/TestEntry.h"
#include <array>
#include <chrono>
#include <exception>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <thread>

namespace {

using namespace ImportMonstersTestSupport;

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
  const uint32_t rev_before = map.getRevision();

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

  const auto res = importSpawnsForTest(
      map, history, {.source_path = xml_path, .merge_mode = MergeMode::ReplaceAll},
      &client_data);
  require(res.success && res.hasMutations() && res.spawns_removed == 2 &&
              res.creatures_removed == 2 && res.spawns_imported == 3 &&
              res.creatures_imported == 4 && map.getRevision() != rev_before &&
              history.canUndo(),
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
  const auto res = importSpawnsForTest(map, history, opts);
  require(res.success && res.hasMutations() && res.spawns_skipped == 1 &&
              res.spawns_imported == 1 && res.creatures_skipped == 3 &&
              res.creatures_imported == 1 && history.canUndo(),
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

  const auto repeat = importSpawnsForTest(map, history, opts);
  require(repeat.success && !repeat.hasMutations() &&
              repeat.spawns_skipped == 2 && repeat.creatures_skipped == 4 &&
              history.canUndo() &&
              Controller::formatSummaryMessage(repeat, MergeMode::SkipDuplicates)
                      .find("No changes applied") != std::string::npos,
          "Repeat SkipDuplicates import should be a zero-mutation no-op");

  require(!history.undo(&map, &fx.store).empty() && !history.canUndo() &&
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

  const auto r1 = importSpawnsForTest(
      map, history, {.source_path = monster_xml, .merge_mode = MergeMode::Merge});
  require(r1.success && r1.spawns_imported == 1 && r1.creatures_imported == 1 &&
              map.getTile(center)->getSpawn()->hasMonsters() &&
              !map.getTile(center)->getSpawn()->hasNpcs() &&
              map.getTile(center)->getCreature()->weight == 100u,
          "Split <monsters> import mismatch");

  const auto r2 = importSpawnsForTest(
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
  const uint32_t rev_before = map.getRevision();

  auto assertUnchanged = [&]() {
    require(map.getTile(keep_pos)->hasSpawn() &&
                map.getTile(keep_pos)->getSpawn()->radius == 3 &&
                map.getTile(keep_pos)->hasCreature() &&
                map.getTile(keep_pos)->getCreature()->name == "Rat" &&
                map.getRevision() == rev_before && !history.canUndo(),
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
    const auto bad = importSpawnsForTest(
        map, history,
        {.source_path = bad_path, .merge_mode = MergeMode::ReplaceAll});
    require(!bad.success && !bad.error.empty(),
            "Invalid input must fail with an error message");
    assertUnchanged();
  }

  const auto empty_xml =
      writeTempFile(dir, "empty.xml", "<?xml version=\"1.0\"?><spawns/>");
  const auto empty_merge = importSpawnsForTest(
      map, history, {.source_path = empty_xml, .merge_mode = MergeMode::Merge});
  require(empty_merge.success && !empty_merge.hasMutations(),
          "Empty <spawns/> in Merge mode should be a no-op");
  assertUnchanged();

  const auto empty_replace = importSpawnsForTest(
      map, history,
      {.source_path = empty_xml, .merge_mode = MergeMode::ReplaceAll});
  require(empty_replace.success && empty_replace.hasMutations() &&
              empty_replace.spawns_removed == 1 &&
              empty_replace.creatures_removed == 1 &&
              !map.getTile(keep_pos)->hasSpawn() &&
              !map.getTile(keep_pos)->hasCreature() && history.canUndo(),
          "Empty <spawns/> in ReplaceAll mode should clear existing spawns");
  require(!history.undo(&map, &fx.store).empty() && !history.canUndo() &&
              map.getTile(keep_pos)->hasSpawn() &&
              map.getTile(keep_pos)->hasCreature() &&
              !history.redo(&map, &fx.store).empty() &&
              !map.getTile(keep_pos)->hasSpawn() &&
              !map.getTile(keep_pos)->hasCreature(),
          "Empty ReplaceAll undo/redo failed");

  const auto missing_tile_xml = writeTempFile(
      dir, "missing_tile.xml",
      R"xml(<?xml version="1.0"?><spawns><spawn centerx="300" centery="300" centerz="7" radius="3"><monster name="Rat" x="0" y="0" spawntime="60"/><monster name="Ghost" x="2" y="0" spawntime="60"/></spawn></spawns>)xml");
  const auto void_res = importSpawnsForTest(
      map, history,
      {.source_path = missing_tile_xml, .merge_mode = MergeMode::Merge});
  require(void_res.success && void_res.spawns_imported == 1 &&
              void_res.creatures_imported == 1 &&
              map.getTile({300, 300, 7}) != nullptr &&
              map.getTile({300, 300, 7})->hasCreature() &&
              map.getTile({302, 300, 7}) == nullptr,
          "Creature on missing tile should be skipped while center imports");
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

  const auto mon_res = importSpawnsForTest(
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
              !sam_mon->is_npc && sam_mon->missing && !sam_mon->standard &&
              sam_mon->outfit == Domain::kDefaultUnknownCreatureOutfit &&
              sam_npc && sam_npc->is_npc && !sam_npc->missing &&
              sam_npc->outfit.lookType == 128 &&
              unknown_mon && !unknown_mon->is_npc && unknown_mon->missing &&
              client_data.getCreatureType("UnknownAlt", true) == nullptr,
          "Kind-strict alternative outfit/type stamping mismatch");

  const auto npc_res = importSpawnsForTest(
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
  const auto res = importSpawnsForTest(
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

void testRestampCoLocatedNpcWarningsAndDialogReset(
    const std::filesystem::path &dir) {
  GroundFixture fx;
  Services::ClientDataService client_data;
  populateClientCreatures(dir, client_data);

  // P2-3: CreatureImportService::restampMapCreatures must restamp BOTH monster and
  // co-located NPC on the same tile (not skip NPC via getCreature()).
  {
    Domain::ChunkedMap map;
    const Domain::Position pos{40, 40, 7};
    fx.putGround(map, pos);
    Domain::Tile *tile = map.getTile(pos);
    tile->setMonster(std::make_unique<Domain::Creature>("Rat", 60, 0, false));
    tile->setNpc(std::make_unique<Domain::Creature>("Sam", 60, 0, true));
    const size_t updated =
        Services::CreatureImportService::restampMapCreatures(map, client_data);
    require(updated == 2u && tile->getMonster()->outfit.lookType == 21u &&
                tile->getNpc()->outfit.lookType == 128u,
            "P2-3: restampMapCreatures must update both co-located monster and NPC");
  }

  auto drain = [](MapEditor::AppLogic::OperationCoordinator &coord) {
    MapEditor::TestSupport::drainCoordinator(coord);
  };

  // P2-3: ImportMonstersController forwards warnings from both Definitions and Spawns
  {
    MapEditor::AppLogic::MapTabManager tabs;
    auto map = std::make_unique<Domain::ChunkedMap>();
    map->createNew(64, 64, 1098);
    fx.putGround(*map, {10, 10, 7});
    tabs.openMap(std::move(map), dir / "warn_target.otbm");

    Services::UserFeedback::FeedbackService feedback;
    MapEditor::AppLogic::OperationCoordinator op_coord;
    Controller ctrl;

    // 1. Definition XML with a missing referenced file emits parse warnings
    const auto def_xml = writeTempFile(
        dir, "defs_with_warn.xml",
        R"xml(<?xml version="1.0"?><monsters>
  <monster name="MissingFileMonster" file="does_not_exist.xml"/>
  <monster name="InlineGoblin" looktype="61"/>
</monsters>)xml");
    ctrl.startImport(
        {.tab_manager = &tabs,
         .client_data = &client_data,
         .feedback = &feedback,
         .operation_runner = &op_coord},
        {.source_path = def_xml,
         .import_mode = UI::ImportMonstersDialog::ImportMode::Definitions});
    drain(op_coord);
    const auto def_warn_modal = feedback.frontModal();
    require(def_warn_modal != nullptr &&
                def_warn_modal->kind ==
                    Services::UserFeedback::ModalKind::Warnings &&
                def_warn_modal->title == "Import Monsters/NPCs Warnings",
            "P2-3: commitDefinitionImport must forward warnings to IFeedbackSink::postWarnings");
    feedback.resolveFrontWarnings();

    // 2. Spawn XML with radius=0 emits parse warning; spawntime<10 silently normalizes to 10s
    const auto spawn_xml = writeTempFile(
        dir, "spawns_with_warn.xml",
        R"xml(<?xml version="1.0"?><spawns>
  <spawn centerx="10" centery="10" centerz="7" radius="0">
    <monster name="Rat" x="0" y="0" spawntime="2"/>
  </spawn>
</spawns>)xml");
    ctrl.startImport(
        {.tab_manager = &tabs,
         .client_data = &client_data,
         .feedback = &feedback,
         .operation_runner = &op_coord},
        {.source_path = spawn_xml,
         .merge_mode = MergeMode::Merge,
         .import_mode = UI::ImportMonstersDialog::ImportMode::Spawns});
    drain(op_coord);
    const auto spawn_warn_modal = feedback.frontModal();
    require(spawn_warn_modal != nullptr &&
                spawn_warn_modal->kind ==
                    Services::UserFeedback::ModalKind::Warnings &&
                spawn_warn_modal->title == "Import Spawns Warnings",
            "P2-3: commitSpawnImport must forward parsed.warnings to IFeedbackSink::postWarnings");
    require(std::ranges::none_of(
                spawn_warn_modal->details,
                [](const std::string &w) {
                  return w.find("spawntime") != std::string::npos;
                }),
            "Normalizing spawntime < 10s must not emit a warning in Import Spawns Warnings");
    const Domain::Tile *rat_tile =
        tabs.getActiveSession()->getMap()->getTile({10, 10, 7});
    require(rat_tile && rat_tile->getMonster() &&
                rat_tile->getMonster()->spawn_time ==
                    Config::Spawn::MIN_SPAWN_TIME,
            "Imported Rat spawntime=2 must silently normalize to MIN_SPAWN_TIME (10s)");
    feedback.resolveFrontWarnings();
  }

  // P2-7: ImportMonstersDialog::setOptions clears stale path on empty source_path
  {
    const auto dummy = writeTempFile(dir, "dlg_reset.xml", "<spawns/>");
    UI::ImportMonstersDialog dlg;
    dlg.show();
    dlg.setSourcePath(dummy);
    dlg.setInlineError("Previous picker error");
    require(dlg.getOptions().source_path == dummy && !dlg.getInlineError().empty(),
            "ImportMonstersDialog precondition failed");
    dlg.setOptions(UI::ImportMonstersDialog::ImportOptions{});
    require(dlg.getOptions().source_path.empty() && dlg.getInlineError().empty(),
            "ImportMonstersDialog::setOptions with empty path must reset state");
  }

  // MIN_SPAWN_TIME=10 clamping on primary + alternatives and split-file ReplaceAll scoping
  {
    Domain::ChunkedMap map;
    map.createNew(64, 64, 1525,
                  Domain::toRawOtbmVersion(Domain::OtbmVersion::V5), 0, 0);
    map.setFormatProfile(
        Domain::resolveDefaultProfileForFamily(Domain::ServerFamily::Canary));
    fx.putGround(map, {10, 10, 7});
    fx.putGround(map, {20, 20, 7});
    Domain::Tile *t_mon = map.getTile({10, 10, 7});
    Domain::Tile *t_npc = map.getTile({20, 20, 7});
    t_mon->setSpawn(std::make_unique<Domain::Spawn>(
        Domain::Position{10, 10, 7}, 2, Domain::SpawnKind::Monster, 0));
    t_mon->setMonster(
        std::make_unique<Domain::Creature>("OldOrc", 60, 0, false));
    t_npc->setSpawn(std::make_unique<Domain::Spawn>(
        Domain::Position{20, 20, 7}, 0, Domain::SpawnKind::Npc, 2));
    t_npc->setNpc(
        std::make_unique<Domain::Creature>("ExistingSam", 60, 2, true));

    const auto mon_xml = writeTempFile(
        dir, "split_clamp-monster.xml",
        "<monsters>\n"
        "  <monster centerx=\"10\" centery=\"10\" centerz=\"7\" radius=\"2\">\n"
        "    <monster name=\"Dragon\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"3\"/>\n"
        "    <monster name=\"Dragon Lord\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"2\"/>\n"
        "  </monster>\n"
        "</monsters>\n");

    Domain::History::HistoryManager history;
    ImportOptions opts;
    opts.source_path = mon_xml;
    opts.import_mode = UI::ImportMonstersDialog::ImportMode::Spawns;
    opts.merge_mode = MergeMode::ReplaceAll;
    const auto res = importSpawnsForTest(map, history, opts, &client_data);
    require(res.success && t_mon->hasMonster() &&
                t_mon->getMonster()->name == "Dragon" &&
                t_mon->getMonster()->spawn_time == Config::Spawn::MIN_SPAWN_TIME &&
                t_mon->getMonster()->alternatives.size() == 1u &&
                t_mon->getMonster()->alternatives[0].spawn_time ==
                    Config::Spawn::MIN_SPAWN_TIME,
            "ImportMonstersController must clamp spawn_time >= MIN_SPAWN_TIME (10s) on primary and alternatives");
    require(t_npc->hasSpawn() && t_npc->getSpawn()->isNpcOnly() &&
                t_npc->hasNpc() && t_npc->getNpc()->name == "ExistingSam",
            "ReplaceAll with <monsters> split XML must preserve existing NPCs and NPC spawns");
  }

  // Wave 3 regressions: nested OT index recursion, looksLikeSpawnContainer past
  // first child, mismatch/stem warnings, and full folder import skipping spawns.
  {
    const std::filesystem::path pack = dir / "ot_folder_pack";
    const auto nested_idx = writeTempFile(
        pack / "sub", "boss_index.xml",
        "<monsters><monster name=\"BossOne\" file=\"boss_one.xml\"/></monsters>");
    (void)nested_idx;
    (void)writeTempFile(
        pack / "sub", "boss_one.xml",
        "<monster name=\"BossOne\"><look type=\"35\"/></monster>");
    (void)writeTempFile(
        pack / "npc", "vendor_01.xml",
        "<npc name=\"Alice\"><look type=\"128\"/></npc>");
    const auto root_idx = writeTempFile(
        pack, "root_index.xml",
        "<monsters>"
        "  <monster file=\"sub/boss_index.xml\"/>"
        "  <monster name=\"Alice\" file=\"npc/vendor_01.xml\"/>"
        "</monsters>");
    const auto nested_res = IO::OtCreatureXmlReader::read(root_idx);
    require(nested_res.success && nested_res.creatures.size() == 2u,
            "OtCreatureXmlReader must recurse into nested index XMLs");
    const bool found_boss = std::ranges::any_of(nested_res.creatures, [](const auto &c) {
      return c && c->name == "BossOne" && !c->is_npc;
    });
    const bool found_npc = std::ranges::any_of(nested_res.creatures, [](const auto &c) {
      return c && c->name == "vendor_01" && c->is_npc;
    });
    require(found_boss && found_npc && nested_res.warnings.size() >= 2u,
            "OtCreatureXmlReader must respect standalone <npc> root and warn on mismatch & stem name");

    const auto delayed_spawn = writeTempFile(
        dir, "delayed_spawn.xml",
        "<monsters>"
        "  <note text=\"header\"/>"
        "  <monster centerx=\"10\" centery=\"10\" centerz=\"7\" radius=\"1\">"
        "    <monster name=\"Rat\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"60\"/>"
        "  </monster>"
        "</monsters>");
    require(IO::OtCreatureXmlReader::classifyXmlFile(delayed_spawn) ==
                IO::CreatureXmlFileKind::SpawnPlacements,
            "classifyXmlFile must detect spawn coordinates beyond the first child element");

    (void)writeTempFile(
        pack, "stray-monster.xml",
        "<monsters><monster centerx=\"1\" centery=\"1\" centerz=\"7\" radius=\"1\"/></monsters>");
    const auto dir_res = IO::OtCreatureXmlReader::read(pack);
    require(dir_res.success && dir_res.creatures.size() >= 2u &&
                std::ranges::any_of(dir_res.warnings, [](const std::string &w) {
                  return w.find("stray-monster.xml") != std::string::npos;
                }),
            "OtCreatureXmlReader directory import must load definitions and skip spawn XMLs");

    // ImportMonstersDialog::setSourcePath auto-switches mode on spawn XML and allows folder in Definitions mode
    UI::ImportMonstersDialog dlg;
    dlg.show();
    dlg.setSourcePath(delayed_spawn);
    require(dlg.getOptions().import_mode ==
                UI::ImportMonstersDialog::ImportMode::Spawns,
            "ImportMonstersDialog::setSourcePath must auto-switch to Spawns mode for spawn XML");
    dlg.setSourcePath(pack);
    require(dlg.getOptions().import_mode ==
                UI::ImportMonstersDialog::ImportMode::Definitions,
            "ImportMonstersDialog::setSourcePath must switch to Definitions mode for folders");
  }
}

} // namespace

TME_TEST_MAIN(ImportMonstersTests) {
  try {
    TestHarness::ScopedTempDir temp("import_monsters_tests");
    testReplaceAllAndUndoRedo(temp.path);
    ImportMonstersMergeCases::testMergeModeAndUndoRedo(temp.path);
    testSkipDuplicatesAndUndoRedo(temp.path);
    testSplitMonsterAndNpcXmlFormats(temp.path);
    testErrorHandlingAndEdgeCases(temp.path);
    ImportMonstersMergeCases::testMergeIdempotencyAndAlternativeDeduplication(
        temp.path);
    ImportMonstersMergeCases::testSpawnXmlReaderRadiusExpansionInvalidation(
        temp.path);
    ImportMonstersMergeCases::testSpawnXmlReaderAlternativeDeduplication(
        temp.path);
    testCaseInsensitiveTagsAndKindStrictAlternatives(temp.path);
    testPruneStaleSelectionPreservesGroundAndItems(temp.path);
    testRestampCoLocatedNpcWarningsAndDialogReset(temp.path);
    std::cout << "ImportMonstersTests: ALL PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "ImportMonstersTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
