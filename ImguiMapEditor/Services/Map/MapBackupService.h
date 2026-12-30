#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor {
namespace Domain {
class ChunkedMap;
class ClientVersion;
} // namespace Domain
namespace IO {
class ZoneCodecRegistry;
} // namespace IO
} // namespace MapEditor

namespace MapEditor::Services {

class ClientDataService;

struct CrashRecoveryRecord {
  std::filesystem::path marker_path;
  uint64_t pid = 0;
  uint64_t instance_id = 0;
  uint64_t process_start_time = 0;
  std::string started_at;
  std::filesystem::path target_otbm;
  std::vector<std::filesystem::path> backup_paths;
};

struct CrashRecoveryResult {
  bool success = false;
  size_t restored_count = 0;
  std::vector<std::filesystem::path> restored_paths;
  std::vector<std::filesystem::path> failed_paths;
  std::string error;
};

struct ArchiveBackupsResult {
  bool success = true;
  std::vector<std::filesystem::path> archived_paths;
  std::vector<std::filesystem::path> failed_paths;
  std::string error;
};

struct MapBackupSnapshotOptions {
  std::string tag = "backup";
  std::filesystem::path fallback_dir;
  const ClientDataService *client_data = nullptr;
  const Domain::ClientVersion *client_version = nullptr;
  const IO::ZoneCodecRegistry *zone_codecs = nullptr;
  std::function<bool()> is_cancelled;
  std::function<void(int, const std::string &)> progress;
};

struct MapBackupSnapshotResult {
  bool success = false;
  bool cancelled = false;
  std::filesystem::path snapshot_path;
  std::string error;
};

/**
 * Multi-instance-safe map backup & crash recovery service (RME Redux parity).
 *
 * Manages:
 *  - Per-PID + instance + monotonic sequence JSON crash markers in
 *    `<user_config_dir>/crash_recovery/saving.<pid>.<instance>.<seq>.json`.
 *  - Startup crash-marker scanning (strictly read-only: skips live PIDs and
 *    NEVER deletes markers during scan).
 *  - Atomic UTF-8 restoration of `<target>~` backups -> `<target>`.
 *  - Timestamped backup archival (`alwaysMakeBackup`) renaming
 *    `<stem>.<ext>~` -> `<stem>.<YYYY-MM-DD-HH-MM-SS>.<ext>`.
 *  - Pre-operation safety snapshots preserving map dirty state & sidecars.
 */
class MapBackupService {
public:
  static constexpr std::string_view kCrashRecoveryDirName = "crash_recovery";

  [[nodiscard]] static std::filesystem::path
  crashRecoveryDir(const std::filesystem::path &user_config_dir);

  [[nodiscard]] static uint64_t currentProcessInstanceId() noexcept;
  [[nodiscard]] static uint64_t currentProcessStartTime() noexcept;

  [[nodiscard]] static std::filesystem::path
  allocateCrashMarkerPath(const std::filesystem::path &user_config_dir);

  [[nodiscard]] static std::string serializeCrashMarkerJson(
      uint64_t pid, std::string_view started_at,
      const std::filesystem::path &target_otbm,
      std::span<const std::filesystem::path> backup_paths,
      std::optional<uint64_t> instance_id = std::nullopt,
      std::optional<uint64_t> process_start_time = std::nullopt);

  [[nodiscard]] static std::string formatIsoUtcTimestamp();
  [[nodiscard]] static std::string formatBackupTimestamp();
  [[nodiscard]] static std::string formatSnapshotTimestamp();

  [[nodiscard]] static bool
  isMarkerProcessAlive(uint64_t pid, uint64_t instance_id,
                       uint64_t process_start_time,
                       std::string_view started_at_utc = {}) noexcept;

  /// Scans `<user_config_dir>/crash_recovery` for dead-PID crash markers with
  /// at least one existing `~` backup file. NEVER deletes marker files.
  [[nodiscard]] static std::vector<CrashRecoveryRecord>
  scanCrashMarkers(const std::filesystem::path &user_config_dir);

  /// Explicitly deletes a crash marker file (called only inside [Recover Map]
  /// post-success, [Ignore], or normal save completion).
  static bool deleteCrashMarker(const std::filesystem::path &marker_path,
                                std::string *error_out = nullptr) noexcept;

  /// Atomically restores each `<target>~` -> `<target>` in `record`.
  /// Does not delete `record.marker_path`.
  [[nodiscard]] static CrashRecoveryResult
  recoverFromBackups(const CrashRecoveryRecord &record);

  /// Renames `<stem>.<ext>~` -> `<stem>.<YYYY-MM-DD-HH-MM-SS>.<ext>` in the
  /// same folder as each backup file.
  [[nodiscard]] static ArchiveBackupsResult
  archiveTempBackups(std::span<const std::filesystem::path> backup_paths,
                     std::string_view timestamp = {});

  [[nodiscard]] static std::optional<std::filesystem::path>
  restoreTargetFromBackupPath(const std::filesystem::path &backup_path);

  [[nodiscard]] static std::optional<std::filesystem::path>
  archivePathForBackup(const std::filesystem::path &backup_path,
                       std::string_view timestamp);

  /// Creates a non-destructive safety snapshot (`<stem>_<tag>_<YYYYMMDD_HHMMSS>.otbm`
  /// + sidecars) without mutating `map` dirty state or sidecar filenames.
  [[nodiscard]] static MapBackupSnapshotResult
  createSnapshot(const Domain::ChunkedMap &map,
                 const MapBackupSnapshotOptions &options);
};

} // namespace MapEditor::Services
