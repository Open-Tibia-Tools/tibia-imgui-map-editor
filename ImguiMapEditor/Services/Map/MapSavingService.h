#pragma once

#include "Domain/FormatRules.h"
#include "Domain/OtbmDataTypes.h"
#include "IO/Otbm/OtbmWriter.h"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace MapEditor {
namespace Domain {
class ChunkedMap;
class ClientVersion;
}
namespace IO {
class IZoneCodec;
class ZoneCodecRegistry;
}
} // namespace MapEditor

namespace MapEditor::Services {

class ClientDataService;

/**
 * Progress callback for map saving
 */
using SaveProgressCallback =
    std::function<void(int percent, const std::string &status)>;

/**
 * Pure planned sidecar filenames and target paths derived strictly from the
 * logical OTBM output path (never from atomic staged .tmp.<pid> filenames).
 */
struct PlannedSidecars {
  std::string house_file;
  std::string spawn_file;
  std::string monster_file;
  std::string npc_file;
  std::string zone_file;
  std::string waypoint_file;

  std::filesystem::path house_path;
  std::filesystem::path spawn_path;
  std::filesystem::path monster_path;
  std::filesystem::path npc_path;
  std::filesystem::path zone_path;
  std::filesystem::path waypoint_path;

  bool write_houses = false;
  bool write_unified_spawns = false;
  bool write_split_spawns = false;
  bool write_zones = false;
  bool write_waypoints = false;
  bool split_spawns = false;
  const IO::IZoneCodec *active_zone_codec = nullptr;
  std::vector<std::string> warnings;
};

/**
 * Client-aligned OTBM header version resolved for saving or post-load sync.
 */
struct ResolvedMapHeaderVersion {
  Domain::OtbmVersion otbm_version = Domain::OtbmVersion::V3;
  uint32_t items_major = 0;
  uint32_t items_minor = 0;
  uint32_t client_version = 0;
  bool changed = false;
};

/**
 * Designated-initializer options controlling map saving, timestamped backups,
 * progress reporting, and cancellation.
 */
struct MapSaveOptions {
  const Domain::ClientVersion *client_version = nullptr;
  bool derive_fresh_sidecar_names = false;
  // Controls optional empty zone sidecars only; house and spawn sidecars are
  // always emitted when enabled.
  bool emit_empty_sidecars = false;
  bool always_make_backup = false;
  bool is_save_as = false;
  std::optional<Domain::MapFormatProfile> target_profile;
  std::optional<Domain::OtbmWriteTarget> waypoint_target;
  std::function<bool()> is_cancelled;
  SaveProgressCallback progress;
};

/**
 * Result of map saving operation
 */
struct MapSaveResult {
  bool success = false;
  bool cancelled = false;
  std::string error;
  std::vector<std::string> warnings;

  size_t tiles_saved = 0;
  size_t items_saved = 0;
  size_t items_converted = 0;
  size_t items_skipped = 0;
  size_t omitted_zero_tile_houses = 0;
  IO::OtbmWriteDiagnostics diagnostics;
  PlannedSidecars planned_sidecars;
  ResolvedMapHeaderVersion applied_header_version{};
  std::vector<std::filesystem::path> failed_restores;
  std::vector<std::filesystem::path> archived_backups;
};

struct SidecarPlanOptions {
  bool save_houses = true;
  bool save_spawns = true;
  Domain::OtbmWriteTarget waypoint_target = Domain::OtbmWriteTarget::Otbm;
  bool derive_fresh_sidecar_names = false;
  // Controls optional empty zone sidecars only; house and spawn sidecars are
  // always emitted when save_houses / save_spawns are true.
  bool emit_empty_sidecars = false;
  const Domain::MapFormatProfile *profile_override = nullptr;
};

struct ConvertedCopyOptions {
  Domain::MapFormatProfile target_profile{};
  uint32_t target_items_major = 0;
  uint32_t target_items_minor = 0;
  const Domain::ClientVersion *client_version = nullptr;
  IO::OtbmConversionMode conversion_mode = IO::OtbmConversionMode::None;
  bool remap_fluid_subtypes = false;
  std::optional<Domain::OtbmWriteTarget> waypoint_target;
  std::function<bool()> is_cancelled;
};

namespace Detail {

struct MapSaveImplOverrides {
  const Domain::MapFormatProfile *target_profile = nullptr;
  std::optional<Domain::OtbmVersion> otbm_version_override;
  std::optional<uint32_t> items_major;
  std::optional<uint32_t> items_minor;
  IO::OtbmConversionMode conversion_mode = IO::OtbmConversionMode::None;
  bool remap_fluid_subtypes = false;
  bool always_make_backup = false;
  bool is_save_as = false;
  Domain::OtbmWriteTarget waypoint_target = Domain::OtbmWriteTarget::Otbm;
  std::function<bool()> is_cancelled;
};

} // namespace Detail

/**
 * Service for saving maps and associated files atomically.
 * Orchestrates OTBM, house, spawn/monster/NPC, zone, and waypoint writing.
 */
class MapSavingService {
public:
  explicit MapSavingService(const ClientDataService *client_data = nullptr,
                            const IO::ZoneCodecRegistry *zone_codecs = nullptr);

  /**
   * Pure planning step computing relative sidecar names and target disk paths
   * strictly from @p logical_otbm_path.stem(). Never mutates @p map.
   */
  [[nodiscard]] static PlannedSidecars
  planSidecars(const std::filesystem::path &logical_otbm_path,
               const Domain::ChunkedMap &map,
               const Domain::EffectiveFormatRules &rules,
               const SidecarPlanOptions &options = {},
               const IO::ZoneCodecRegistry *zone_codecs = nullptr);

  /**
   * Resolve the target OTBM header version aligned with the loaded client
   * profile without mutating @p map. Applies only to OTBM maps whose server
   * family matches @p client_version.
   */
  [[nodiscard]] static ResolvedMapHeaderVersion
  resolveClientAlignedVersion(const Domain::ChunkedMap &map,
                              const Domain::ClientVersion *client_version);

  /**
   * Commit a previously resolved OTBM header version onto @p map on the main
   * thread. No-op when @p resolved.changed is false.
   */
  static void
  applyResolvedHeaderVersion(Domain::ChunkedMap &map,
                             const ResolvedMapHeaderVersion &resolved);

  /**
   * Synchronize @p map's OTBM header version to the loaded client profile while
   * preserving per-map compression, spawn/zone axes, fluid dialect, and sidecar
   * names.
   */
  static ResolvedMapHeaderVersion
  syncMapHeaderToLoadedClient(Domain::ChunkedMap &map,
                              const Domain::ClientVersion &client_version);

  /**
   * Commit planned sidecar filenames onto @p map on the main thread after a
   * successful const save.
   */
  static void applyPlannedSidecarsToMap(Domain::ChunkedMap &map,
                                        const PlannedSidecars &planned,
                                        bool overwrite_existing = false);

  /**
   * Save map to file using designated-initializer options. Auto-populates empty
   * sidecar filenames on @p map on success; leaves @p map unchanged on failure.
   */
  MapSaveResult save(const std::filesystem::path &path,
                     Domain::ChunkedMap &map,
                     const MapSaveOptions &options = {});

  /**
   * Const overload using designated-initializer options (zero mutation of @p map;
   * returns planned sidecars in MapSaveResult::planned_sidecars).
   */
  MapSaveResult save(const std::filesystem::path &path,
                     const Domain::ChunkedMap &map,
                     const MapSaveOptions &options = {});

  /**
   * Save a non-destructive converted copy targeting a new MapFormatProfile and
   * optional ServerId <-> ClientId conversion. Never mutates @p map and derives
   * fresh sidecar filenames from @p path.stem().
   */
  MapSaveResult saveConvertedCopy(const std::filesystem::path &path,
                                  const Domain::ChunkedMap &map,
                                  const ConvertedCopyOptions &options,
                                  SaveProgressCallback progress = nullptr);

  [[nodiscard]] static IO::OtbmConversionMode
  resolveConversionMode(Domain::ServerFamily from,
                        Domain::ServerFamily to) noexcept;

  void setSaveHouses(bool save) { save_houses_ = save; }
  void setSaveSpawns(bool save) { save_spawns_ = save; }

private:
  using SaveImplOverrides = Detail::MapSaveImplOverrides;

  [[nodiscard]] IO::OtbmWriteOptions buildOtbmWriteOptions(
      const std::filesystem::path &path, const Domain::ChunkedMap &map,
      const Domain::EffectiveFormatRules &rules, const PlannedSidecars &planned,
      const IO::ZoneCodecRegistry *effective_codecs,
      const SaveImplOverrides &overrides) const;

  MapSaveResult saveImpl(const std::filesystem::path &path,
                         const Domain::ChunkedMap &map,
                         const Domain::EffectiveFormatRules &rules,
                         const PlannedSidecars &planned,
                         const IO::ZoneCodecRegistry *effective_codecs,
                         SaveProgressCallback progress,
                         const SaveImplOverrides &overrides = {});

  const ClientDataService *client_data_;
  const IO::ZoneCodecRegistry *zone_codecs_ = nullptr;
  bool save_houses_ = true;
  bool save_spawns_ = true;
};

} // namespace MapEditor::Services
