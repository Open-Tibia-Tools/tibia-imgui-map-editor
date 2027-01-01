#pragma once
#include "Chunk.h"
#include "Core/Config.h"
#include "Core/FlatHashMap.h"
#include "House.h"
#include "MapEntityRegistry.h"
#include "MapFormatProfile.h"
#include "MapZoneFacade.h"
#include "Spatial/ChunkTileMask.h"
#include "SpawnOpaqueXml.h"
#include "Tile.h"
#include "Zones/IZoneStore.h"
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace MapEditor {
namespace Domain {

struct FloorSpawnSummary {
  int32_t max_finite_radius = 0;
};

/**
 * Spatial index for a single floor level using a 2-level flat superchunk page
 * table for standard coordinates [0..65535] (zero-hash O(1) lookup and
 * deterministic NW->SE region scan) plus a flat hash-map overflow for negative
 * or out-of-range coordinates.
 */
class ChunkedFloor {
public:
  // Covers chunk coordinates [0..2047] = world tiles [0..65535]
  static constexpr int32_t PAGE_BITS = 6;       // 64x64 superchunks
  static constexpr int32_t SUPERCHUNK_BITS = 5; // 32x32 chunks per superchunk
  static constexpr int32_t PAGE_DIM = 1 << PAGE_BITS;             // 64
  static constexpr int32_t SUPERCHUNK_DIM = 1 << SUPERCHUNK_BITS; // 32
  static constexpr int32_t FLAT_CHUNK_LIMIT = PAGE_DIM * SUPERCHUNK_DIM; // 2048

  struct Superchunk {
    std::array<std::unique_ptr<Chunk>, SUPERCHUNK_DIM * SUPERCHUNK_DIM> chunks;
    std::array<uint32_t, SUPERCHUNK_DIM> col_masks{};
    uint32_t row_mask = 0;
    uint16_t occupied_count = 0;
    uint64_t content_version = 1;
  };

  ChunkedFloor() = default;
  ~ChunkedFloor() = default;
  ChunkedFloor(const ChunkedFloor &) = delete;
  ChunkedFloor &operator=(const ChunkedFloor &) = delete;
  ChunkedFloor(ChunkedFloor &&other) noexcept;
  ChunkedFloor &operator=(ChunkedFloor &&other) noexcept;

  Tile *getTile(int32_t x, int32_t y) const;
  Tile *getOrCreateTile(int32_t x, int32_t y);
  void setTile(int32_t x, int32_t y, std::unique_ptr<Tile> tile);
  std::unique_ptr<Tile> removeTile(int32_t x, int32_t y);

  inline Chunk *getChunk(int32_t chunk_x, int32_t chunk_y) const {
    if ((static_cast<uint32_t>(chunk_x) | static_cast<uint32_t>(chunk_y)) <
        static_cast<uint32_t>(FLAT_CHUNK_LIMIT)) {
      if (!pages_) {
        return nullptr;
      }
      const size_t page_idx =
          (static_cast<size_t>(chunk_y >> SUPERCHUNK_BITS) << PAGE_BITS) |
          static_cast<size_t>(chunk_x >> SUPERCHUNK_BITS);
      const Superchunk *sc = (*pages_)[page_idx].get();
      if (!sc) {
        return nullptr;
      }
      const size_t local_idx =
          (static_cast<size_t>(chunk_y & (SUPERCHUNK_DIM - 1))
           << SUPERCHUNK_BITS) |
          static_cast<size_t>(chunk_x & (SUPERCHUNK_DIM - 1));
      return sc->chunks[local_idx].get();
    }
    if (!overflow_chunks_.empty()) {
      if (const auto *ptr = overflow_chunks_.find(chunkKey(chunk_x, chunk_y))) {
        return ptr->get();
      }
    }
    return nullptr;
  }

  Chunk *getOrCreateChunk(int32_t chunk_x, int32_t chunk_y);

  /**
   * Insert or merge a pre-built Chunk into this floor (used by parallel OTBM
   * loader). Transfers ownership directly when slot is empty; merges non-null
   * tiles if a chunk already exists at (chunk_x, chunk_y).
   */
  void insertOrMergeChunk(int32_t chunk_x, int32_t chunk_y,
                          std::unique_ptr<Chunk> chunk);

  void getChunksInRegion(int32_t min_x, int32_t min_y, int32_t max_x,
                         int32_t max_y, std::vector<Chunk *> &out_result) const;

  template <typename Func> void forEachTile(Func &&callback) const {
    forEachChunk([&](const Chunk *chunk) { chunk->forEachTile(callback); });
  }

  template <typename Func> void forEachChunk(Func &&callback) const {
    if (pages_) {
      for (const auto &sc : *pages_) {
        if (!sc || sc->occupied_count == 0)
          continue;
        uint32_t rm = sc->row_mask;
        while (rm != 0) {
          const int ry = std::countr_zero(rm);
          rm &= (rm - 1);
          uint32_t cm = sc->col_masks[ry];
          const size_t row_base = static_cast<size_t>(ry) << SUPERCHUNK_BITS;
          while (cm != 0) {
            const int rx = std::countr_zero(cm);
            cm &= (cm - 1);
            callback(sc->chunks[row_base | static_cast<size_t>(rx)].get());
          }
        }
      }
    }
    overflow_chunks_.forEach(
        [&](uint64_t, const std::unique_ptr<Chunk> &chunk) {
          callback(chunk.get());
        });
  }

  template <typename Func> void forEachChunkMutable(Func &&callback) {
    if (pages_) {
      for (auto &sc : *pages_) {
        if (!sc || sc->occupied_count == 0)
          continue;
        uint32_t rm = sc->row_mask;
        while (rm != 0) {
          const int ry = std::countr_zero(rm);
          rm &= (rm - 1);
          uint32_t cm = sc->col_masks[ry];
          const size_t row_base = static_cast<size_t>(ry) << SUPERCHUNK_BITS;
          while (cm != 0) {
            const int rx = std::countr_zero(cm);
            cm &= (cm - 1);
            callback(sc->chunks[row_base | static_cast<size_t>(rx)].get());
          }
        }
      }
    }
    overflow_chunks_.forEachMutable(
        [&](uint64_t, std::unique_ptr<Chunk> &chunk) {
          callback(chunk.get());
        });
  }

  template <typename Func> void forEachTileMutable(Func &&callback) {
    if (pages_) {
      for (auto &sc : *pages_) {
        if (!sc || sc->occupied_count == 0)
          continue;
        uint32_t rm = sc->row_mask;
        while (rm != 0) {
          const int ry = std::countr_zero(rm);
          rm &= (rm - 1);
          uint32_t cm = sc->col_masks[ry];
          const size_t row_base = static_cast<size_t>(ry) << SUPERCHUNK_BITS;
          while (cm != 0) {
            const int rx = std::countr_zero(cm);
            cm &= (cm - 1);
            sc->chunks[row_base | static_cast<size_t>(rx)]->forEachTileMutable(
                callback);
          }
        }
      }
    }
    overflow_chunks_.forEachMutable(
        [&](uint64_t, std::unique_ptr<Chunk> &chunk) {
          chunk->forEachTileMutable(callback);
        });
  }

  size_t getTileCount() const;
  void clear();
  void invalidateSpawnSummary() noexcept { spawn_summary_dirty_ = true; }
  [[nodiscard]] const FloorSpawnSummary &getSpawnSummary() const;
  [[nodiscard]] uint64_t getContentVersion() const noexcept {
    return content_version_;
  }
  [[nodiscard]] uint64_t getOverflowContentVersion() const noexcept {
    return overflow_content_version_;
  }
  [[nodiscard]] uint64_t getSuperchunkContentVersion(int32_t super_x,
                                                     int32_t super_y) const noexcept {
    if (!pages_ || super_x < 0 || super_x >= PAGE_DIM || super_y < 0 ||
        super_y >= PAGE_DIM) {
      return 0u;
    }
    const Superchunk *sc =
        (*pages_)[(static_cast<size_t>(super_y) << PAGE_BITS) |
                  static_cast<size_t>(super_x)]
            .get();
    return sc ? sc->content_version : 0u;
  }
  void notifyChunkCoordMutated(int32_t cx, int32_t cy) noexcept {
    ++content_version_;
    if ((static_cast<uint32_t>(cx) | static_cast<uint32_t>(cy)) <
        static_cast<uint32_t>(FLAT_CHUNK_LIMIT)) {
      if (pages_) {
        const size_t page_idx =
            (static_cast<size_t>(cy >> SUPERCHUNK_BITS) << PAGE_BITS) |
            static_cast<size_t>(cx >> SUPERCHUNK_BITS);
        if (Superchunk *sc = (*pages_)[page_idx].get()) {
          sc->content_version = next_superchunk_version_++;
        }
      }
    } else {
      ++overflow_content_version_;
    }
  }
  void notifyChunkMutated(int32_t world_x, int32_t world_y) noexcept {
    notifyChunkCoordMutated(world_x >> 5, world_y >> 5);
  }

private:
  static uint64_t chunkKey(int32_t chunk_x, int32_t chunk_y) {
    return (static_cast<uint64_t>(static_cast<uint32_t>(chunk_x)) << 32) |
           static_cast<uint64_t>(static_cast<uint32_t>(chunk_y));
  }

  void rebindChunkParents() noexcept;

  static void worldToChunk(int32_t world_x, int32_t world_y, int32_t &chunk_x,
                           int32_t &chunk_y, int &local_x, int &local_y) {
    chunk_x = world_x >> 5;
    chunk_y = world_y >> 5;
    local_x = world_x & 0x1F;
    local_y = world_y & 0x1F;
  }

  std::unique_ptr<std::array<std::unique_ptr<Superchunk>, PAGE_DIM * PAGE_DIM>>
      pages_;
  Core::FlatHashMap<uint64_t, std::unique_ptr<Chunk>> overflow_chunks_;
  uint64_t content_version_ = 1;
  uint64_t overflow_content_version_ = 1;
  uint64_t next_superchunk_version_ = 2;
  mutable FloorSpawnSummary spawn_summary_;
  mutable bool spawn_summary_dirty_ = false;
};

/**
 * Chunked map with spatial indexing for all 16 floor levels.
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

  // ========== Chunk Access (for rendering & fast bulk load) ==========

  void getVisibleChunks(int32_t min_x, int32_t min_y, int32_t max_x,
                        int32_t max_y, int16_t floor,
                        std::vector<Chunk *> &out_result) const;

  Chunk *getChunk(int32_t chunk_x, int32_t chunk_y, int16_t z);
  const Chunk *getChunk(int32_t chunk_x, int32_t chunk_y, int16_t z) const;
  [[nodiscard]] std::vector<ChunkCoord> collectNonEmptyChunkCoords() const;
  [[nodiscard]] const FloorSpawnSummary &getFloorSpawnSummary(int16_t floor) const;

  void insertOrMergeChunk(int32_t chunk_x, int32_t chunk_y, int16_t z,
                          std::unique_ptr<Chunk> chunk);
  void insertPreStampedChunk(int32_t chunk_x, int32_t chunk_y, int16_t z,
                             std::unique_ptr<Chunk> chunk);
  void advanceTileEpochFloor(uint32_t min_next_epoch) noexcept {
    if (min_next_epoch > next_tile_epoch_) {
      next_tile_epoch_ = min_next_epoch;
    }
  }

  // ========== Iteration ==========

  template <typename Func> void forEachTile(Func &&callback) const {
    for (const auto &floor : floors_) {
      floor.forEachTile(callback);
    }
  }

  template <typename Func> void forEachChunk(Func &&callback) const {
    for (int16_t z = FLOOR_MIN; z <= FLOOR_MAX; ++z) {
      floors_[z].forEachChunk([&](const Chunk *chunk) { callback(chunk, z); });
    }
  }

  template <typename Func> void forEachChunkMutable(Func &&callback) {
    for (int16_t z = FLOOR_MIN; z <= FLOOR_MAX; ++z) {
      floors_[z].forEachChunkMutable(
          [&](Chunk *chunk) { callback(chunk, z); });
    }
  }

  template <typename Func> void forEachTileMutable(Func &&callback) {
    for (auto &floor : floors_) {
      floor.forEachTileMutable(callback);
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
  std::unique_ptr<ChunkedMap> clone() const;

  // ========== Metadata ==========

  void setSize(uint16_t width, uint16_t height);
  void setDescription(const std::string &description);
  void addDescription(const std::string &description);
  void setDescriptions(std::vector<std::string> descriptions);
  void setFilename(const std::string &filename);
  void setName(const std::string &name);
  void setSpawnFile(const std::string &file) { spawn_file_ = file; }
  void setMonsterFile(const std::string &file) { monster_file_ = file; }
  void setNpcFile(const std::string &file) { npc_file_ = file; }
  void setHouseFile(const std::string &file) { house_file_ = file; }
  void setZoneFile(const std::string &file) { zone_file_ = file; }
  void setWaypointFile(const std::string &file) { waypoint_file_ = file; }

  uint16_t getWidth() const { return width_; }
  uint16_t getHeight() const { return height_; }
  const std::string &getDescription() const;
  const std::vector<std::string> &getDescriptions() const {
    return descriptions_;
  }
  const std::string &getFilename() const { return filename_; }
  const std::string &getName() const { return name_; }
  const std::string &getSpawnFile() const { return spawn_file_; }
  const std::string &getMonsterFile() const { return monster_file_; }
  const std::string &getNpcFile() const { return npc_file_; }
  const std::string &getHouseFile() const { return house_file_; }
  const std::string &getZoneFile() const { return zone_file_; }
  const std::string &getWaypointFile() const { return waypoint_file_; }
  [[nodiscard]] bool isCompressed() const noexcept {
    return format_profile_.compress_gzip;
  }

  [[nodiscard]] const OpaqueSpawnXmlStore &getOpaqueSpawnXml() const noexcept {
    return entities_.getOpaqueSpawnXml();
  }
  [[nodiscard]] OpaqueSpawnXmlStore &mutableOpaqueSpawnXml() noexcept {
    return entities_.mutableOpaqueSpawnXml();
  }

  [[nodiscard]] uint64_t getInstanceId() const noexcept {
    return instance_id_;
  }
  [[nodiscard]] uint64_t getFloorContentVersion(int16_t floor) const noexcept {
    return (floor < FLOOR_MIN || floor > FLOOR_MAX)
               ? 0u
               : floors_[floor].getContentVersion();
  }
  [[nodiscard]] uint64_t
  getFloorOverflowContentVersion(int16_t floor) const noexcept {
    return (floor < FLOOR_MIN || floor > FLOOR_MAX)
               ? 0u
               : floors_[floor].getOverflowContentVersion();
  }
  [[nodiscard]] uint64_t getSuperchunkContentVersion(int32_t super_x,
                                                     int32_t super_y,
                                                     int16_t floor) const noexcept {
    return (floor < FLOOR_MIN || floor > FLOOR_MAX)
               ? 0u
               : floors_[floor].getSuperchunkContentVersion(super_x, super_y);
  }

  // ========== Format Profile & Pluggable Zones ==========
  using ZoneStoreFactory = MapZoneFacade::ZoneStoreFactory;

  [[nodiscard]] const MapFormatProfile &getFormatProfile() const noexcept {
    return format_profile_;
  }
  void setFormatProfile(const MapFormatProfile &profile) {
    format_profile_ = profile;
    version_.otbm_version = toRawOtbmVersion(profile.otbm_version);
    markChanged();
  }
  [[nodiscard]] IZoneStore *getZoneStore() noexcept { return zones_.getStore(); }
  [[nodiscard]] const IZoneStore *getZoneStore() const noexcept {
    return zones_.getStore();
  }
  void setZoneStore(std::unique_ptr<IZoneStore> store);
  void ensureZoneStoreForProfile(const ZoneStoreFactory &factory = {});
  [[nodiscard]] CanaryZoneStore *getCanaryZoneStore() noexcept;
  [[nodiscard]] const CanaryZoneStore *getCanaryZoneStore() const noexcept;
  [[nodiscard]] TfsZoneStore *getTfsZoneStore() noexcept;
  [[nodiscard]] const TfsZoneStore *getTfsZoneStore() const noexcept;

  // Canary zone convenience forwarding helpers (backed by CanaryZoneStore)
  void addZone(uint16_t id, const std::string &name);
  void removeZone(uint16_t id);
  [[nodiscard]] std::string getZoneName(uint16_t id) const;
  [[nodiscard]] const std::unordered_map<uint16_t, std::string> &
  getZones() const;

  // ========== Creation ==========

  void createNew(uint16_t width, uint16_t height, uint32_t client_version);
  void createNew(uint16_t width, uint16_t height, uint32_t client_version,
                 uint32_t otbm_version, uint32_t items_major,
                 uint32_t items_minor, const std::string &description = "");

  // ========== Towns & Waypoints ==========

  using Town = MapEntityRegistry::Town;
  using Waypoint = MapEntityRegistry::Waypoint;

  void addTown(uint32_t id, const std::string &name,
               const Position &temple_pos);
  void addWaypoint(const std::string &name, const Position &pos);
  bool upsertWaypoint(const std::string &name, const Position &pos);
  bool removeWaypointAt(const Position &pos);
  bool removeWaypointByName(const std::string &name);

  void removeTown(uint32_t id);
  void updateTown(uint32_t id, const std::string &name, const Position &temple);
  bool changeTownId(uint32_t old_id, uint32_t new_id, bool update_houses);
  void detachHousesFromTown(uint32_t town_id);
  [[nodiscard]] size_t countHousesForTown(uint32_t town_id) const;
  [[nodiscard]] std::vector<uint32_t> getHouseIdsForTown(uint32_t town_id) const;
  bool renameWaypoint(const std::string &old_name, const std::string &new_name);
  Town *getTown(uint32_t id);
  const Town *getTown(uint32_t id) const;
  uint32_t getNextTownId() const;

  // ========== Houses ==========
  void addHouse(std::unique_ptr<House> house);
  bool removeHouse(uint32_t id);
  bool cleanAndRemoveHouse(uint32_t id);
  bool changeHouseId(uint32_t old_id, uint32_t new_id);
  [[nodiscard]] uint32_t allocateHouseId() const;
  [[nodiscard]] std::vector<Position> collectHouseTilePositions(uint32_t house_id) const;
  House *getHouse(uint32_t id);
  [[nodiscard]] const House *getHouse(uint32_t id) const;
  bool addHouseTile(uint32_t house_id, const Position &pos);
  bool removeHouseTile(uint32_t house_id, const Position &pos);
  const std::unordered_map<uint32_t, std::unique_ptr<House>> &
  getHouses() const {
    return entities_.getHouses();
  }

  // ========== Version Info ==========
  struct MapVersion {
    uint32_t otbm_version = 0;
    uint32_t client_version = 0;
    uint32_t items_major_version = 0;
    uint32_t items_minor_version = 0;
  };

  const MapVersion &getVersion() const { return version_; }
  void setVersion(const MapVersion &v) {
    version_ = v;
    format_profile_.otbm_version = otbmVersionFromRaw(v.otbm_version);
    markChanged();
  }

  // ========== Modification Tracking ==========
  bool hasChanges() const { return has_changes_; }
  void markChanged() {
    has_changes_ = true;
    revision_++;
  }
  uint32_t getRevision() const { return revision_; }

  const std::vector<Town> &getTowns() const { return entities_.getTowns(); }
  const std::vector<Waypoint> &getWaypoints() const {
    return entities_.getWaypoints();
  }
  Waypoint *getWaypointAtMutable(const Position &pos) {
    return entities_.getWaypointAtMutable(pos);
  }

  const Waypoint *getWaypointAt(const Position &pos) const {
    return entities_.getWaypointAt(pos);
  }

  const Waypoint *getWaypointByName(const std::string &name) const;

private:
  [[nodiscard]] static uint64_t allocateInstanceId() noexcept;
  [[nodiscard]] uint32_t allocateTileEpoch() noexcept {
    if (next_tile_epoch_ == 0) {
      next_tile_epoch_ = 1;
    }
    return next_tile_epoch_++;
  }

  uint64_t instance_id_ = allocateInstanceId();
  std::array<ChunkedFloor, FLOOR_COUNT> floors_;
  uint32_t next_tile_epoch_ = 1;

  uint16_t width_ = 0;
  uint16_t height_ = 0;
  std::vector<std::string> descriptions_;
  std::string filename_;
  std::string name_;
  std::string spawn_file_;
  std::string monster_file_;
  std::string npc_file_;
  std::string house_file_;
  std::string zone_file_;
  std::string waypoint_file_;
  uint32_t client_version_ = 0;

  MapFormatProfile format_profile_;
  MapZoneFacade zones_;
  MapEntityRegistry entities_;

  MapVersion version_;
  bool has_changes_ = false;
  uint32_t revision_ = 0;
};

} // namespace Domain
} // namespace MapEditor
