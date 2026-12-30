#include "Services/Map/MapMergeEntities.h"

#include "Core/BrushId.h"
#include "Core/Config.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/OpaqueTileData.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Domain/TileMetadataTransfer.h"
#include "IO/SpawnXmlReader.h"
#include "IO/Spawns/SpawnXmlModelUtils.h"

#include <algorithm>
#include <format>
#include <memory>
#include <spdlog/spdlog.h>
#include <unordered_set>
#include <vector>

namespace MapEditor::Services {
namespace {

[[nodiscard]] bool isPositionWithin(int64_t x, int64_t y, int64_t z,
                                    int32_t max_x, int32_t max_y) noexcept {
  return x >= 0 && y >= 0 && x <= max_x && y <= max_y &&
         z >= Domain::ChunkedMap::FLOOR_MIN &&
         z <= Domain::ChunkedMap::FLOOR_MAX;
}

[[nodiscard]] Domain::Position shiftPositivePositionOrReset(
    const Domain::Position &pos, const Domain::Position &offset,
    int32_t max_x, int32_t max_y) noexcept {
  if (!pos.isPositive()) {
    return Domain::Position{0, 0, 0};
  }
  const int64_t nx = static_cast<int64_t>(pos.x) + offset.x;
  const int64_t ny = static_cast<int64_t>(pos.y) + offset.y;
  const int64_t nz = static_cast<int64_t>(pos.z) + offset.z;
  if (nx > 0 && ny > 0 && isPositionWithin(nx, ny, nz, max_x, max_y)) {
    return Domain::Position{static_cast<int32_t>(nx), static_cast<int32_t>(ny),
                            static_cast<int16_t>(nz)};
  }
  return Domain::Position{0, 0, 0};
}

void normalizeSpawnRules(Domain::Spawn &spawn) noexcept {
  // Locked editor product rule: spawn radius >= 1 (never 0 or unlimited -1).
  if (spawn.kinds == Domain::SpawnKind::None) {
    spawn.kinds = Domain::SpawnKind::Monster | Domain::SpawnKind::Npc;
  }
  if (spawn.hasMonsters()) {
    if (spawn.radius < Config::Spawn::MIN_RADIUS) {
      spawn.radius = Config::Spawn::MIN_RADIUS;
    }
    if (spawn.npc_radius < 0) {
      spawn.npc_radius = 0;
    }
  } else if (spawn.hasNpcs()) {
    if (spawn.radius < 0) {
      spawn.radius = 0;
    }
    if (spawn.npc_radius < 0) {
      spawn.npc_radius = 0;
    }
    if (spawn.radius < Config::Spawn::MIN_RADIUS &&
        spawn.npc_radius < Config::Spawn::MIN_RADIUS) {
      spawn.npc_radius = Config::Spawn::MIN_RADIUS;
    }
  }
}

void normalizeCreatureRules(Domain::Creature &creature,
                            const Domain::Position &target_pos) noexcept {
  creature.setPosition(target_pos);
  // Locked editor product rule: minimum spawn time = 10s globally.
  if (creature.spawn_time < Config::Spawn::MIN_SPAWN_TIME) {
    creature.spawn_time = Config::Spawn::MIN_SPAWN_TIME;
  }
  for (auto &alt : creature.alternatives) {
    if (alt.spawn_time < Config::Spawn::MIN_SPAWN_TIME) {
      alt.spawn_time = Config::Spawn::MIN_SPAWN_TIME;
    }
  }
}

[[nodiscard]] bool updateHouseEntryAndDetachOld(
    Domain::ChunkedMap &target_map, Domain::House &house,
    const Domain::Position &new_entry,
    Domain::History::HistoryManager *history) {
  if (!new_entry.isPositive() || house.entry_position == new_entry) {
    return false;
  }
  if (history) {
    history->recordHouseExitBefore(&target_map, house.id);
  }
  if (house.entry_position.isPositive()) {
    if (Domain::Tile *old_tile = target_map.getTile(house.entry_position)) {
      if (history) {
        history->recordTileBefore(house.entry_position, old_tile);
      }
      if (old_tile->removeHouseExitId(house.id) && !old_tile->isHouseExit()) {
        old_tile->setHouseExitBrushId(Core::InvalidBrushId);
      }
    }
  }
  house.entry_position = new_entry;
  target_map.markChanged();
  return true;
}

void stripTileHouseMetadata(Domain::Tile &tile) {
  if (tile.isHouseTile()) {
    tile.setHouseId(0);
    tile.setHouseBrushId(Core::InvalidBrushId);
  }
  if (tile.isHouseExit() ||
      tile.getHouseExitBrushId() != Core::InvalidBrushId) {
    tile.clearHouseExitIds();
    tile.setHouseExitBrushId(Core::InvalidBrushId);
  }
}

} // namespace

void MapMergeEntities::mergeTowns(
    Domain::ChunkedMap &target_map, const Domain::ChunkedMap &source,
    const Domain::Position &offset, ImportBehavior mode, int32_t max_x,
    int32_t max_y, Domain::History::HistoryManager *history,
    std::unordered_map<uint32_t, uint32_t> &town_id_map, int &out_merged) {
  if (mode == ImportBehavior::DontImport || source.getTowns().empty()) {
    return;
  }

  std::vector<Domain::ChunkedMap::Town> sorted_towns = source.getTowns();
  std::sort(sorted_towns.begin(), sorted_towns.end(),
            [](const auto &a, const auto &b) { return a.id < b.id; });

  // Snapshot pre-existing target towns before inserting any imported entities
  // so SmartMerge never collides with or merges into newly allocated IDs.
  std::unordered_map<uint32_t, std::string> pre_existing_towns;
  std::unordered_set<uint32_t> reserved_ids;
  uint32_t next_fresh_town_id = 1u;
  for (const auto &t : target_map.getTowns()) {
    if (t.id != 0u) {
      pre_existing_towns.emplace(t.id, t.name);
      reserved_ids.insert(t.id);
      if (t.id >= next_fresh_town_id) {
        next_fresh_town_id = t.id + 1u;
      }
    }
  }

  struct PlannedTown {
    const Domain::ChunkedMap::Town *src = nullptr;
    Domain::Position shifted_temple{};
    uint32_t target_id = 0u;
    bool skip_insert = false;
    bool needs_fresh_id = false;
  };

  std::vector<PlannedTown> plans;
  plans.reserve(sorted_towns.size());

  for (const auto &src_town : sorted_towns) {
    if (src_town.id == 0u) {
      continue;
    }
    PlannedTown plan;
    plan.src = &src_town;
    plan.shifted_temple = shiftPositivePositionOrReset(
        src_town.temple_position, offset, max_x, max_y);

    const auto pre_it = pre_existing_towns.find(src_town.id);
    const bool has_pre = (pre_it != pre_existing_towns.end());

    switch (mode) {
    case ImportBehavior::Merge:
      plan.target_id = src_town.id;
      plan.skip_insert = has_pre || !reserved_ids.insert(src_town.id).second;
      break;
    case ImportBehavior::SmartMerge:
      if (has_pre) {
        if (pre_it->second == src_town.name) {
          plan.target_id = src_town.id;
          plan.skip_insert = true;
        } else {
          plan.needs_fresh_id = true;
        }
      } else if (reserved_ids.insert(src_town.id).second) {
        plan.target_id = src_town.id;
      } else {
        plan.needs_fresh_id = true;
      }
      break;
    case ImportBehavior::Insert:
      plan.needs_fresh_id = true;
      break;
    case ImportBehavior::DontImport:
      plan.skip_insert = true;
      break;
    }
    plans.push_back(plan);
  }

  auto allocateFreshTownId = [&]() -> uint32_t {
    while (next_fresh_town_id == 0u ||
           reserved_ids.contains(next_fresh_town_id)) {
      ++next_fresh_town_id;
    }
    const uint32_t allocated = next_fresh_town_id++;
    reserved_ids.insert(allocated);
    return allocated;
  };

  for (auto &plan : plans) {
    if (plan.needs_fresh_id) {
      plan.target_id = allocateFreshTownId();
    }
    town_id_map[plan.src->id] = plan.target_id;
    if (plan.skip_insert) {
      continue;
    }
    if (history) {
      history->recordTownBefore(&target_map, plan.target_id);
    }
    target_map.addTown(plan.target_id, plan.src->name, plan.shifted_temple);
    ++out_merged;
  }
}

void MapMergeEntities::mergeHouses(
    Domain::ChunkedMap &target_map, const Domain::ChunkedMap &source,
    const Domain::Position &offset, ImportBehavior mode, int32_t max_x,
    int32_t max_y, Domain::History::HistoryManager *history,
    const std::unordered_map<uint32_t, uint32_t> &town_id_map,
    std::unordered_map<uint32_t, uint32_t> &house_id_map, int &out_merged,
    int &out_exits_updated, std::vector<uint32_t> *out_inserted_house_ids) {
  if (mode == ImportBehavior::DontImport || source.getHouses().empty()) {
    return;
  }

  std::vector<const Domain::House *> sorted_houses;
  sorted_houses.reserve(source.getHouses().size());
  for (const auto &[id, house] : source.getHouses()) {
    if (house && id != 0u) {
      sorted_houses.push_back(house.get());
    }
  }
  std::sort(sorted_houses.begin(), sorted_houses.end(),
            [](const auto *a, const auto *b) { return a->id < b->id; });

  // Snapshot pre-existing target houses before inserting any imported entities
  // so SmartMerge compares strictly against pre-import target metadata and
  // freshly allocated IDs never collide with pending non-conflicting source IDs.
  struct ExistingHouseSnapshot {
    std::string name;
    uint32_t town_id = 0u;
  };
  std::unordered_map<uint32_t, ExistingHouseSnapshot> pre_existing_houses;
  std::unordered_set<uint32_t> reserved_ids;
  for (const auto &[id, house] : target_map.getHouses()) {
    if (house && id != 0u) {
      pre_existing_houses.emplace(
          id, ExistingHouseSnapshot{house->name, house->town_id});
      reserved_ids.insert(id);
    }
  }

  struct PlannedHouse {
    const Domain::House *src = nullptr;
    uint32_t mapped_town_id = 0u;
    Domain::Position shifted_entry{};
    uint32_t target_id = 0u;
    bool skip_insert = false;
    bool reuse_existing = false;
    bool needs_fresh_id = false;
  };

  std::vector<PlannedHouse> plans;
  plans.reserve(sorted_houses.size());

  for (const Domain::House *src_house : sorted_houses) {
    PlannedHouse plan;
    plan.src = src_house;
    if (const auto it = town_id_map.find(src_house->town_id);
        it != town_id_map.end()) {
      plan.mapped_town_id = it->second;
    }

    plan.shifted_entry = shiftPositivePositionOrReset(
        src_house->entry_position, offset, max_x, max_y);

    const auto pre_it = pre_existing_houses.find(src_house->id);
    const bool has_pre = (pre_it != pre_existing_houses.end());

    switch (mode) {
    case ImportBehavior::Merge:
      plan.target_id = src_house->id;
      if (has_pre) {
        plan.reuse_existing = true;
        plan.skip_insert = true;
      } else {
        plan.skip_insert = !reserved_ids.insert(src_house->id).second;
      }
      break;
    case ImportBehavior::SmartMerge:
      if (has_pre) {
        if (pre_it->second.name == src_house->name &&
            pre_it->second.town_id == plan.mapped_town_id) {
          plan.target_id = src_house->id;
          plan.reuse_existing = true;
          plan.skip_insert = true;
        } else {
          plan.needs_fresh_id = true;
        }
      } else if (reserved_ids.insert(src_house->id).second) {
        plan.target_id = src_house->id;
      } else {
        plan.needs_fresh_id = true;
      }
      break;
    case ImportBehavior::Insert:
      plan.needs_fresh_id = true;
      break;
    case ImportBehavior::DontImport:
      plan.skip_insert = true;
      break;
    }
    plans.push_back(plan);
  }

  uint32_t next_fresh_house_id = 1u;
  auto allocateFreshHouseId = [&]() -> uint32_t {
    while (next_fresh_house_id == 0u ||
           reserved_ids.contains(next_fresh_house_id)) {
      ++next_fresh_house_id;
    }
    const uint32_t allocated = next_fresh_house_id++;
    reserved_ids.insert(allocated);
    return allocated;
  };

  for (auto &plan : plans) {
    if (plan.needs_fresh_id) {
      plan.target_id = allocateFreshHouseId();
    }
    house_id_map[plan.src->id] = plan.target_id;
    if (plan.reuse_existing) {
      if (Domain::House *existing = target_map.getHouse(plan.target_id);
          existing != nullptr && !existing->entry_position.isPositive() &&
          plan.shifted_entry.isPositive() &&
          updateHouseEntryAndDetachOld(target_map, *existing,
                                       plan.shifted_entry, history)) {
        ++out_exits_updated;
      }
    }
    if (plan.skip_insert) {
      continue;
    }

    auto created = std::make_unique<Domain::House>(plan.target_id);
    created->name = plan.src->name;
    created->entry_position = plan.shifted_entry;
    created->rent = plan.src->rent;
    created->town_id = plan.mapped_town_id;
    created->is_guildhall = plan.src->is_guildhall;
    created->client_id = plan.src->client_id;
    created->beds = plan.src->beds;

    if (history) {
      history->recordHouseBefore(&target_map, plan.target_id);
    }
    target_map.addHouse(std::move(created));
    if (out_inserted_house_ids) {
      out_inserted_house_ids->push_back(plan.target_id);
    }
    ++out_merged;
  }
}

void MapMergeEntities::mergeWaypoints(
    Domain::ChunkedMap &target_map, const Domain::ChunkedMap &source,
    const Domain::Position &offset, bool overwrite_existing, int32_t max_x,
    int32_t max_y, Domain::History::HistoryManager *history, int &out_merged) {
  for (const auto &wp : source.getWaypoints()) {
    if (wp.name.empty()) {
      continue;
    }
    if (!overwrite_existing) {
      const auto *existing = target_map.getWaypointByName(wp.name);
      if (existing != nullptr && existing->name == wp.name) {
        continue;
      }
    }
    const Domain::Position shifted =
        shiftPositivePositionOrReset(wp.position, offset, max_x, max_y);
    if (!shifted.isPositive()) {
      continue;
    }
    if (history) {
      history->recordWaypointBefore(&target_map, wp.name);
    }
    if (target_map.upsertWaypoint(wp.name, shifted)) {
      ++out_merged;
    }
  }
}

void MapMergeEntities::detachOverwrittenTargetHouse(
    Domain::ChunkedMap &target_map, const Domain::Tile *existing_tile,
    const Domain::Position &target_pos,
    Domain::History::HistoryManager *history) {
  if (!existing_tile) {
    return;
  }
  if (existing_tile->getHouseId() != 0u) {
    target_map.removeHouseTile(existing_tile->getHouseId(), target_pos);
  }
  if (existing_tile->isHouseExit()) {
    for (uint32_t exit_house_id : existing_tile->getHouseExitIds()) {
      if (auto *house = target_map.getHouse(exit_house_id);
          house && house->entry_position == target_pos) {
        if (history) {
          history->recordHouseExitBefore(&target_map, exit_house_id);
        }
        house->entry_position = {};
        target_map.markChanged();
      }
    }
  }
}

void MapMergeEntities::remapClonedTileHouseMetadata(
    Domain::ChunkedMap &target_map, Domain::Tile &tile,
    const Domain::Position &target_pos, ImportBehavior house_mode,
    const std::unordered_map<uint32_t, uint32_t> &house_id_map,
    Domain::History::HistoryManager *history) {
  if (house_mode == ImportBehavior::DontImport || house_id_map.empty()) {
    stripTileHouseMetadata(tile);
    return;
  }

  if (const uint32_t src_hid = tile.getHouseId(); src_hid != 0u) {
    if (const auto it = house_id_map.find(src_hid);
        it != house_id_map.end() && it->second != 0u &&
        target_map.getHouse(it->second) != nullptr) {
      tile.setHouseId(it->second);
      tile.addFlag(Domain::TileFlag::ProtectionZone);
      target_map.addHouseTile(it->second, target_pos);
    } else {
      tile.setHouseId(0u);
      tile.setHouseBrushId(Core::InvalidBrushId);
    }
  }

  if (tile.isHouseExit() ||
      tile.getHouseExitBrushId() != Core::InvalidBrushId) {
    const std::vector<uint32_t> old_exits = tile.getHouseExitIds();
    tile.clearHouseExitIds();
    bool kept_any = false;
    for (uint32_t src_exit_id : old_exits) {
      if (const auto it = house_id_map.find(src_exit_id);
          it != house_id_map.end() && it->second != 0u &&
          target_map.getHouse(it->second) != nullptr) {
        tile.addHouseExitId(it->second);
        if (auto *h = target_map.getHouse(it->second);
            h && !h->entry_position.isPositive()) {
          if (history) {
            history->recordHouseExitBefore(&target_map, it->second);
          }
          h->entry_position = target_pos;
          target_map.markChanged();
        }
        kept_any = true;
      }
    }
    if (!kept_any) {
      tile.setHouseExitBrushId(Core::InvalidBrushId);
    }
  }
}

void MapMergeEntities::mergeExistingTileHouseMetadata(
    Domain::ChunkedMap &target_map, const Domain::Tile &source_tile,
    Domain::Tile &existing_tile, const Domain::Position &target_pos,
    ImportBehavior house_mode,
    const std::unordered_map<uint32_t, uint32_t> &house_id_map,
    Domain::History::HistoryManager *history) {
  if (house_mode == ImportBehavior::DontImport || house_id_map.empty()) {
    return;
  }

  if (!existing_tile.isHouseTile() && source_tile.getHouseId() != 0u) {
    if (const auto it = house_id_map.find(source_tile.getHouseId());
        it != house_id_map.end() && it->second != 0u &&
        target_map.getHouse(it->second) != nullptr) {
      existing_tile.setHouseId(it->second);
      existing_tile.setHouseBrushId(source_tile.getHouseBrushId());
      existing_tile.addFlag(Domain::TileFlag::ProtectionZone);
      target_map.addHouseTile(it->second, target_pos);
    }
  }

  if (source_tile.isHouseExit()) {
    for (uint32_t src_exit_id : source_tile.getHouseExitIds()) {
      if (const auto it = house_id_map.find(src_exit_id);
          it != house_id_map.end() && it->second != 0u &&
          target_map.getHouse(it->second) != nullptr) {
        existing_tile.addHouseExitId(it->second);
        if (existing_tile.getHouseExitBrushId() == Core::InvalidBrushId) {
          existing_tile.setHouseExitBrushId(source_tile.getHouseExitBrushId());
        }
        if (auto *h = target_map.getHouse(it->second);
            h && !h->entry_position.isPositive()) {
          if (history) {
            history->recordHouseExitBefore(&target_map, it->second);
          }
          h->entry_position = target_pos;
          target_map.markChanged();
        }
      }
    }
  }
}

void MapMergeEntities::syncHouseExitTiles(
    Domain::ChunkedMap &target_map,
    const std::unordered_map<uint32_t, uint32_t> &house_id_map,
    Domain::History::HistoryManager *history) {
  for (const auto &[src_id, dst_id] : house_id_map) {
    (void)src_id;
    const Domain::House *house = target_map.getHouse(dst_id);
    if (!house || !house->entry_position.isPositive()) {
      continue;
    }
    Domain::Tile *exit_tile = target_map.getTile(house->entry_position);
    if (!exit_tile || exit_tile->hasHouseExit(dst_id)) {
      continue;
    }
    if (history) {
      history->recordTileBefore(house->entry_position, exit_tile);
    }
    exit_tile->addHouseExitId(dst_id);
  }
}

void MapMergeEntities::finalizeClonedTileSpawnsAndCreatures(
    Domain::Tile &tile, const Domain::Position &target_pos,
    SpawnImportBehavior spawn_mode, int &out_spawns_merged,
    int &out_creatures_merged) {
  if (spawn_mode == SpawnImportBehavior::DontImport) {
    tile.removeSpawn();
    tile.setSpawnBrushId(Core::InvalidBrushId);
    tile.setNpcSpawnBrushId(Core::InvalidBrushId);
    tile.clearCreatures();
    tile.setCreatureBrushId(false, Core::InvalidBrushId);
    tile.setCreatureBrushId(true, Core::InvalidBrushId);
    return;
  }

  if (Domain::Spawn *sp = tile.getSpawn()) {
    sp->position = target_pos;
    normalizeSpawnRules(*sp);
    ++out_spawns_merged;
  }

  tile.forEachCreatureMutable([&](Domain::Creature &c) {
    normalizeCreatureRules(c, target_pos);
    ++out_creatures_merged;
  });
}

void MapMergeEntities::mergeSpawnsAndCreaturesIntoExistingTile(
    const Domain::Tile &source_tile, Domain::Tile &existing_tile,
    const Domain::Position &target_pos, SpawnImportBehavior spawn_mode,
    bool disallow_duplicate_monster_per_tile,
    std::vector<std::string> *warnings, int &out_spawns_merged,
    int &out_creatures_merged) {
  if (spawn_mode == SpawnImportBehavior::DontImport) {
    return;
  }

  if (const Domain::Spawn *src_spawn = source_tile.getSpawn()) {
    Domain::Spawn incoming = *src_spawn;
    incoming.position = target_pos;
    normalizeSpawnRules(incoming);

    if (!existing_tile.hasSpawn()) {
      existing_tile.setSpawn(std::make_unique<Domain::Spawn>(incoming));
      existing_tile.setSpawnBrushId(source_tile.getSpawnBrushId());
      existing_tile.setNpcSpawnBrushId(source_tile.getNpcSpawnBrushId());
      ++out_spawns_merged;
    } else if (Domain::Spawn *dst_spawn = existing_tile.getSpawn()) {
      (void)IO::SpawnXmlReader::mergeSpawnData(*dst_spawn, incoming);
      dst_spawn->position = target_pos;
      normalizeSpawnRules(*dst_spawn);
      if (Domain::Chunk *chunk = existing_tile.getParentChunk()) {
        chunk->invalidateSpawns();
      }
      existing_tile.markDirty();
      ++out_spawns_merged;
    }
  }

  for (const bool is_npc : {false, true}) {
    const Domain::Creature *src_c = source_tile.getCreatureByKind(is_npc);
    if (!src_c) {
      continue;
    }
    Domain::Creature incoming = *src_c;
    normalizeCreatureRules(incoming, target_pos);

    if (Domain::Creature *dst_c = existing_tile.getCreatureByKind(is_npc)) {
      bool added_any = false;
      auto tryAppend = [&](const Domain::CreatureAlternative &cand) {
        if (!is_npc && disallow_duplicate_monster_per_tile &&
            IO::SpawnDetail::hasMonsterNameOnTile(*dst_c, cand.name)) {
          const std::string msg = std::format(
              "MapMerge: Skipping duplicate monster name '{}' on tile "
              "({},{},{}) (disallowed by target format)",
              cand.name, target_pos.x, target_pos.y, target_pos.z);
          spdlog::warn("{}", msg);
          if (warnings) {
            warnings->push_back(msg);
          }
          return;
        }
        if (IO::SpawnXmlReader::appendUniqueCreatureAlternative(*dst_c, cand)) {
          ++out_creatures_merged;
          added_any = true;
        }
      };

      const Domain::CreatureAlternative primary_alt{
          incoming.name, incoming.weight, incoming.spawn_time,
          incoming.direction};
      tryAppend(primary_alt);
      for (const auto &alt : incoming.alternatives) {
        tryAppend(alt);
      }
      if (added_any) {
        existing_tile.markDirty();
      }
    } else {
      auto cloned = std::make_unique<Domain::Creature>(std::move(incoming));
      if (is_npc) {
        existing_tile.setNpc(std::move(cloned));
      } else {
        existing_tile.setMonster(std::move(cloned));
      }
      existing_tile.setCreatureBrushId(is_npc,
                                       source_tile.getCreatureBrushId(is_npc));
      ++out_creatures_merged;
    }
  }
}

void MapMergeEntities::transformItemTreeForMerge(
    Domain::Item &item, const Domain::Position &offset, int32_t max_x,
    int32_t max_y, bool translate_fluids, Domain::FluidMapping src_fluid,
    Domain::FluidMapping dst_fluid, int &out_teleports_shifted,
    int &out_fluids_translated) {
  if (const Domain::Position *dest = item.getTeleportDestination();
      dest && dest->isPositive()) {
    const int64_t nx = static_cast<int64_t>(dest->x) + offset.x;
    const int64_t ny = static_cast<int64_t>(dest->y) + offset.y;
    const int64_t nz = static_cast<int64_t>(dest->z) + offset.z;
    if (nx > 0 && ny > 0 && nx <= max_x && ny <= max_y &&
        nz >= Domain::ChunkedMap::FLOOR_MIN &&
        nz <= Domain::ChunkedMap::FLOOR_MAX) {
      const Domain::Position shifted{static_cast<int32_t>(nx),
                                     static_cast<int32_t>(ny),
                                     static_cast<int16_t>(nz)};
      if (shifted != *dest) {
        item.setTeleportDestination(shifted);
        ++out_teleports_shifted;
      }
    } else {
      item.clearTeleportDestination();
    }
  }

  if (translate_fluids && src_fluid != dst_fluid) {
    if (const Domain::ItemType *type = item.getType();
        type && (type->isFluidContainer() || type->isSplash())) {
      const uint16_t old_sub = item.getSubtype();
      const uint16_t new_sub =
          Domain::translateFluidId(old_sub, src_fluid, dst_fluid);
      if (new_sub != old_sub) {
        item.setSubtype(new_sub);
        ++out_fluids_translated;
      }
    }
  }

  if (item.isContainer()) {
    for (auto &child : item.mutableContainerItems()) {
      if (child) {
        transformItemTreeForMerge(*child, offset, max_x, max_y,
                                  translate_fluids, src_fluid, dst_fluid,
                                  out_teleports_shifted, out_fluids_translated);
      }
    }
  }
}

void MapMergeEntities::transformTileItemsForMerge(
    Domain::Tile &tile, const Domain::Position &offset, int32_t max_x,
    int32_t max_y, bool translate_fluids, Domain::FluidMapping src_fluid,
    Domain::FluidMapping dst_fluid, int &out_teleports_shifted,
    int &out_fluids_translated) {
  if (Domain::Item *ground = tile.getGround()) {
    transformItemTreeForMerge(*ground, offset, max_x, max_y, translate_fluids,
                              src_fluid, dst_fluid, out_teleports_shifted,
                              out_fluids_translated);
  }
  const size_t count = tile.getItemCount();
  for (size_t i = 0; i < count; ++i) {
    if (Domain::Item *item = tile.getItem(i)) {
      transformItemTreeForMerge(*item, offset, max_x, max_y, translate_fluids,
                                src_fluid, dst_fluid, out_teleports_shifted,
                                out_fluids_translated);
    }
  }
}

void MapMergeEntities::mergeTileMetadataAndOpaque(
    const Domain::Tile &source_tile, Domain::Tile &existing_tile) {
  const uint32_t src_flags = static_cast<uint32_t>(source_tile.getFlags());
  if (src_flags != 0u) {
    existing_tile.orMapFlags(src_flags);
    for (const Domain::TileFlag flag : Domain::TileMetadata::kZoneBrushFlags) {
      if (existing_tile.hasFlag(flag) &&
          existing_tile.getZoneBrushId(flag) == Core::InvalidBrushId) {
        const Core::BrushId src_bid = source_tile.getZoneBrushId(flag);
        if (src_bid != Core::InvalidBrushId) {
          existing_tile.setZoneBrushId(flag, src_bid);
        }
      }
    }
  }

  if (source_tile.hasOptionalBorder()) {
    existing_tile.setOptionalBorder(true);
    if (existing_tile.getOptionalBorderBrushId() == Core::InvalidBrushId) {
      existing_tile.setOptionalBorderBrushId(
          source_tile.getOptionalBorderBrushId());
    }
  }

  if (const Domain::InvalidZoneState *src_opaque =
          source_tile.getOpaqueData()) {
    if (!existing_tile.hasOpaqueData()) {
      existing_tile.setOpaqueData(
          std::make_unique<Domain::InvalidZoneState>(*src_opaque));
      existing_tile.markDirty();
    } else if (Domain::InvalidZoneState *dst_opaque =
                   existing_tile.getOpaqueData()) {
      if (src_opaque->unknownMapFlags != 0u) {
        existing_tile.orUnknownMapFlags(src_opaque->unknownMapFlags);
      }
      for (const auto &attr : src_opaque->opaqueAttributes) {
        dst_opaque->opaqueAttributes.push_back(attr);
      }
      for (const auto &node : src_opaque->opaqueChildNodes) {
        dst_opaque->opaqueChildNodes.push_back(node);
      }
      dst_opaque->hasStructuralMismatch =
          dst_opaque->hasStructuralMismatch ||
          src_opaque->hasStructuralMismatch;
      existing_tile.markDirty();
    }
  }
}

} // namespace MapEditor::Services
