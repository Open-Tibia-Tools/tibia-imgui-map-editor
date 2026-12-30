#pragma once

#include "Domain/FluidColorMap.h"
#include "Domain/Position.h"
#include "Services/MapMergeService.h"
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
class Item;
class Tile;
namespace History {
class HistoryManager;
}
} // namespace Domain

namespace Services {

/**
 * Cohesive collaborator handling RME-parity entity merging during map import:
 * Towns, Houses (+ exit sync & orphan cleanup), Waypoints, Spawns/Creatures
 * (with locked product rules: radius >= 1, spawn_time >= 10s), Teleport
 * destination shifting, fluid subtype translation, and tile metadata merging.
 */
class MapMergeEntities {
public:
  MapMergeEntities() = delete;

  static void mergeTowns(
      Domain::ChunkedMap &target_map,
      const Domain::ChunkedMap &source,
      const Domain::Position &offset,
      ImportBehavior mode,
      int32_t max_x,
      int32_t max_y,
      Domain::History::HistoryManager *history,
      std::unordered_map<uint32_t, uint32_t> &town_id_map,
      int &out_merged);

  static void mergeHouses(
      Domain::ChunkedMap &target_map,
      const Domain::ChunkedMap &source,
      const Domain::Position &offset,
      ImportBehavior mode,
      int32_t max_x,
      int32_t max_y,
      Domain::History::HistoryManager *history,
      const std::unordered_map<uint32_t, uint32_t> &town_id_map,
      std::unordered_map<uint32_t, uint32_t> &house_id_map,
      int &out_merged,
      int &out_exits_updated,
      std::vector<uint32_t> *out_inserted_house_ids = nullptr);

  static void mergeWaypoints(
      Domain::ChunkedMap &target_map,
      const Domain::ChunkedMap &source,
      const Domain::Position &offset,
      bool overwrite_existing,
      int32_t max_x,
      int32_t max_y,
      Domain::History::HistoryManager *history,
      int &out_merged);

  static void detachOverwrittenTargetHouse(
      Domain::ChunkedMap &target_map,
      const Domain::Tile *existing_tile,
      const Domain::Position &target_pos,
      Domain::History::HistoryManager *history);

  static void remapClonedTileHouseMetadata(
      Domain::ChunkedMap &target_map,
      Domain::Tile &tile,
      const Domain::Position &target_pos,
      ImportBehavior house_mode,
      const std::unordered_map<uint32_t, uint32_t> &house_id_map,
      Domain::History::HistoryManager *history);

  static void mergeExistingTileHouseMetadata(
      Domain::ChunkedMap &target_map,
      const Domain::Tile &source_tile,
      Domain::Tile &existing_tile,
      const Domain::Position &target_pos,
      ImportBehavior house_mode,
      const std::unordered_map<uint32_t, uint32_t> &house_id_map,
      Domain::History::HistoryManager *history);

  static void syncHouseExitTiles(
      Domain::ChunkedMap &target_map,
      const std::unordered_map<uint32_t, uint32_t> &house_id_map,
      Domain::History::HistoryManager *history);

  static void finalizeClonedTileSpawnsAndCreatures(
      Domain::Tile &tile,
      const Domain::Position &target_pos,
      SpawnImportBehavior spawn_mode,
      int &out_spawns_merged,
      int &out_creatures_merged);

  static void mergeSpawnsAndCreaturesIntoExistingTile(
      const Domain::Tile &source_tile,
      Domain::Tile &existing_tile,
      const Domain::Position &target_pos,
      SpawnImportBehavior spawn_mode,
      bool disallow_duplicate_monster_per_tile,
      std::vector<std::string> *warnings,
      int &out_spawns_merged,
      int &out_creatures_merged);

  static void transformItemTreeForMerge(
      Domain::Item &item,
      const Domain::Position &offset,
      int32_t max_x,
      int32_t max_y,
      bool translate_fluids,
      Domain::FluidMapping src_fluid,
      Domain::FluidMapping dst_fluid,
      int &out_teleports_shifted,
      int &out_fluids_translated);

  static void transformTileItemsForMerge(
      Domain::Tile &tile,
      const Domain::Position &offset,
      int32_t max_x,
      int32_t max_y,
      bool translate_fluids,
      Domain::FluidMapping src_fluid,
      Domain::FluidMapping dst_fluid,
      int &out_teleports_shifted,
      int &out_fluids_translated);

  static void mergeTileMetadataAndOpaque(
      const Domain::Tile &source_tile,
      Domain::Tile &existing_tile);
};

} // namespace Services
} // namespace MapEditor
