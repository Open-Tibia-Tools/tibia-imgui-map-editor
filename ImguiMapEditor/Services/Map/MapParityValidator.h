#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/FluidColorMap.h"
#include "Domain/FormatRules.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Position.h"
#include "Services/Map/MapParityTypes.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace MapEditor::Domain {
class Chunk;
class ItemDefinitionStore;
namespace History {
class HistoryManager;
} // namespace History
} // namespace MapEditor::Domain

namespace MapEditor::Services {

class ClientDataService; // Wave 6 merge hook: remove after w6d merge

/**
 * Incremental server-format parity validator for ChunkedMap.
 *
 * Maintains a per-chunk cache (`ChunkParitySummary`) keyed by
 * (ChunkKey, chunk.getContentVersion(), format_rules_hash, catalog_epoch)
 * and ABA-safe map instance ID so rescanning unchanged chunks completes in
 * < 1 ms without rebuilding overlay indices on cache hits.
 */
class MapParityValidator {
public:
  MapParityValidator() = default;
  ~MapParityValidator() = default;

  MapParityValidator(const MapParityValidator &) = delete;
  MapParityValidator &operator=(const MapParityValidator &) = delete;
  MapParityValidator(MapParityValidator &&) noexcept = default;
  MapParityValidator &operator=(MapParityValidator &&) noexcept = default;

  // ========== Incremental Map Scanning ==========

  const ParityScanReport &scan(
      const Domain::ChunkedMap &map,
      const Domain::ItemDefinitionStore *catalog,
      uint64_t catalog_epoch,
      const Domain::ClientVersion *client = nullptr);

  const ParityScanReport &scanWithRules(
      const Domain::ChunkedMap &map,
      const Domain::EffectiveFormatRules &rules,
      const Domain::ItemDefinitionStore *catalog,
      uint64_t catalog_epoch);

  [[nodiscard]] const ParityScanReport &getLastReport() const noexcept {
    return last_report_;
  }

  // ========== Cached Overlay & Tile Queries (O(1), Zero Alloc) ==========

  [[nodiscard]] uint64_t getCachedMapInstanceId() const noexcept {
    return cached_map_instance_id_;
  }

  // Wave 6 merge hook: remove after w6d merge (use getCachedMapInstanceId())
  struct CachedMapIdCompat {
    uint64_t id = 0;
    [[nodiscard]] bool operator==(const Domain::ChunkedMap *map) const noexcept {
      return id == (map ? map->getInstanceId() : 0u);
    }
    [[nodiscard]] bool operator!=(const Domain::ChunkedMap *map) const noexcept {
      return !(*this == map);
    }
  };
  [[nodiscard]] CachedMapIdCompat getCachedMap() const noexcept {
    return CachedMapIdCompat{cached_map_instance_id_};
  }

  [[nodiscard]] size_t getCachedChunkCount() const noexcept {
    return chunk_cache_.size();
  }

  [[nodiscard]] uint64_t getOverlayRebuildCount() const noexcept {
    return overlay_rebuild_count_;
  }

  [[nodiscard]] bool hasTileMarkers() const noexcept {
    return !tile_worst_severity_.empty();
  }

  [[nodiscard]] size_t getFloorMarkerCount(int16_t floor) const noexcept;

  [[nodiscard]] std::optional<ParitySeverity>
  getTileWorstSeverity(const Domain::Position &pos) const noexcept;

  [[nodiscard]] std::span<const TileParityMarker>
  getChunkTileMarkers(int32_t cx, int32_t cy, int16_t floor) const noexcept;

  [[nodiscard]] std::span<const TileParityMarker>
  getGlobalFloorMarkers(int16_t floor) const noexcept;

  void clearCache() noexcept;

  // ========== Undoable 1-Click Fixes (delegates to MapParityFixer) ==========

  ParityFixResult fixIssue(
      Domain::ChunkedMap &map,
      const Domain::ItemDefinitionStore *catalog,
      const Domain::EffectiveFormatRules &rules,
      const ParityIssue &issue,
      Domain::History::HistoryManager *history = nullptr) const;

  ParityFixResult fixAllSafe(
      Domain::ChunkedMap &map,
      const Domain::ItemDefinitionStore *catalog,
      const Domain::EffectiveFormatRules &rules,
      std::span<const ParityIssue> issues,
      Domain::History::HistoryManager *history = nullptr) const;

  ParityFixResult fixAllSafe(
      Domain::ChunkedMap &map,
      const Domain::ItemDefinitionStore *catalog,
      uint64_t catalog_epoch,
      const Domain::ClientVersion *client = nullptr,
      Domain::History::HistoryManager *history = nullptr);

  static ParityFixResult remapFluidSubtypes(
      Domain::ChunkedMap &map,
      const Domain::ItemDefinitionStore *catalog,
      Domain::FluidMapping from_mapping,
      Domain::FluidMapping to_mapping,
      Domain::History::HistoryManager *history = nullptr);

  // Wave 6 merge hook: remove after w6d merge
  static ParityFixResult remapFluidSubtypes(
      Domain::ChunkedMap &map,
      const ClientDataService *client_data,
      Domain::FluidMapping from_mapping,
      Domain::FluidMapping to_mapping,
      Domain::History::HistoryManager *history = nullptr);

  // ========== Pre-flight Format Change Analyzer ==========

  [[nodiscard]] static FormatChangeAnalysis analyzeFormatChange(
      const Domain::ChunkedMap &map,
      const Domain::ItemDefinitionStore *catalog,
      const Domain::MapFormatProfile &current_profile,
      const Domain::MapFormatProfile &proposed_profile,
      const Domain::ClientVersion *client_version = nullptr,
      const Domain::MapFormatProfile *workspace_intent = nullptr,
      uint32_t proposed_items_major = 0,
      uint32_t proposed_items_minor = 0);

  // Wave 6 merge hook: remove after w6d merge
  [[nodiscard]] static FormatChangeAnalysis analyzeFormatChange(
      const Domain::ChunkedMap &map,
      const ClientDataService *client_data,
      const Domain::MapFormatProfile &current_profile,
      const Domain::MapFormatProfile &proposed_profile,
      const Domain::ClientVersion *client_version = nullptr,
      const Domain::MapFormatProfile *workspace_intent = nullptr,
      uint32_t proposed_items_major = 0,
      uint32_t proposed_items_minor = 0);

  [[nodiscard]] static uint64_t computeFormatRulesHash(
      const Domain::MapFormatProfile &profile,
      const Domain::EffectiveFormatRules &rules,
      bool catalog_available) noexcept;

private:
  struct ChunkKey {
    int32_t cx = 0;
    int32_t cy = 0;
    int16_t floor = 0;
    bool operator==(const ChunkKey &) const noexcept = default;
  };

  struct ChunkKeyHash {
    size_t operator()(const ChunkKey &k) const noexcept {
      uint64_t h = 14695981039346656037ULL;
      constexpr uint64_t kPrime = 1099511628211ULL;
      h ^= static_cast<uint64_t>(static_cast<uint32_t>(k.cx));
      h *= kPrime;
      h ^= static_cast<uint64_t>(static_cast<uint32_t>(k.cy));
      h *= kPrime;
      h ^= static_cast<uint64_t>(static_cast<uint16_t>(k.floor));
      h *= kPrime;
      return static_cast<size_t>(h);
    }
  };

  struct ChunkParitySummary {
    uint32_t content_version = 0;
    uint64_t format_rules_hash = 0;
    uint64_t catalog_epoch = 0;
    uint64_t last_seen_scan_gen = 0;

    std::vector<ParityIssue> issues;
    std::vector<TileParityMarker> tile_markers;
    std::vector<uint32_t> live_house_ids;
    std::vector<Domain::Position> spawn_positions;
  };

  static void scanChunk(
      const Domain::Chunk &chunk,
      int16_t floor,
      const Domain::MapFormatProfile &profile,
      const Domain::EffectiveFormatRules &rules,
      const Domain::ItemDefinitionStore *catalog,
      bool catalog_available,
      ChunkParitySummary &out);

  void appendGlobalAndEntityIssues(
      const Domain::ChunkedMap &map,
      const Domain::MapFormatProfile &profile,
      const Domain::EffectiveFormatRules &rules,
      std::vector<ParityIssue> &out_issues) const;

  void rebuildOverlayIndices();

  uint64_t cached_map_instance_id_ = 0;
  uint64_t cached_format_rules_hash_ = 0;
  uint64_t cached_catalog_epoch_ = 0;
  uint64_t cached_global_overlay_hash_ = 0;
  uint64_t scan_generation_ = 0;
  uint64_t overlay_rebuild_count_ = 0;

  std::unordered_map<ChunkKey, ChunkParitySummary, ChunkKeyHash> chunk_cache_;
  std::unordered_map<Domain::Position, ParitySeverity> tile_worst_severity_;
  std::array<std::vector<TileParityMarker>, Domain::ChunkedMap::FLOOR_COUNT>
      global_floor_markers_{};
  std::array<size_t, Domain::ChunkedMap::FLOOR_COUNT> floor_marker_counts_{};

  ParityScanReport last_report_;
};

} // namespace MapEditor::Services
