#pragma once
#include "Core/Config.h"
#include "Chunk.h"
#include "House.h"
#include "Tile.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

namespace MapEditor {
namespace Domain {

/**
 * Spatial index for a single floor level using chunk-based storage.
 */
class ChunkedFloor {
public:
  /**
   * Get tile at world coordinates.
   */
  Tile *getTile(int32_t x, int32_t y) const;

  /**
   * Get or create tile at world coordinates.
   */
  Tile *getOrCreateTile(int32_t x, int32_t y);

  /**
   * Set tile at world coordinates.
   */
  void setTile(int32_t x, int32_t y, std::unique_ptr<Tile> tile);

  /**
   * Remove tile at world coordinates.
   */
  std::unique_ptr<Tile> removeTile(int32_t x, int32_t y);

  /**
   * Get chunk at chunk coordinates (not world coordinates).
   */
  Chunk *getChunk(int32_t chunk_x, int32_t chunk_y) const;

  /**
   * Get or create chunk at chunk coordinates.
   */
  Chunk *getOrCreateChunk(int32_t chunk_x, int32_t chunk_y);

  /**
   * Get all chunks that intersect a world-coordinate bounding box.
   * Appends non-null chunks to the output vector.
   */
  void getChunksInRegion(int32_t min_x, int32_t min_y, int32_t max_x,
                         int32_t max_y, std::vector<Chunk *> &out_result) const;

  /**
   * Iterate over all tiles on this floor (const version).
   */
  template <typename Func> void forEachTile(Func &&callback) const {
    for (const auto &[key, chunk] : chunks_) {
      chunk->forEachTile(callback);
    }
  }

  /**
   * Iterate over all chunks on this floor.
   * Callback receives (const Chunk*).
   */
  template <typename Func> void forEachChunk(Func &&callback) const {
    for (const auto &[key, chunk] : chunks_) {
      callback(chunk.get());
    }
  }

  /**
   * Iterate over all tiles on this floor (mutable version).
   */
  template <typename Func> void forEachTileMutable(Func &&callback) {
    for (auto &[key, chunk] : chunks_) {
      chunk->forEachTileMutable(callback);
    }
  }

  /**
   * Get total tile count.
   */
  size_t getTileCount() const;

  /**
   * Clear all chunks and tiles.
   */
  void clear();

private:
  static uint64_t chunkKey(int32_t chunk_x, int32_t chunk_y) {
    return (static_cast<uint64_t>(static_cast<uint32_t>(chunk_x)) << 32) |
           static_cast<uint64_t>(static_cast<uint32_t>(chunk_y));
  }

  static void worldToChunk(int32_t world_x, int32_t world_y, int32_t &chunk_x,
                           int32_t &chunk_y, int &local_x, int &local_y) {
    // Bitwise operations handle negative 2's complement numbers correctly
    // (floor division semantics for shift, modulo semantics for mask)
    chunk_x = world_x >> 5; // Divide by 32 (floored)
    chunk_y = world_y >> 5;
    local_x = world_x & 0x1F; // Mod 32 (always positive 0-31)
    local_y = world_y & 0x1F;
  }

  // Sparse chunk storage - most of 60k x 60k map is empty
  std::unordered_map<uint64_t, std::unique_ptr<Chunk>> chunks_;
};

/**
 * Chunked map with spatial indexing for all 16 floor levels.
 *
 * PERFORMANCE vs std::unordered_map:
 * - O(1) chunk lookup instead of O(1) tile lookup
 * - Chunk contains 1024 tiles in contiguous memory
 * - Visible tile iteration is cache-friendly
 * - getChunksInRegion() enables viewport culling at chunk level
 */
class ChunkedMap {
public:
  static constexpr int16_t FLOOR_MIN = Config::Map::MIN_FLOOR;
  static constexpr int16_t FLOOR_MAX = Config::Map::MAX_FLOOR;
  static constexpr int16_t FLOOR_COUNT = FLOOR_MAX - FLOOR_MIN + 1;

  // ========== Tile Access ==========

  Tile *getTile(int32_t x, int32_t y, int16_t z) const;
  Tile *getTile(const Position &pos) const;

  Tile *getOrCreateTile(int32_t x, int32_t y, int16_t z);
  Tile *getOrCreateTile(const Position &pos);

  void setTile(int32_t x, int32_t y, int16_t z, std::unique_ptr<Tile> tile);
  void setTile(const Position &pos, std::unique_ptr<Tile> tile);

  std::unique_ptr<Tile> removeTile(int32_t x, int32_t y, int16_t z);
  std::unique_ptr<Tile> removeTile(const Position &pos);

  bool hasTile(const Position &pos) const;

  // ========== Chunk Access (for rendering) ==========

  /**
   * Get all chunks visible in a viewport region on a floor.
   * Appends non-null chunks to the output vector.
   * Use this in MapRenderer for cache-friendly tile iteration.
   */
  void getVisibleChunks(int32_t min_x, int32_t min_y, int32_t max_x,
                        int32_t max_y, int16_t floor,
                        std::vector<Chunk *> &out_result) const;

  /**
   * Get chunk directly from chunk coordinates.
   * PERFORMANCE: O(1) access to chunk for hot paths.
   */
  const Chunk *getChunk(int32_t chunk_x, int32_t chunk_y, int16_t z) const;

  /**
   * Notify map that a spawn was added or removed at position.
   * Updates the corresponding chunk's spawn count.
   */
  void notifySpawnChange(const Position &pos, bool added);

  // ========== Iteration ==========

  template <typename Func> void forEachTile(Func &&callback) const {
    for (const auto &floor : floors_) {
      floor.forEachTile(callback);
    }
  }

  /**
   * Iterate over all chunks in the map.
   * Callback receives (const Chunk* chunk, int16_t z).
   */
  template <typename Func> void forEachChunk(Func &&callback) const {
    for (int16_t z = FLOOR_MIN; z <= FLOOR_MAX; ++z) {
      floors_[z].forEachChunk([&](const Chunk *chunk) { callback(chunk, z); });
    }
  }

  template <typename Func> void forEachTileMutable(Func &&callback) {
    for (auto &floor : floors_) {
      floor.forEachTileMutable(callback);
    }
  }

  template <typename Func>
  void forEachTileOnFloor(int16_t floor, Func &&callback) const {
    if (floor >= FLOOR_MIN && floor <= FLOOR_MAX) {
      floors_[floor].forEachTile(callback);
    }
  }

  template <typename Func>
  void forEachTileOnFloorMutable(int16_t floor, Func &&callback) {
    if (floor >= FLOOR_MIN && floor <= FLOOR_MAX) {
      floors_[floor].forEachTileMutable(callback);
    }
  }

  // ========== Stats ==========

  size_t getTileCount() const;
  size_t getTileCount(int16_t floor) const;

  // ========== Management ==========

  void clear();

  /**
   * Create a deep copy of this map.
   * Used for operations that need to modify map data without affecting the
   * original (e.g., ID conversion for "Save As" operations).
   * @return New ChunkedMap with cloned tiles, towns, waypoints, and metadata
   */
  std::unique_ptr<ChunkedMap> clone() const;

  // ========== Metadata ==========

  void setSize(uint16_t width, uint16_t height);
  void setDescription(const std::string &description);
  void setFilename(const std::string &filename);
  void setName(const std::string &name);
  void setSpawnFile(const std::string &file) { spawn_file_ = file; }
  void setNpcFile(const std::string &file) { npc_file_ = file; }
  void setHouseFile(const std::string &file) { house_file_ = file; }
  void setZoneFile(const std::string &file) { zone_file_ = file; }
  void setCompressed(bool compressed) { is_compressed_ = compressed; }

  uint16_t getWidth() const { return width_; }
  uint16_t getHeight() const { return height_; }
  const std::string &getDescription() const { return description_; }
  const std::string &getFilename() const { return filename_; }
  const std::string &getName() const { return name_; }
  const std::string &getSpawnFile() const { return spawn_file_; }
  const std::string &getNpcFile() const { return npc_file_; }
  const std::string &getHouseFile() const { return house_file_; }
  const std::string &getZoneFile() const { return zone_file_; }
  bool isCompressed() const { return is_compressed_; }

  // ========== Zones (OTBM 5) ==========
  void addZone(uint16_t id, const std::string &name);
  void removeZone(uint16_t id);
  [[nodiscard]] std::string getZoneName(uint16_t id) const;
  [[nodiscard]] const std::unordered_map<uint16_t, std::string> &getZones() const {
    return zones_;
  }
  void clearZones();

  // ========== Creation ==========

  void createNew(uint16_t width, uint16_t height, uint32_t client_version);
  void createNew(uint16_t width, uint16_t height, uint32_t client_version,
                 uint32_t otbm_version, uint32_t items_major,
                 uint32_t items_minor, const std::string &description = "");

  // ========== Towns & Waypoints ==========

  // Town and Waypoint data structures
  struct Town {
    uint32_t id;
    std::string name;
    Position temple_position;
  };

  struct Waypoint {
    std::string name;
    Position position;
  };

  void addTown(uint32_t id, const std::string &name,
               const Position &temple_pos);
  void addWaypoint(const std::string &name, const Position &pos);
  bool upsertWaypoint(const std::string &name, const Position &pos);
  bool removeWaypointAt(const Position &pos);
  bool removeWaypointByName(const std::string &name);

  // Town CRUD operations
  void removeTown(uint32_t id);
  void updateTown(uint32_t id, const std::string &name, const Position &temple);
  Town *getTown(uint32_t id);
  const Town *getTown(uint32_t id) const;
  uint32_t getNextTownId() const;
  bool hasTownWithHouses(uint32_t town_id) const;

  // ========== Houses ==========
  void addHouse(std::unique_ptr<House> house);
  House *getHouse(uint32_t id);
  const std::unordered_map<uint32_t, std::unique_ptr<House>> &
  getHouses() const {
    return houses_;
  }

  // ========== Version Info ==========
  struct MapVersion {
    uint32_t otbm_version = 0;
    uint32_t client_version = 0;
    uint32_t items_major_version = 0; // OTB major version from OTBM header
    uint32_t items_minor_version = 0; // OTB minor version from OTBM header
  };

  const MapVersion &getVersion() const { return version_; }
  void setVersion(const MapVersion &v) {
    version_ = v;
    markChanged();
  }

  // ========== Modification Tracking ==========
  bool hasChanges() const { return has_changes_; }
  void markChanged() {
    has_changes_ = true;
    revision_++;
  }
  void clearChanges() { has_changes_ = false; }

  /**
   * Get revision counter. Incremented on every modification.
   * Used by renderers to detect if cached geometry is stale.
   */
  uint32_t getRevision() const { return revision_; }

  const std::vector<Town> &getTowns() const { return towns_; }
  std::vector<Town> &getTowns() { return towns_; } // Mutable for dialog editing
  const std::vector<Waypoint> &getWaypoints() const { return waypoints_; }
  Waypoint *getWaypointAtMutable(const Position &pos) {
    uint64_t key = positionToKey(pos);
    auto it = waypoint_lookup_.find(key);
    if (it == waypoint_lookup_.end() || it->second >= waypoints_.size()) {
      return nullptr;
    }
    return &waypoints_[it->second];
  }

  void clearWaypoints() {
    waypoints_.clear();
    waypoint_lookup_.clear();
    markChanged();
  }

  /**
   * O(1) lookup of waypoint at a specific position.
   * @return Pointer to waypoint if one exists at this position, nullptr
   * otherwise.
   */
  const Waypoint *getWaypointAt(const Position &pos) const {
    uint64_t key = positionToKey(pos);
    auto it = waypoint_lookup_.find(key);
    if (it != waypoint_lookup_.end()) {
      size_t idx = it->second;
      if (idx < waypoints_.size()) {
        return &waypoints_[idx];
      }
    }
    return nullptr;
  }

private:
  std::array<ChunkedFloor, FLOOR_COUNT> floors_;

  // Metadata
  uint16_t width_ = 0;
  uint16_t height_ = 0;
  std::string description_;
  std::string filename_;
  std::string name_;
  std::string spawn_file_;
  std::string npc_file_;
  std::string house_file_;
  std::string zone_file_;
  bool is_compressed_ = false;
  uint32_t client_version_ = 0;

  // Zones (OTBM 5)
  std::unordered_map<uint16_t, std::string> zones_;

  // Towns & Waypoints
  std::vector<Town> towns_;
  std::vector<Waypoint> waypoints_;
  // O(1) position lookup. Stores an index into `waypoints_` to avoid pointer
  // invalidation when the vector reallocates.
  std::unordered_map<uint64_t, size_t> waypoint_lookup_;
  std::unordered_map<uint32_t, std::unique_ptr<House>> houses_;

  // Version and state
  MapVersion version_;
  bool has_changes_ = false;
  uint32_t revision_ = 0;

  static uint64_t positionToKey(const Position &pos) {
    // Use the safe 64-bit packing logic from Position
    // Supports negative coordinates and large maps (up to +/- 134 million)
    return pos.pack();
  }
};

} // namespace Domain
} // namespace MapEditor
