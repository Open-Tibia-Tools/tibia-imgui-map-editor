#pragma once

#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
class ClientVersion;
} // namespace MapEditor::Domain

namespace MapEditor::IO {
class ZoneCodecRegistry;
} // namespace MapEditor::IO

namespace MapEditor::Services {

class ClientDataService;

struct ArchiveBackupsResult {
  bool success = true;
  std::vector<std::filesystem::path> archived_paths;
  std::vector<std::filesystem::path> failed_paths;
  std::string error;
};

struct SnapshotOptions {
  std::filesystem::path source_path;
  std::string_view operation_tag = "backup";
  const ClientDataService *client_data = nullptr;
  const Domain::ClientVersion *client_version = nullptr;
  const IO::ZoneCodecRegistry *zone_codecs = nullptr;
  std::string_view timestamp = {};
  std::function<bool()> is_cancelled;
};

struct SnapshotResult {
  bool success = false;
  bool skipped = false;
  bool cancelled = false;
  std::filesystem::path backup_path;
  std::string error;
};

/**
 * Timestamped map backup archival and non-destructive snapshot service
 * (RME Redux `MapBackupService` parity).
 *
 * - `archiveTempBackups`: renames `<stem>.<ext>~` files captured by an atomic
 *   in-place save into `<stem>.<YYYY-MM-DD-HH-MM-SS>.<ext>` (with numeric
 *   deduplication on same-second collisions).
 * - `createSnapshot`: writes a non-destructive timestamped copy
 *   `<stem>_<tag>_<YYYY-MM-DD-HH-MM-SS><ext>` via `MapSavingService` without
 *   mutating the live `ChunkedMap` or overwriting its sidecars.
 */
class MapBackupService {
public:
  [[nodiscard]] static std::string formatBackupTimestamp();

  [[nodiscard]] static std::optional<std::filesystem::path>
  restoreTargetFromBackupPath(const std::filesystem::path &backup_path);

  [[nodiscard]] static std::optional<std::filesystem::path>
  archivePathForBackup(const std::filesystem::path &backup_path,
                       std::string_view timestamp = {});

  [[nodiscard]] static ArchiveBackupsResult
  archiveTempBackups(std::span<const std::filesystem::path> backup_paths,
                     std::string_view timestamp = {});

  [[nodiscard]] static SnapshotResult
  createSnapshot(const Domain::ChunkedMap &map, const SnapshotOptions &options);
};

} // namespace MapEditor::Services
