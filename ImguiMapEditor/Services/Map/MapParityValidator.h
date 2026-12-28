#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/FluidColorMap.h"
#include "Domain/FormatRules.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Position.h"
#include "Services/Map/MapParityTypes.h"
#include <cstddef>
#include <cstdint>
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

/**
 * Incremental server-format parity diagnostics scanner for ChunkedMap.
 *
 * Maintains a per-chunk cache (`ChunkParitySummary`) keyed by
 * (ChunkKey, chunk.getContentVersion(), format_rules_hash, catalog_epoch)
 * and ABA-safe map instance ID so rescanning unchanged chunks completes in
 * < 1 ms. Runs only when explicitly invoked via Map -> Map Diagnostics...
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

  // ========== Cache State ==========

  [[nodiscard]] uint64_t getCachedMapInstanceId() const noexcept {
    return cached_map_instance_id_;
  }

  [[nodiscard]] size_t getCachedChunkCount() const noexcept {
    return chunk_cache_.size();
  }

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

  uint64_t cached_map_instance_id_ = 0;
  uint64_t cached_format_rules_hash_ = 0;
  uint64_t cached_catalog_epoch_ = 0;
  uint64_t scan_generation_ = 0;
  uint64_t next_report_revision_ = 1;

  std::unordered_map<ChunkKey, ChunkParitySummary, ChunkKeyHash> chunk_cache_;

  ParityScanReport last_report_;
};

} // namespace MapEditor::Services
