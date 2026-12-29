#pragma once

#include "Core/FlatHashMap.h"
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

  std::unordered_map<uint64_t, ChunkParitySummary, Core::SplitMix64Hash>
      chunk_cache_;

  ParityScanReport last_report_;
};

} // namespace MapEditor::Services
