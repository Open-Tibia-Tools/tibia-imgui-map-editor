#pragma once

#include "IO/MapFormatDetector.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include <fstream>

namespace {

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
  require(SpawnXmlWriter::write(monXml, map, SpawnKindFilter::MonstersOnly),
          "SpawnXmlWriter schema MonstersOnly failed");
  require(SpawnXmlWriter::write(npcXml, map, SpawnKindFilter::NpcsOnly),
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
    require(SpawnXmlWriter::write(s1MonOut, npcFirst, SpawnKindFilter::MonstersOnly) &&
                SpawnXmlWriter::write(s1NpcOut, npcFirst, SpawnKindFilter::NpcsOnly),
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

    const fs::path routedMonXml = rootDir / "routed-monster.xml";
    const fs::path routedNpcXml = rootDir / "routed-npc.xml";
    require(SpawnXmlWriter::write(routedMonXml, crossKindMap, SpawnKindFilter::MonstersOnly),
            "S2 MonstersOnly write failed");
    require(SpawnXmlWriter::write(routedNpcXml, crossKindMap, SpawnKindFilter::NpcsOnly),
            "S2 NpcsOnly write failed");

    ChunkedMap monLoaded;
    monLoaded.createNew(64, 64, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0, 0);
    monLoaded.getOrCreateTile(monSpawnPos);
    monLoaded.getOrCreateTile(npcSpawnPos);
    monLoaded.getOrCreateTile(emptySpawnPos);
    const auto rmRes = SpawnXmlReader::read(routedMonXml, monLoaded, SpawnKindFilter::MonstersOnly);
    require(rmRes.success && rmRes.spawns_loaded == 2 && rmRes.creatures_loaded == 1,
            "S2 MonstersOnly must emit monster-holding spawn and empty spawn only");
    require(monLoaded.getTile(npcSpawnPos)->hasSpawn() &&
                monLoaded.getTile(npcSpawnPos)->hasCreature() &&
                !monLoaded.getTile(npcSpawnPos)->getCreature()->is_npc &&
                monLoaded.getTile(npcSpawnPos)->getCreature()->name == "MovedRat",
            "S2 MonstersOnly dropped monster inside Npc-kind spawn");
    require(monLoaded.getTile(emptySpawnPos)->hasSpawn() &&
                !monLoaded.getTile(monSpawnPos)->hasSpawn(),
            "S2 MonstersOnly must keep empty spawn and prune npc-only spawn");

    ChunkedMap npcLoaded;
    npcLoaded.createNew(64, 64, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0, 0);
    npcLoaded.getOrCreateTile(monSpawnPos);
    npcLoaded.getOrCreateTile(npcSpawnPos);
    npcLoaded.getOrCreateTile(emptySpawnPos);
    const auto rnRes = SpawnXmlReader::read(routedNpcXml, npcLoaded, SpawnKindFilter::NpcsOnly);
    require(rnRes.success && rnRes.spawns_loaded == 1 && rnRes.creatures_loaded == 1,
            "S2 NpcsOnly must emit npc-holding spawn and omit empty/monster-only spawns");
    require(npcLoaded.getTile(monSpawnPos)->hasSpawn() &&
                npcLoaded.getTile(monSpawnPos)->getSpawn()->effectiveRadius(true) == 2 &&
                npcLoaded.getTile(monSpawnPos)->hasCreature() &&
                npcLoaded.getTile(monSpawnPos)->getCreature()->is_npc &&
                npcLoaded.getTile(monSpawnPos)->getCreature()->name == "MovedNpc",
            "S2 NpcsOnly dropped NPC inside Monster-kind spawn");
    require(!npcLoaded.getTile(npcSpawnPos)->hasSpawn() &&
                !npcLoaded.getTile(emptySpawnPos)->hasSpawn(),
            "S2 NpcsOnly must omit spawns without NPCs");
  }

  // S3 regression: V5 + Unified with stray npc_file must write ExtSpawnFile
  // only, warn about omitted npc_file, and stay Unified on reload.
  {
    const fs::path uniDir = rootDir / "s3_v5_unified";
    fs::create_directories(uniDir);
    ChunkedMap v5Unified;
    v5Unified.createNew(64, 64, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0, 0);
    v5Unified.setFormatProfile({static_cast<uint32_t>(OtbmVersion::V5),
                                SpawnStorageMode::Unified, ""});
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
    require(SpawnXmlWriter::write(uniDir / "uni-spawn.xml", v5Unified,
                                  SpawnKindFilter::All),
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

    std::vector<std::string> detWarnings;
    const auto codecs = ZoneCodecRegistry::createDefault();
    const auto profile =
        MapFormatDetector::probeFileHeaderAndSidecars(uniOtbm, hdr, codecs, detWarnings);
    require(profile.spawn_mode == SpawnStorageMode::Unified,
            "S3 V5+Unified reload flipped to SplitMonsterNpc");
  }
}

} // namespace
