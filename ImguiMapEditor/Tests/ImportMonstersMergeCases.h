#pragma once

#include "Core/Config.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Position.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Domain/FormatRules.h"
#include "IO/SpawnXmlReader.h"
#include "IO/Spawns/SpawnXmlModelUtils.h"
#include "Presentation/Dialogs/ImportMonstersController.h"
#include "Services/ClientDataService.h"
#include "UI/Dialogs/Import/ImportMonstersDialog.h"
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <stdexcept>
#include <string>

namespace ImportMonstersTestSupport {

using namespace MapEditor;
using MergeMode = UI::ImportMonstersDialog::MergeMode;
using ImportOptions = UI::ImportMonstersDialog::ImportOptions;
using Controller = Presentation::ImportMonstersController;

inline void require(bool cond, const char *msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

[[nodiscard]] inline Controller::ImportResult
importSpawnsForTest(Domain::ChunkedMap &map,
                    Domain::History::HistoryManager &history,
                    const ImportOptions &options,
                    Services::ClientDataService *client_data = nullptr) {
  if (options.source_path.empty()) {
    Controller::ImportResult result;
    result.error = "Source spawn XML path is empty";
    return result;
  }
  IO::SpawnReadOptions read_opts;
  read_opts.filter = IO::SpawnKindFilter::All;
  read_opts.rules = Domain::resolveFormatRules(
      map.getFormatProfile(), nullptr, map.getVersion().items_major_version,
      map.getVersion().items_minor_version);
  const auto parsed = IO::SpawnXmlReader::parseFile(options.source_path, read_opts);
  return Controller::applyParsedSpawns(map, history, parsed, options, client_data);
}

inline std::filesystem::path writeTempFile(const std::filesystem::path &dir,
                                           const std::string &name,
                                           const std::string &content) {
  if (!dir.empty()) {
    std::filesystem::create_directories(dir);
  }
  const auto path = dir / name;
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out.is_open()) {
    throw std::runtime_error("Failed to create temp XML file");
  }
  out << content;
  return path;
}

inline Domain::ItemType makeItemType(uint32_t server_id,
                                     Domain::ItemGroup group) {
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

inline void putSpawn(Domain::ChunkedMap &map, const Domain::Position &pos,
                     int32_t radius,
                     Domain::SpawnKind kind = Domain::SpawnKind::Monster |
                                              Domain::SpawnKind::Npc,
                     int32_t npc_radius = 0) {
  map.getTile(pos)->setSpawn(
      std::make_unique<Domain::Spawn>(pos, radius, kind, npc_radius));
}

inline void putCreature(Domain::ChunkedMap &map, const Domain::Position &pos,
                        const std::string &name, bool is_npc = false,
                        int32_t spawn_time = 60, int32_t dir = 2) {
  map.getTile(pos)->setCreature(
      std::make_unique<Domain::Creature>(name, spawn_time, dir, is_npc));
}

inline void populateClientCreatures(const std::filesystem::path &dir,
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

} // namespace ImportMonstersTestSupport

namespace ImportMonstersMergeCases {

using namespace ImportMonstersTestSupport;

inline void testMergeModeAndUndoRedo(const std::filesystem::path &dir) {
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

  const auto res = importSpawnsForTest(
      map, history, {.source_path = xml_path, .merge_mode = MergeMode::Merge});
  // P0-09 2-slot Tile: Orc (Monster) coexists with Guide (NPC) on merge_npc_conflict.
  require(res.success && res.hasMutations() && res.spawns_imported == 1 &&
              res.spawns_merged == 1 && res.creatures_imported == 4 &&
              res.creatures_skipped == 0 && history.canUndo(),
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
              map.getTile(merge_npc_conflict)->hasMonster() &&
              map.getTile(merge_npc_conflict)->getMonster()->name == "Orc" &&
              map.getTile(merge_npc_conflict)->hasNpc() &&
              map.getTile(merge_npc_conflict)->getNpc()->name == "Guide" &&
              map.getTile(added_center)->hasSpawn() &&
              map.getTile(added_center)->getSpawn()->radius == 2 &&
              map.getTile(added_center)->getCreature()->name == "Wolf",
          "Merge tile placement or co-located Monster+NPC state mismatch");

  require(!history.undo(&map, &fx.store).empty() && !history.canUndo() &&
              map.getTile(merge_center)->getSpawn()->radius == 3 &&
              map.getTile(merge_center)->getCreature()->name == "Bug" &&
              map.getTile(merge_center)->getCreature()->alternatives.empty() &&
              !map.getTile(merge_empty_offset)->hasCreature() &&
              !map.getTile(merge_npc_conflict)->hasMonster() &&
              map.getTile(merge_npc_conflict)->hasNpc() &&
              map.getTile(merge_npc_conflict)->getNpc()->name == "Guide" &&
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

inline void testMergeIdempotencyAndAlternativeDeduplication(
    const std::filesystem::path &dir) {
  GroundFixture fx;
  Domain::ChunkedMap map;
  Domain::History::HistoryManager history;

  const Domain::Position overlap_pos{150, 150, 7};
  const Domain::Position fresh_pos{151, 150, 7};
  fx.putGrounds(map, {overlap_pos, fresh_pos});
  putSpawn(map, overlap_pos, 2);
  putCreature(map, overlap_pos, "Bug");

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
  const auto first = importSpawnsForTest(map, history, opts);
  require(first.success && first.hasMutations() &&
              first.creatures_imported == 4 && first.creatures_skipped == 1 &&
              history.canUndo(),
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

  const uint32_t rev_before_repeat = map.getRevision();
  const auto repeat = importSpawnsForTest(map, history, opts);
  require(repeat.success && !repeat.hasMutations() &&
              repeat.creatures_imported == 0 && repeat.creatures_skipped == 5 &&
              repeat.spawns_skipped == 1 &&
              map.getRevision() == rev_before_repeat && history.canUndo() &&
              map.getTile(overlap_pos)->getCreature()->alternatives.size() == 2 &&
              map.getTile(fresh_pos)->getCreature()->alternatives.size() == 1,
          "Repeat Merge of identical XML must be idempotent without duplicate alternatives");

  const auto extra_xml = writeTempFile(
      dir, "idempotent_merge_variant.xml",
      R"xml(<?xml version="1.0"?><spawns><spawn centerx="150" centery="150" centerz="7" radius="2"><monster name="Rat" x="0" y="0" spawntime="50" direction="1" weight="60"/><monster name="Rat" x="0" y="0" spawntime="50" direction="1" weight="90"/></spawn></spawns>)xml");
  const ImportOptions extra_opts{.source_path = extra_xml,
                                 .merge_mode = MergeMode::Merge};
  const auto third = importSpawnsForTest(map, history, extra_opts);
  const auto fourth = importSpawnsForTest(map, history, extra_opts);
  require(third.success && third.hasMutations() &&
              third.creatures_imported == 1 && third.creatures_skipped == 1 &&
              fourth.success && !fourth.hasMutations() &&
              map.getTile(overlap_pos)->getCreature()->alternatives.size() == 3 &&
              history.canUndo(),
          "Distinct weight tuple must append once and stay idempotent");

  require(!history.undo(&map, &fx.store).empty() &&
              map.getTile(overlap_pos)->getCreature()->alternatives.size() == 2 &&
              !history.undo(&map, &fx.store).empty() && !history.canUndo() &&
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

inline void testSpawnXmlReaderRadiusExpansionInvalidation(
    const std::filesystem::path &dir) {
  // 1) Direct expandSpawnRadiusForCreature() return-value semantics.
  {
    const Domain::Position origin{63, 100, 7};
    Domain::Spawn spawn(origin, 2,
                        Domain::SpawnKind::Monster | Domain::SpawnKind::Npc, 2);
    require(!IO::SpawnXmlReader::expandSpawnRadiusForCreature(
                spawn, origin, origin, false, false),
            "Zero-offset creature must not report radius growth");
    require(!IO::SpawnXmlReader::expandSpawnRadiusForCreature(
                spawn, origin, {65, 100, 7}, false, false),
            "In-radius creature must not report radius growth");
    require(IO::SpawnXmlReader::expandSpawnRadiusForCreature(
                spawn, origin, {67, 100, 7}, false, false) &&
                spawn.radius == 4 && spawn.npc_radius == 2,
            "Out-of-radius monster must grow radius and return true");
    require(!IO::SpawnXmlReader::expandSpawnRadiusForCreature(
                spawn, origin, {66, 100, 7}, false, false),
            "Creature inside expanded radius must return false");
    require(IO::SpawnXmlReader::expandSpawnRadiusForCreature(
                spawn, origin, {68, 100, 7}, true, true) &&
                spawn.radius == 4 && spawn.npc_radius == 5,
            "Split NPC expansion must grow npc_radius only and return true");
    require(!IO::SpawnXmlReader::expandSpawnRadiusForCreature(
                spawn, origin, {68, 100, 7}, true, true),
            "Repeated split NPC expansion must return false");
    require(IO::SpawnXmlReader::expandSpawnRadiusForCreature(
                spawn, origin,
                {origin.x + Config::Spawn::MAX_RADIUS + 5, origin.y, 7}, false,
                false) &&
                spawn.radius == Config::Spawn::MAX_RADIUS + 5,
            "Expansion past MAX_RADIUS must preserve exact radius (P1-14)");
    require(IO::SpawnXmlReader::expandSpawnRadiusForCreature(
                spawn, origin,
                {origin.x + Config::Spawn::MAX_RADIUS + 10, origin.y, 7}, false,
                false) &&
                spawn.radius == Config::Spawn::MAX_RADIUS + 10,
            "Further expansion past MAX_RADIUS must grow without clamping (P1-14)");
  }

  // 2) Cross-chunk SpawnXmlReader::read() invalidates center chunk on growth.
  GroundFixture fx;
  Domain::ChunkedMap map;
  const Domain::Position center{63, 100, 7};    // chunk (1, 3)
  const Domain::Position far_tile{67, 100, 7};  // chunk (2, 3), dist 4
  const Domain::Position mid_tile{66, 100, 7};  // chunk (2, 3), dist 3
  const Domain::Position npc_center{95, 100, 7}; // chunk (2, 3)
  const Domain::Position npc_far{100, 100, 7};   // chunk (3, 3), dist 5
  fx.putGrounds(map, {center, far_tile, mid_tile, npc_center, npc_far});
  putSpawn(map, center, 2, Domain::SpawnKind::Monster | Domain::SpawnKind::Npc,
           2);
  putSpawn(map, npc_center, 2,
           Domain::SpawnKind::Monster | Domain::SpawnKind::Npc, 2);

  Domain::Chunk *center_chunk = map.getTile(center)->getParentChunk();
  Domain::Chunk *npc_chunk = map.getTile(npc_center)->getParentChunk();
  require(center_chunk != nullptr && npc_chunk != nullptr &&
              center_chunk != npc_chunk,
          "Cross-chunk test setup must place spawn centers in distinct chunks");
  require(center_chunk->getSpawnTiles().size() == 1 &&
              npc_chunk->getSpawnTiles().size() == 1,
          "Initial spawn cache warmup failed");

  center_chunk->setDirty(false);
  const uint32_t version_before = center_chunk->getContentVersion();
  require(!center_chunk->isDirty(), "Center chunk should start clean");

  const auto expand_xml = writeTempFile(
      dir, "reader_expand.xml",
      R"xml(<?xml version="1.0"?><spawns><spawn centerx="63" centery="100" centerz="7" radius="2"><monster name="Orc" x="4" y="0" spawntime="60"/></spawn></spawns>)xml");
  const auto res = IO::SpawnXmlReader::read(expand_xml, map);
  require(res.success && res.creatures_loaded == 1 &&
              map.getTile(center)->getSpawn()->radius == 4 &&
              center_chunk->isDirty() &&
              center_chunk->getContentVersion() > version_before &&
              center_chunk->getSpawnTiles().size() == 1 &&
              center_chunk->getSpawnTiles()[0]->getSpawn()->radius == 4,
          "SpawnXmlReader::read() must invalidate & dirty center chunk when creature expands radius");

  center_chunk->setDirty(false);
  const uint32_t version_after = center_chunk->getContentVersion();
  const auto inside_xml = writeTempFile(
      dir, "reader_inside.xml",
      R"xml(<?xml version="1.0"?><spawns><spawn centerx="63" centery="100" centerz="7" radius="2"><monster name="Wolf" x="3" y="0" spawntime="60"/></spawn></spawns>)xml");
  const auto res2 = IO::SpawnXmlReader::read(inside_xml, map);
  require(res2.success && res2.creatures_loaded == 1 &&
              !center_chunk->isDirty() &&
              center_chunk->getContentVersion() == version_after,
          "SpawnXmlReader::read() must not dirty center chunk when radius does not grow");

  npc_chunk->setDirty(false);
  const uint32_t npc_version_before = npc_chunk->getContentVersion();
  const auto npc_expand_xml = writeTempFile(
      dir, "reader_npc_expand.xml",
      R"xml(<?xml version="1.0"?><npcs><npc centerx="95" centery="100" centerz="7" radius="2"><npc name="Sam" x="5" y="0" spawntime="60"/></npc></npcs>)xml");
  const auto npc_res = IO::SpawnXmlReader::read(
      npc_expand_xml, map, IO::SpawnKindFilter::NpcsOnly);
  require(npc_res.success && npc_res.creatures_loaded == 1 &&
              map.getTile(npc_center)->getSpawn()->radius == 2 &&
              map.getTile(npc_center)->getSpawn()->npc_radius == 5 &&
              npc_chunk->isDirty() &&
              npc_chunk->getContentVersion() > npc_version_before,
          "Split NPC radius expansion in SpawnXmlReader::read() must invalidate & dirty center chunk");
}

inline void testSpawnXmlReaderAlternativeDeduplication(
    const std::filesystem::path &dir) {
  // 1) Direct helper contract check.
  {
    Domain::Creature target("Bug", 60, 2, false);
    target.weight = 50u;
    const Domain::CreatureAlternative dup_primary{"Bug", 50u, 60, 2};
    const Domain::CreatureAlternative alt_a{"Rat", 30u, 45, 1};
    const Domain::CreatureAlternative alt_weight{"Rat", 20u, 45, 1};
    require(IO::SpawnDetail::hasCreatureVariant(target, dup_primary) &&
                !IO::SpawnXmlReader::appendUniqueCreatureAlternative(
                    target, dup_primary),
            "Primary creature variant must be rejected as duplicate");
    require(!IO::SpawnDetail::hasCreatureVariant(target, alt_a) &&
                IO::SpawnXmlReader::appendUniqueCreatureAlternative(target,
                                                                    alt_a) &&
                !IO::SpawnXmlReader::appendUniqueCreatureAlternative(target,
                                                                     alt_a),
            "Distinct alternative must append once and reject duplicates");
    require(IO::SpawnXmlReader::appendUniqueCreatureAlternative(target,
                                                                alt_weight) &&
                target.alternatives.size() == 2,
            "Distinct weight variant must be preserved");
  }

  // 2) End-to-end SpawnXmlReader::read() + ImportMonstersController parity.
  const auto xml_path = writeTempFile(
      dir, "reader_dedup.xml",
      R"xml(<?xml version="1.0" encoding="UTF-8"?><monsters>
  <monster centerx="140" centery="140" centerz="7" radius="2">
    <monster name="Bug" x="0" y="0" spawntime="60" direction="2" weight="50"/>
    <monster name="Bug" x="0" y="0" spawntime="60" direction="2" weight="50"/>
    <monster name="Rat" x="0" y="0" spawntime="45" direction="1" weight="30"/>
    <monster name="Rat" x="0" y="0" spawntime="45" direction="1" weight="30"/>
    <monster name="Rat" x="0" y="0" spawntime="45" direction="1" weight="20"/>
    <monster name="Rat" x="0" y="0" spawntime="90" direction="1" weight="30"/>
    <monster name="Rat" x="0" y="0" spawntime="45" direction="3" weight="30"/>
  </monster>
</monsters>)xml");

  GroundFixture fx;
  Domain::ChunkedMap read_map;
  const Domain::Position pos{140, 140, 7};
  fx.putGround(read_map, pos);

  const auto read_res = IO::SpawnXmlReader::read(xml_path, read_map);
  const auto *c = read_map.getTile(pos)->getCreature();
  require(read_res.success && read_res.creatures_loaded == 5 && c &&
              c->name == "Bug" && c->weight == 50u &&
              c->alternatives.size() == 4 &&
              c->alternatives[0] ==
                  Domain::CreatureAlternative{"Rat", 30u, 45, 1} &&
              c->alternatives[1] ==
                  Domain::CreatureAlternative{"Rat", 20u, 45, 1} &&
              c->alternatives[2] ==
                  Domain::CreatureAlternative{"Rat", 30u, 90, 1} &&
              c->alternatives[3] ==
                  Domain::CreatureAlternative{"Rat", 30u, 45, 3},
          "SpawnXmlReader::read() must deduplicate identical tuples and keep distinct alternatives");

  const auto repeat_res = IO::SpawnXmlReader::read(xml_path, read_map);
  require(repeat_res.success && repeat_res.creatures_loaded == 0 &&
              read_map.getTile(pos)->getCreature()->alternatives.size() == 4,
          "Re-reading identical spawn XML must not append duplicate alternatives");

  // ImportMonstersController ReplaceAll parity on same duplicate-containing XML.
  Domain::ChunkedMap import_map;
  Domain::History::HistoryManager history;
  fx.putGround(import_map, pos);
  const auto import_res = importSpawnsForTest(
      import_map, history,
      {.source_path = xml_path, .merge_mode = MergeMode::ReplaceAll});
  const auto *ic = import_map.getTile(pos)->getCreature();
  require(import_res.success && import_res.creatures_imported == 5 &&
              import_res.creatures_skipped == 2 && ic &&
              ic->alternatives == c->alternatives,
          "ImportMonstersController must match SpawnXmlReader::read() deduplication");
}

} // namespace ImportMonstersMergeCases
