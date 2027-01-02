#pragma once

#include "Domain/Position.h"
#include <cstddef>
#include <cstdint>
#include <set>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace MapEditor::Domain {

struct ZoneColor {
  uint8_t r = 250;
  uint8_t g = 100;
  uint8_t b = 100;
};

struct TileZoneChange {
  Position pos;
  std::vector<uint16_t> before;
  std::vector<uint16_t> after;

  [[nodiscard]] bool changed() const noexcept { return before != after; }
  [[nodiscard]] size_t memsize() const noexcept {
    return sizeof(*this) +
           (before.capacity() + after.capacity()) * sizeof(uint16_t);
  }
};

struct CachedZoneCluster {
  Position anchor;
  Position min_pos;
  Position max_pos;
  size_t tile_count = 0;
};

using RelativeZoneEntry = std::pair<Position, std::vector<uint16_t>>;

class TileZoneStoreBase {
public:
  bool addZoneId(const Position &pos, uint16_t zone_id);
  bool removeZoneId(const Position &pos, uint16_t zone_id);
  bool setZoneIds(const Position &pos, std::span<const uint16_t> zone_ids);
  bool clearTile(const Position &pos);
  void clearPositions(std::span<const Position> positions);
  size_t removeZoneFromAllTiles(uint16_t zone_id);

  [[nodiscard]] bool hasZoneId(const Position &pos,
                               uint16_t zone_id) const noexcept;
  [[nodiscard]] bool hasDataAt(const Position &pos) const noexcept;
  [[nodiscard]] const std::vector<uint16_t> &
  getZoneIds(const Position &pos) const noexcept;
  [[nodiscard]] const std::set<Position> &
  getPositionsForZone(uint16_t zone_id) const noexcept;
  [[nodiscard]] size_t getTileCount(uint16_t zone_id) const noexcept;
  [[nodiscard]] std::vector<uint16_t> getUsedZoneIds() const;
  [[nodiscard]] bool empty() const noexcept { return pos_to_zones_.empty(); }
  [[nodiscard]] size_t tileCount() const noexcept {
    return pos_to_zones_.size();
  }
  [[nodiscard]] uint64_t getMutationEpoch() const noexcept {
    return mutation_epoch_;
  }
  void clear();

  [[nodiscard]] const std::vector<CachedZoneCluster> &
  getClustersForZone(uint16_t zone_id) const;
  [[nodiscard]] uint16_t getFloorsMaskForZone(uint16_t zone_id) const;

  [[nodiscard]] const std::unordered_map<Position, std::vector<uint16_t>> &
  allTileZones() const noexcept {
    return pos_to_zones_;
  }

  [[nodiscard]] std::vector<RelativeZoneEntry>
  extractRelative(std::span<const Position> positions,
                  const Position &origin) const;
  bool applyRelative(std::span<const RelativeZoneEntry> entries,
                     const Position &target_origin, bool replace_existing,
                     int32_t max_x = 65535, int32_t max_y = 65535,
                     size_t *out_mutated_tiles = nullptr);

  void collectVisibleTiles(
      int32_t min_x, int32_t min_y, int32_t max_x, int32_t max_y, int16_t floor,
      std::vector<std::pair<Position, const std::vector<uint16_t> *>> &out)
      const;

  // Redux-parity Golden-Ratio HSV 1024-entry LUT (zone_id 0 -> neutral gray).
  [[nodiscard]] static ZoneColor colorForId(uint16_t zone_id) noexcept;

private:
  struct ZoneClusterCacheEntry {
    bool dirty = true;
    uint16_t floors_mask = 0;
    std::vector<CachedZoneCluster> clusters;
  };

  void erasePositionFromZone(uint16_t zone_id, const Position &pos);
  void markZoneDirty(uint16_t zone_id) noexcept;
  void rebuildClusterCache(uint16_t zone_id) const;
  [[nodiscard]] const ZoneClusterCacheEntry *
  ensureClusterCache(uint16_t zone_id) const;

  std::unordered_map<Position, std::vector<uint16_t>> pos_to_zones_;
  std::unordered_map<uint16_t, std::set<Position>> zone_to_positions_;
  mutable std::unordered_map<uint16_t, ZoneClusterCacheEntry> cluster_cache_;
  uint64_t mutation_epoch_ = 1u;
};

} // namespace MapEditor::Domain
