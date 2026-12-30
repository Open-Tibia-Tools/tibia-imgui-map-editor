#pragma once

#include "Domain/CreatureType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Position.h"
#include <cstddef>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
}
namespace IO {
class ZoneCodecRegistry;
}

namespace Services {

class ClientDataService;

struct PendingMissingCreature {
  std::string name;
  bool is_npc = false;
};

struct SidecarLoadSummary {
  bool cancelled = false;
  int loaded_creatures = 0;
  std::vector<PendingMissingCreature> missing_creatures;
  std::vector<Domain::CreatureType> map_local_creatures;

  [[nodiscard]] bool hasPendingCatalogWork() const noexcept {
    return !missing_creatures.empty() || !map_local_creatures.empty();
  }
};

struct SidecarLoadOptions {
  const IO::ZoneCodecRegistry *zone_codecs = nullptr;
  const ClientDataService *client_data = nullptr;
  bool scan_map_local_creatures = false;
  std::function<bool()> is_cancelled;
};

struct SidecarCreatureCommitResult {
  bool catalog_mutated = false;
  size_t map_local_upserted = 0;
  size_t missing_synthesized = 0;
};

/**
 * Worker-safe OTBM sidecar XML loader (spawns/monsters/npcs, houses, zones,
 * waypoints, and map-local creature definitions).
 *
 * Strictly accepts `const ClientDataService*` during `loadAll(...)` so worker
 * threads NEVER mutate shared client catalogs. Missing creature synthesis and
 * map-local creature commits run exclusively on the main thread via
 * `applySidecarCreatureCommit(...)`.
 */
class MapSidecarLoader {
public:
  MapSidecarLoader() = delete;

  [[nodiscard]] static SidecarLoadSummary
  loadAll(const std::filesystem::path &otbm_path,
          Domain::ChunkedMap &map,
          const SidecarLoadOptions &options,
          std::vector<std::string> &warnings);

  /// Main-thread commit: upserts staged map-local creatures, synthesizes
  /// missing creature placeholders in `client_data`, and stamps DAT-validated
  /// outfits onto `map`.
  static SidecarCreatureCommitResult
  applySidecarCreatureCommit(Domain::ChunkedMap &map,
                             ClientDataService &client_data,
                             const SidecarLoadSummary &summary);

  /// Main-thread commit for map import: only registers map-local/missing
  /// creature definitions that were actually merged into
  /// `merged_creature_positions` and do NOT already exist in `client_data`,
  /// and stamps outfits exclusively on `merged_creature_positions`.
  static SidecarCreatureCommitResult applyImportedCreatureCommit(
      Domain::ChunkedMap &target_map,
      ClientDataService &client_data,
      const SidecarLoadSummary &summary,
      std::span<const Domain::Position> merged_creature_positions);
};

} // namespace Services
} // namespace MapEditor
