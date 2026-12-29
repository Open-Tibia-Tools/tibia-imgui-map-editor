#pragma once

#include "IO/MapFormatDetector.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include <fstream>

namespace {

SpawnWriteResult writeSpawnXmlForTest(const fs::path &path,
                                      const ChunkedMap &map,
                                      SpawnKindFilter filter) {
  SpawnWriteOptions options;
  options.filter = filter;
  options.rules = resolveFormatRules(map.getFormatProfile(), nullptr,
                                     map.getVersion().items_major_version,
                                     map.getVersion().items_minor_version);
  return SpawnXmlWriter::write(path, map, options);
}

void testOtbm5SpawnKindAndCreatureAlternatives(const fs::path &rootDir) {
  ChunkedMap map;
  map.createNew(64, 64, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0, 0);
  const Position center{15, 15, 7};
  const Position npcPos{18, 15, 7};
  auto *centerTile = map.getOrCreateTile(center);
  map.getOrCreateTile(npcPos);

  auto spawn = std::make_unique<Spawn>(
      center, 2, SpawnKind::Monster | SpawnKind::Npc, 5);
  centerTile->setSpawn(std::move(spawn));

  auto mon = std::make_unique<Creature>("Rat", 60, 2, false);
  mon->weight = 70;
  mon->alternatives.push_back(CreatureAlternative{"Cave Rat", 30});
  mon->setPosition(center);
  centerTile->setCreature(std::move(mon));

  auto npc = std::make_unique<Creature>("Guide", 120, 1, true);
  npc->setPosition(npcPos);
  map.getTile(npcPos)->setCreature(std::move(npc));

  const fs::path monXml = rootDir / "schema-monster.xml";
  const fs::path npcXml = rootDir / "schema-npc.xml";
  require(writeSpawnXmlForTest(monXml, map, SpawnKindFilter::MonstersOnly).success,
          "SpawnXmlWriter schema MonstersOnly failed");
  require(writeSpawnXmlForTest(npcXml, map, SpawnKindFilter::NpcsOnly).success,
          "SpawnXmlWriter schema NpcsOnly failed");

  ChunkedMap loaded;
  loaded.createNew(64, 64, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0, 0);
  loaded.getOrCreateTile(center);
  loaded.getOrCreateTile(npcPos);
  const auto mRes = SpawnXmlReader::read(monXml, loaded, SpawnKindFilter::MonstersOnly);
  const auto nRes = SpawnXmlReader::read(npcXml, loaded, SpawnKindFilter::NpcsOnly);
  require(mRes.success && mRes.creatures_loaded == 2,
          "SpawnXmlReader must load primary monster + weighted alternative");
  require(nRes.success && nRes.creatures_loaded == 1,
          "SpawnXmlReader must load NPC in separate radius");

  const Spawn *lSpawn = loaded.getTile(center)->getSpawn();
  require(lSpawn && lSpawn->hasMonsters() && lSpawn->hasNpcs() &&
              lSpawn->radius == 2 && lSpawn->npc_radius == 5,
          "Loaded SpawnKind / separate radius / npc_radius mismatch");
  const Creature *lMon = loaded.getTile(center)->getCreature();
  require(lMon && lMon->name == "Rat" && lMon->weight == 70 &&
              lMon->alternatives.size() == 1 &&
              lMon->alternatives[0].name == "Cave Rat" &&
              lMon->alternatives[0].weight == 30,
          "Loaded Creature weight/alternatives mismatch");

  // S1 regression: NPC-first-then-Monster load on shared center where
  // npc_radius > monster_radius must NOT inflate monster radius on round-trip.
  {
    ChunkedMap npcFirst;
    npcFirst.createNew(64, 64, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0, 0);
    npcFirst.getOrCreateTile(center);
    npcFirst.getOrCreateTile(npcPos);
    const auto nFirst = SpawnXmlReader::read(npcXml, npcFirst, SpawnKindFilter::NpcsOnly);
    const auto mSecond = SpawnXmlReader::read(monXml, npcFirst, SpawnKindFilter::MonstersOnly);
    require(nFirst.success && mSecond.success,
            "S1 NPC-first-then-Monster SpawnXmlReader failed");
    const Spawn *s1Spawn = npcFirst.getTile(center)->getSpawn();
    require(s1Spawn && s1Spawn->hasMonsters() && s1Spawn->hasNpcs() &&
                s1Spawn->radius == 2 && s1Spawn->npc_radius == 5,
            "S1 NPC-first load corrupted monster radius against larger npc_radius");

    const fs::path s1MonOut = rootDir / "s1-rt-monster.xml";
    const fs::path s1NpcOut = rootDir / "s1-rt-npc.xml";
    require(writeSpawnXmlForTest(s1MonOut, npcFirst, SpawnKindFilter::MonstersOnly).success &&
                writeSpawnXmlForTest(s1NpcOut, npcFirst, SpawnKindFilter::NpcsOnly).success,
            "S1 round-trip write failed");
    ChunkedMap s1Reloaded;
    s1Reloaded.getOrCreateTile(center);
    s1Reloaded.getOrCreateTile(npcPos);
    require(SpawnXmlReader::read(s1MonOut, s1Reloaded, SpawnKindFilter::MonstersOnly).success &&
                SpawnXmlReader::read(s1NpcOut, s1Reloaded, SpawnKindFilter::NpcsOnly).success,
            "S1 round-trip reload failed");
    const Spawn *s1Rt = s1Reloaded.getTile(center)->getSpawn();
    require(s1Rt && s1Rt->radius == 2 && s1Rt->npc_radius == 5,
            "S1 round-trip did not preserve monster radius=2 and npc_radius=5");

    // NPC auto-expansion before Monster merge must also leave monster radius exact.
    const fs::path expNpcPath = rootDir / "s1-exp-npc.xml";
    {
      std::ofstream out(expNpcPath, std::ios::binary | std::ios::trunc);
      out << R"(<?xml version="1.0"?><npcs><npc centerx="15" centery="15" centerz="7" radius="1"><npc name="FarNpc" x="6" y="0" z="7" spawntime="60"/></npc></npcs>)";
    }
    ChunkedMap expMap;
    expMap.getOrCreateTile(center);
    expMap.getOrCreateTile(Position{21, 15, 7});
    require(SpawnXmlReader::read(expNpcPath, expMap, SpawnKindFilter::NpcsOnly).success &&
                SpawnXmlReader::read(monXml, expMap, SpawnKindFilter::MonstersOnly).success,
            "S1 auto-expanded NPC-first merge failed");
    const Spawn *expSpawn = expMap.getTile(center)->getSpawn();
    require(expSpawn && expSpawn->radius == 2 && expSpawn->npc_radius == 6,
            "S1 NPC auto-expansion inflated monster radius on subsequent Monster load");
  }

  // TileSnapshot undo/redo round-trip
  HistoryManager history;
  history.beginOperation("Remove spawn and monster", ActionType::Delete);
  history.recordTileBefore(center, loaded.getTile(center));
  loaded.getTile(center)->removeCreature();
  loaded.getTile(center)->removeSpawn();
  history.endOperation(&loaded);
  require(!history.undo(&loaded).empty(), "undo spawn schema op failed");
  const Spawn *uSpawn = loaded.getTile(center)->getSpawn();
  const Creature *uMon = loaded.getTile(center)->getCreature();
  require(uSpawn && uSpawn->hasMonsters() && uSpawn->hasNpcs() &&
              uSpawn->radius == 2 && uSpawn->npc_radius == 5,
          "TileSnapshot undo lost SpawnKind or npc_radius");
  require(uMon && uMon->weight == 70 && uMon->alternatives.size() == 1 &&
              uMon->alternatives[0].name == "Cave Rat" &&
              uMon->alternatives[0].weight == 30,
          "TileSnapshot undo lost Creature weight or alternatives");
  require(!history.redo(&loaded).empty(), "redo spawn schema op failed");
  require(!loaded.getTile(center)->hasSpawn() &&
              !loaded.getTile(center)->hasCreature(),
          "TileSnapshot redo must re-remove spawn and monster");

  // S2 regression: cross-kind moved/pasted creatures route cleanly to their
  // matching split XML file instead of being silently dropped (Redux parity).
  {
    ChunkedMap crossKindMap;
    crossKindMap.createNew(64, 64, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0, 0);
    const Position monSpawnPos{25, 25, 7};
    const Position npcSpawnPos{35, 35, 7};
    const Position emptySpawnPos{45, 25, 7};

    auto *monTile = crossKindMap.getOrCreateTile(monSpawnPos);
    monTile->setSpawn(std::make_unique<Spawn>(monSpawnPos, 2, SpawnKind::Monster, 0));
    auto movedNpc = std::make_unique<Creature>("MovedNpc", 60, 2, true);
    movedNpc->setPosition(monSpawnPos);
    monTile->setCreature(std::move(movedNpc));

    auto *npcTile = crossKindMap.getOrCreateTile(npcSpawnPos);
    npcTile->setSpawn(std::make_unique<Spawn>(npcSpawnPos, 3, SpawnKind::Npc, 3));
    auto movedMon = std::make_unique<Creature>("MovedRat", 60, 2, false);
    movedMon->setPosition(npcSpawnPos);
    npcTile->setCreature(std::move(movedMon));

    auto *emptyTile = crossKindMap.getOrCreateTile(emptySpawnPos);
    emptyTile->setSpawn(std::make_unique<Spawn>(
        emptySpawnPos, 2, SpawnKind::Monster | SpawnKind::Npc, 2));

    // P0-07: Strict kind isolation on split spawns — Monster-only spawns must
    // NEVER steal NPCs and NPC-only spawns must NEVER steal Monsters.
    const fs::path routedMonXml = rootDir / "routed-monster.xml";
    const fs::path routedNpcXml = rootDir / "routed-npc.xml";
    require(writeSpawnXmlForTest(routedMonXml, crossKindMap, SpawnKindFilter::MonstersOnly).success,
            "S2 MonstersOnly write failed");
    require(writeSpawnXmlForTest(routedNpcXml, crossKindMap, SpawnKindFilter::NpcsOnly).success,
            "S2 NpcsOnly write failed");

    ChunkedMap monLoaded;
    monLoaded.createNew(64, 64, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0, 0);
    monLoaded.getOrCreateTile(monSpawnPos);
    monLoaded.getOrCreateTile(npcSpawnPos);
    monLoaded.getOrCreateTile(emptySpawnPos);
    const auto rmRes = SpawnXmlReader::read(routedMonXml, monLoaded, SpawnKindFilter::MonstersOnly);
    require(rmRes.success && rmRes.spawns_loaded == 0 && rmRes.creatures_loaded == 0,
            "P0-07: MonstersOnly must NOT cross-steal MovedRat from NPC-only spawn or emit empty Monster spawn");

    ChunkedMap npcLoaded;
    npcLoaded.createNew(64, 64, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0, 0);
    npcLoaded.getOrCreateTile(monSpawnPos);
    npcLoaded.getOrCreateTile(npcSpawnPos);
    npcLoaded.getOrCreateTile(emptySpawnPos);
    const auto rnRes = SpawnXmlReader::read(routedNpcXml, npcLoaded, SpawnKindFilter::NpcsOnly);
    require(rnRes.success && rnRes.spawns_loaded == 0 && rnRes.creatures_loaded == 0,
            "P0-07: NpcsOnly must NOT cross-steal MovedNpc from Monster-only spawn or emit empty NPC spawn");

    // Matching kinds (Monster inside Monster spawn, NPC inside NPC spawn, and
    // co-located Monster+NPC on the same tile under a Dual spawn) round-trip cleanly.
    crossKindMap.getTile(monSpawnPos)->setMonster(
        std::make_unique<Creature>("CaveRat", 60, 2, false));
    crossKindMap.getTile(npcSpawnPos)->setNpc(
        std::make_unique<Creature>("TownGuide", 60, 2, true));
    crossKindMap.getTile(emptySpawnPos)->setMonster(
        std::make_unique<Creature>("DualRat", 60, 2, false));
    crossKindMap.getTile(emptySpawnPos)->setNpc(
        std::make_unique<Creature>("DualNpc", 60, 2, true));
    require(writeSpawnXmlForTest(routedMonXml, crossKindMap, SpawnKindFilter::MonstersOnly).success,
            "S2 matching MonstersOnly write failed");
    require(writeSpawnXmlForTest(routedNpcXml, crossKindMap, SpawnKindFilter::NpcsOnly).success,
            "S2 matching NpcsOnly write failed");

    ChunkedMap splitReload;
    splitReload.createNew(64, 64, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0, 0);
    splitReload.getOrCreateTile(monSpawnPos);
    splitReload.getOrCreateTile(npcSpawnPos);
    splitReload.getOrCreateTile(emptySpawnPos);
    const auto rm2 = SpawnXmlReader::read(routedMonXml, splitReload, SpawnKindFilter::MonstersOnly);
    const auto rn2 = SpawnXmlReader::read(routedNpcXml, splitReload, SpawnKindFilter::NpcsOnly);
    require(rm2.success && rm2.spawns_loaded == 2 && rm2.creatures_loaded == 2 &&
                rn2.success && rn2.spawns_loaded == 1 && rn2.creatures_loaded == 2,
            "P0-07/P0-09: Split round-trip must load matching Monster/NPC spawns and co-located Monster+NPC");
    require(splitReload.getTile(monSpawnPos)->hasMonster() &&
                !splitReload.getTile(monSpawnPos)->hasNpc() &&
                splitReload.getTile(monSpawnPos)->getSpawn()->isMonsterOnly(),
            "Monster spawn must remain Monster-only with CaveRat");
    require(splitReload.getTile(npcSpawnPos)->hasNpc() &&
                !splitReload.getTile(npcSpawnPos)->hasMonster() &&
                splitReload.getTile(npcSpawnPos)->getSpawn()->isNpcOnly(),
            "NPC spawn must remain NPC-only with TownGuide");
    require(splitReload.getTile(emptySpawnPos)->hasMonster() &&
                splitReload.getTile(emptySpawnPos)->hasNpc() &&
                splitReload.getTile(emptySpawnPos)->getMonster()->name == "DualRat" &&
                splitReload.getTile(emptySpawnPos)->getNpc()->name == "DualNpc",
            "P0-09: Dual tile must preserve both Monster and NPC across split save/load");
  }

  // S3 regression: V5 + Unified with stray npc_file must write ExtSpawnFile
  // only, warn about omitted npc_file, and stay Unified on reload.
  {
    const fs::path uniDir = rootDir / "s3_v5_unified";
    fs::create_directories(uniDir);
    ChunkedMap v5Unified;
    v5Unified.createNew(64, 64, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0, 0);
    v5Unified.setFormatProfile(MapFormatProfile{
        .otbm_version = OtbmVersion::V5,
        .spawn_mode = SpawnStorageMode::Unified,
        .zone_system_id = ""});
    v5Unified.setSpawnFile("uni-spawn.xml");
    v5Unified.setNpcFile("stray-npc.xml");
    const Position p{10, 10, 7};
    auto *t = v5Unified.getOrCreateTile(p);
    t->setSpawn(std::make_unique<Spawn>(p, 2));
    auto c = std::make_unique<Creature>("Rat", 60, 2, false);
    c->setPosition(p);
    t->setCreature(std::move(c));

    const fs::path uniOtbm = uniDir / "uni.otbm";
    const auto wRes = OtbmWriter::write(uniOtbm, v5Unified, OtbmVersion::V5);
    require(wRes.success, "S3 V5+Unified OTBM write failed: " + wRes.error);
    bool warnedUnified = false;
    for (const auto &w : wRes.warnings) {
      if (w.find("Unified") != std::string::npos) {
        warnedUnified = true;
        break;
      }
    }
    require(warnedUnified,
            "S3 V5+Unified with stray npc_file must emit Unified omission warning");
    require(writeSpawnXmlForTest(uniDir / "uni-spawn.xml", v5Unified,
                                 SpawnKindFilter::All).success,
            "S3 unified spawn XML write failed");

    const auto hdr = OtbmReader::readHeader(uniOtbm);
    require(hdr.success && !hdr.version.has_ext_spawn_npc_file &&
                hdr.npc_file.empty() && hdr.spawn_file == "uni-spawn.xml" &&
                hdr.monster_file.empty(),
            "S3 readHeader must preserve Unified ExtSpawnFile without V5 monster_file alias or ExtSpawnNpcFile");

    const auto rd = OtbmReader::read(uniOtbm);
    require(rd.success && rd.map && rd.map->getSpawnFile() == "uni-spawn.xml" &&
                rd.map->getMonsterFile().empty() && rd.map->getNpcFile().empty(),
            "S3 OtbmReader::read must not alias spawn_file to monster_file on V5+Unified");

    const auto codecs = ZoneCodecRegistry::createDefault();
    const auto profile =
        MapFormatDetector::detect(
            FormatDetectionInput{.otbm_path = uniOtbm, .header = hdr}, codecs)
            .toProfile();
    require(profile.spawn_mode == SpawnStorageMode::Unified,
            "S3 V5+Unified reload flipped to SplitMonsterNpc");
  }

  // Wave 4 regression: per-alternative spawn_time & direction round-trip (XML + TileSnapshot),
  // Redux weight == 0 omission (emitted only when split-spawns && !is_npc && weight > 0),
  // and invalid direction -> South (2) default.
  {
    const fs::path w4Dir = rootDir / "w4_alt_weight_dir";
    fs::create_directories(w4Dir);

    ChunkedMap w4Map;
    w4Map.createNew(64, 64, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0, 0);
    const Position pAlt{12, 12, 7};
    const Position pZeroWeight{14, 12, 7};
    const Position pNpc{16, 12, 7};
    auto *tAlt = w4Map.getOrCreateTile(pAlt);
    auto *tZero = w4Map.getOrCreateTile(pZeroWeight);
    auto *tNpc = w4Map.getOrCreateTile(pNpc);

    tAlt->setSpawn(std::make_unique<Spawn>(
        pAlt, 5, SpawnKind::Monster | SpawnKind::Npc, 5));

    auto mAlt = std::make_unique<Creature>("Orc", 90, 1, false);
    mAlt->weight = 60;
    mAlt->alternatives.push_back(CreatureAlternative{"Orc Spearman", 40, 180, 3});
    mAlt->setPosition(pAlt);
    tAlt->setCreature(std::move(mAlt));

    auto mZero = std::make_unique<Creature>("Rat", 60, 2, false);
    require(!mZero->weight.has_value(),
            "Default Creature::weight must be unset (std::nullopt)");
    mZero->setPosition(pZeroWeight);
    tZero->setCreature(std::move(mZero));

    auto npcZero = std::make_unique<Creature>("Guide", 120, 0, true);
    npcZero->weight = 50; // Must never be emitted for NPCs even if non-zero
    npcZero->setPosition(pNpc);
    tNpc->setCreature(std::move(npcZero));

    const fs::path w4MonXml = w4Dir / "w4-monster.xml";
    const fs::path w4NpcXml = w4Dir / "w4-npc.xml";
    require(writeSpawnXmlForTest(w4MonXml, w4Map, SpawnKindFilter::MonstersOnly).success,
            "W4 MonstersOnly write failed");
    require(writeSpawnXmlForTest(w4NpcXml, w4Map, SpawnKindFilter::NpcsOnly).success,
            "W4 NpcsOnly write failed");

    auto readFileText = [](const fs::path &p) {
      std::ifstream in(p, std::ios::binary);
      return std::string((std::istreambuf_iterator<char>(in)),
                         std::istreambuf_iterator<char>());
    };
    const std::string monText = readFileText(w4MonXml);
    const std::string npcText = readFileText(w4NpcXml);
    require(monText.find("name=\"Orc\"") != std::string::npos &&
                monText.find("weight=\"60\"") != std::string::npos &&
                monText.find("spawntime=\"180\"") != std::string::npos &&
                monText.find("direction=\"3\"") != std::string::npos,
            "W4 monster alternative spawn_time/direction/weight must be emitted in XML");
    const auto ratPos = monText.find("name=\"Rat\"");
    const auto ratEnd = monText.find("/>", ratPos);
    require(ratPos != std::string::npos && ratEnd != std::string::npos &&
                monText.substr(ratPos, ratEnd - ratPos).find("weight=") ==
                    std::string::npos,
            "W4 weight == 0 monster must omit weight attribute in XML");
    require(npcText.find("weight=") == std::string::npos,
            "W4 NPC XML must never emit weight attribute");

    // Reload XML & verify per-alternative spawn_time + direction + TileSnapshot undo/redo.
    ChunkedMap w4Reload;
    w4Reload.createNew(64, 64, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0, 0);
    w4Reload.getOrCreateTile(pAlt);
    w4Reload.getOrCreateTile(pZeroWeight);
    require(SpawnXmlReader::read(w4MonXml, w4Reload, SpawnKindFilter::MonstersOnly).success,
            "W4 MonstersOnly reload failed");
    const Creature *reloaded = w4Reload.getTile(pAlt)->getCreature();
    require(reloaded && reloaded->alternatives.size() == 1 &&
                reloaded->alternatives[0].spawn_time == 180 &&
                reloaded->alternatives[0].direction == 3,
            "W4 reloaded alternative lost spawn_time or direction");

    HistoryManager w4Hist;
    w4Hist.beginOperation("Remove alt creature", ActionType::Delete);
    w4Hist.recordTileBefore(pAlt, w4Reload.getTile(pAlt));
    w4Reload.getTile(pAlt)->removeCreature();
    w4Hist.endOperation(&w4Reload);
    require(!w4Hist.undo(&w4Reload).empty(), "W4 TileSnapshot undo failed");
    const Creature *undone = w4Reload.getTile(pAlt)->getCreature();
    require(undone && undone->alternatives.size() == 1 &&
                undone->alternatives[0].spawn_time == 180 &&
                undone->alternatives[0].direction == 3,
            "W4 TileSnapshot undo lost alternative spawn_time or direction");
    require(!w4Hist.redo(&w4Reload).empty() &&
                !w4Reload.getTile(pAlt)->hasCreature(),
            "W4 TileSnapshot redo must re-remove creature");

    // Invalid direction (> 3) in XML must default to North (0) per P1-13.
    const fs::path badDirXml = w4Dir / "bad-dir.xml";
    {
      std::ofstream out(badDirXml, std::ios::binary | std::ios::trunc);
      out << R"(<?xml version="1.0"?><monsters><monster centerx="10" centery="10" centerz="7" radius="2"><monster name="Rat" x="0" y="0" z="7" spawntime="60" direction="99"/></monster></monsters>)";
    }
    ChunkedMap dirMap;
    dirMap.createNew(32, 32, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0, 0);
    dirMap.getOrCreateTile({10, 10, 7});
    require(SpawnXmlReader::read(badDirXml, dirMap, SpawnKindFilter::MonstersOnly).success,
            "W4 bad-dir XML read failed");
    const Creature *badDirC = dirMap.getTile({10, 10, 7})->getCreature();
    require(badDirC && badDirC->direction == 0,
            "Invalid creature direction in XML must default to North (0) per P1-13");

    // P0-09 regression: unified <spawns> save must omit non-standard <alternative>
    // tags AND emit sibling <monster> entries for creature->alternatives cleanly.
    const fs::path uniAltXml = w4Dir / "b4-unified-alt-warning.xml";
    require(writeSpawnXmlForTest(uniAltXml, w4Map, SpawnKindFilter::All).success,
            "B4 unified SpawnXmlWriter with alternatives failed");
    const std::string uniAltText = readFileText(uniAltXml);
    require(uniAltText.find("<alternative") == std::string::npos,
            "Unified <spawns> XML must NOT emit non-standard <alternative> tags");
    require(uniAltText.find("name=\"Orc\"") != std::string::npos &&
                uniAltText.find("spawntime=\"180\"") != std::string::npos &&
                uniAltText.find("direction=\"3\"") != std::string::npos,
            "P0-09: Unified <spawns> save must emit sibling <monster> nodes for creature->alternatives");
  }
}

} // namespace
