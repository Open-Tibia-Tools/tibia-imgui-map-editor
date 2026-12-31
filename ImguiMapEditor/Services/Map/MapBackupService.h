#pragma once

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::Services {

struct ArchiveBackupsResult {
  bool success = true;
  std::vector<std::filesystem::path> archived_paths;
  std::vector<std::filesystem::path> failed_paths;
  std::string error;
};

/**
 * Timestamped map backup archival service (RME Redux `alwaysMakeBackup` parity).
 *
 * Renames `<stem>.<ext>~` files captured by an atomic in-place save into
 * `<stem>.<YYYY-MM-DD-HH-MM-SS>.<ext>` (with numeric deduplication on
 * same-second collisions) alongside the saved map and sidecar files.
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
};

} // namespace MapEditor::Services
