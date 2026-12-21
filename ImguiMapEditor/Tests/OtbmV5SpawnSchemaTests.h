#pragma once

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

  // Strict single-kind writer filtering
  ChunkedMap singleKindMap;
  singleKindMap.createNew(64, 64, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0, 0);
  const Position monOnlyPos{25, 25, 7};
  const Position npcOnlyPos{35, 35, 7};
  auto *monTile = singleKindMap.getOrCreateTile(monOnlyPos);
  monTile->setSpawn(std::make_unique<Spawn>(monOnlyPos, 2, SpawnKind::Monster, 0));
  auto onlyNpcInMon = std::make_unique<Creature>("LostNpc", 60, 2, true);
  onlyNpcInMon->setPosition(monOnlyPos);
  monTile->setCreature(std::move(onlyNpcInMon));

  auto *npcTile = singleKindMap.getOrCreateTile(npcOnlyPos);
  npcTile->setSpawn(std::make_unique<Spawn>(npcOnlyPos, 3, SpawnKind::Npc, 3));
  auto onlyMonInNpc = std::make_unique<Creature>("LostRat", 60, 2, false);
  onlyMonInNpc->setPosition(npcOnlyPos);
  npcTile->setCreature(std::move(onlyMonInNpc));

  const fs::path strictMonXml = rootDir / "strict-monster.xml";
  const fs::path strictNpcXml = rootDir / "strict-npc.xml";
  require(SpawnXmlWriter::write(strictMonXml, singleKindMap, SpawnKindFilter::MonstersOnly),
          "strict MonstersOnly write failed");
  require(SpawnXmlWriter::write(strictNpcXml, singleKindMap, SpawnKindFilter::NpcsOnly),
          "strict NpcsOnly write failed");

  ChunkedMap strictLoaded;
  strictLoaded.createNew(64, 64, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0, 0);
  strictLoaded.getOrCreateTile(monOnlyPos);
  strictLoaded.getOrCreateTile(npcOnlyPos);
  const auto smRes = SpawnXmlReader::read(strictMonXml, strictLoaded, SpawnKindFilter::MonstersOnly);
  const auto snRes = SpawnXmlReader::read(strictNpcXml, strictLoaded, SpawnKindFilter::NpcsOnly);
  require(smRes.success && smRes.spawns_loaded == 0 && smRes.creatures_loaded == 0,
          "MonstersOnly writer must omit empty/npc-only spawns");
  require(snRes.success && snRes.spawns_loaded == 0 && snRes.creatures_loaded == 0,
          "NpcsOnly writer must omit empty/monster-only spawns");
  require(strictLoaded.getTile(monOnlyPos)->getSpawn() == nullptr &&
              strictLoaded.getTile(npcOnlyPos)->getSpawn() == nullptr,
          "strict single-kind filter must not load skipped spawns");
}

} // namespace
