#pragma once

#include "Core/FlatHashMap.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/FluidColorMap.h"
#include "Domain/FormatRules.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Position.h"
#include "Domain/Spatial/ChunkTileMask.h"
#include "Services/Map/MapParityTypes.h"
#include <chrono>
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

struct ParityScanProgress {
  size_t chunks_scanned = 0;
  size_t chunks_total = 0;
  size_t issues_found = 0;
  bool active = false;

  [[nodiscard]] float fraction() const noexcept {
    if (chunks_total == 0u) {
      return active ? 0.0f : 1.0f;
    }
    return static_cast<float>(chunks_scanned) /
           static_cast<float>(chunks_total);
  }
};

/**
 * Incremental server-format parity diagnostics scanner for ChunkedMap.
 *
 * Maintains a per-chunk cache (`ChunkParitySummary`) keyed by
 * (ChunkKey, chunk.getContentVersion(), format_rules_hash, catalog_epoch)
 * and ABA-safe map instance ID so rescanning unchanged chunks completes in
 * < 1 ms. Supports both synchronous `scan()` and non-blocking chunk-sliced
 * `startScan()` / `step(budget)` execution.
 */
class MapParityValidator {
public:
  static constexpr std::chrono::milliseconds kDefaultStepBudget{12};

  MapParityValidator() = default;
  ~MapParityValidator() = default;

  MapParityValidator(const MapParityValidator &) = delete;
  MapParityValidator &operator=(const MapParityValidator &) = delete;
  MapParityValidator(MapParityValidator &&) noexcept = default;
  MapParityValidator &operator=(MapParityValidator &&) noexcept = default;

  // ========== Synchronous Map Scanning ==========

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

  // ========== Time-Sliced Incremental Map Scanning ==========

  void startScan(const Domain::ChunkedMap &map,
                 const Domain::ItemDefinitionStore *catalog,
                 uint64_t catalog_epoch,
                 const Domain::ClientVersion *client = nullptr);

  void startScanWithRules(const Domain::ChunkedMap &map,
                          const Domain::EffectiveFormatRules &rules,
                          const Domain::ItemDefinitionStore *catalog,
                          uint64_t catalog_epoch);

  /**
   * Advances an active scan up to `budget` (default 12 ms).
   * When `budget <= 0`, processes exactly 1 chunk (deterministic test mode).
   * Returns true once the scan finishes (or if no scan is active).
   */
  [[nodiscard]] bool
  step(std::chrono::steady_clock::duration budget = kDefaultStepBudget);

  void cancelScan() noexcept;

  [[nodiscard]] bool isScanning() const noexcept {
    return active_scan_.active;
  }
  [[nodiscard]] ParityScanProgress getScanProgress() const noexcept;

  [[nodiscard]] const ParityScanReport &getLastReport() const noexcept {
    return last_report_;
  }

  // ========== Cache State ==========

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
  struct ChunkParitySummary {
    uint32_t content_version = 0;
    uint64_t format_rules_hash = 0;
    uint64_t catalog_epoch = 0;
    uint64_t last_seen_scan_gen = 0;

    std::vector<ParityIssue> issues;
    std::vector<uint32_t> live_house_ids;
    std::vector<Domain::Position> spawn_positions;
  };

  struct ActiveScanState {
    bool active = false;
    const Domain::ChunkedMap *map = nullptr;
    const Domain::ItemDefinitionStore *catalog = nullptr;
    bool catalog_available = false;
    Domain::MapFormatProfile profile{};
    Domain::EffectiveFormatRules rules{};
    uint64_t rules_hash = 0;
    uint64_t catalog_epoch = 0;
    uint64_t scan_gen = 0;
    std::chrono::steady_clock::time_point start_clock{};
    std::vector<Domain::ChunkCoord> chunks;
    size_t cursor = 0;
    ParityScanStats stats{};
    size_t issues_found_so_far = 0;
  };

  static void scanChunk(
      const Domain::Chunk &chunk,
      int16_t floor,
      const Domain::MapFormatProfile &profile,
      const Domain::EffectiveFormatRules &rules,
      const Domain::ItemDefinitionStore *catalog,
      bool catalog_available,
      ChunkParitySummary &out);

  size_t scanOrReuseChunk(const Domain::Chunk &chunk, int16_t z,
                          const Domain::MapFormatProfile &profile,
                          const Domain::EffectiveFormatRules &rules,
                          const Domain::ItemDefinitionStore *catalog,
                          bool catalog_available, uint64_t rules_hash,
                          uint64_t catalog_epoch, uint64_t gen,
                          ParityScanStats &stats);

  void finalizeScanReport(const Domain::ChunkedMap &map,
                          const Domain::MapFormatProfile &profile,
                          const Domain::EffectiveFormatRules &rules,
                          uint64_t gen, ParityScanStats stats,
                          std::chrono::steady_clock::time_point start_clock);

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

  std::unordered_map<uint64_t, ChunkParitySummary, Core::SplitMix64Hash>
      chunk_cache_;
  ActiveScanState active_scan_{};

  ParityScanReport last_report_;
};

} // namespace MapEditor::Services
