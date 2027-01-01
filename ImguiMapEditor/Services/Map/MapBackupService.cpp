#include "Services/Map/MapBackupService.h"

#include "Services/Map/MapSavingService.h"
#include "Utils/PathUtf8.h"

#include <chrono>
#include <ctime>
#include <format>
#include <system_error>

namespace MapEditor::Services {

namespace {

void appendError(std::string &dest, std::string_view msg) {
  if (msg.empty()) return;
  if (!dest.empty()) dest += "; ";
  dest.append(msg);
}

[[nodiscard]] std::optional<std::filesystem::path>
deduplicatePath(const std::filesystem::path &base_path) {
  std::error_code ec;
  if (!std::filesystem::exists(base_path, ec) && !ec) {
    return base_path;
  }
  if (ec) {
    return std::nullopt;
  }
  const auto dir = base_path.parent_path();
  const std::string stem = Utils::fromUtf8Path(base_path.stem());
  const std::string ext = Utils::fromUtf8Path(base_path.extension());
  for (uint32_t n = 1u; n <= 99u; ++n) {
    const auto cand =
        dir / Utils::toUtf8Path(std::format("{}.{}{}", stem, n, ext));
    ec.clear();
    if (!std::filesystem::exists(cand, ec) && !ec) {
      return cand;
    }
    if (ec) {
      return std::nullopt;
    }
  }
  return std::nullopt;
}

} // namespace

std::string MapBackupService::formatBackupTimestamp() {
  const std::time_t now =
      std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
  std::tm tm{};
#ifdef _WIN32
  (void)localtime_s(&tm, &now);
#else
  (void)localtime_r(&now, &tm);
#endif
  return std::format("{:04d}-{:02d}-{:02d}-{:02d}-{:02d}-{:02d}",
                     tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour,
                     tm.tm_min, tm.tm_sec);
}

std::optional<std::filesystem::path>
MapBackupService::restoreTargetFromBackupPath(
    const std::filesystem::path &backup_path) {
  const std::string utf8 = Utils::fromUtf8Path(backup_path);
  if (utf8.size() < 2u || utf8.back() != '~') return std::nullopt;
  const std::string_view stripped(utf8.data(), utf8.size() - 1u);
  if (stripped.empty() || stripped.back() == '/' || stripped.back() == '\\') {
    return std::nullopt;
  }
  return Utils::toUtf8Path(stripped);
}

std::optional<std::filesystem::path> MapBackupService::archivePathForBackup(
    const std::filesystem::path &backup_path, std::string_view timestamp) {
  const auto target = restoreTargetFromBackupPath(backup_path);
  if (!target.has_value()) return std::nullopt;
  const std::string ts =
      timestamp.empty() ? formatBackupTimestamp() : std::string(timestamp);
  const std::string stem = Utils::fromUtf8Path(target->stem());
  if (stem.empty()) return std::nullopt;
  return target->parent_path() /
         Utils::toUtf8Path(std::format("{}.{}{}", stem, ts,
                                       Utils::fromUtf8Path(target->extension())));
}

ArchiveBackupsResult MapBackupService::archiveTempBackups(
    std::span<const std::filesystem::path> backup_paths,
    std::string_view timestamp) {
  ArchiveBackupsResult result;
  const std::string ts =
      timestamp.empty() ? formatBackupTimestamp() : std::string(timestamp);
  for (const auto &backup_path : backup_paths) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(backup_path, ec) || ec) {
      continue;
    }
    const auto desired = archivePathForBackup(backup_path, ts);
    const auto dst = desired ? deduplicatePath(*desired) : std::nullopt;
    if (!dst.has_value()) {
      result.success = false;
      result.failed_paths.push_back(backup_path);
      appendError(result.error,
                  "Failed to allocate unique archive path for " +
                      Utils::fromUtf8Path(backup_path));
      continue;
    }
    ec.clear();
    std::filesystem::rename(backup_path, *dst, ec);
    if (ec) {
      result.success = false;
      result.failed_paths.push_back(backup_path);
      appendError(result.error,
                  std::format("Failed to archive '{}' to '{}': {}",
                              Utils::fromUtf8Path(backup_path),
                              Utils::fromUtf8Path(*dst),
                              Utils::formatErrorCode(ec)));
      continue;
    }
    result.archived_paths.push_back(*dst);
  }
  return result;
}

SnapshotResult MapBackupService::createSnapshot(const Domain::ChunkedMap &map,
                                                const SnapshotOptions &options) {
  SnapshotResult result;
  if (options.source_path.empty()) {
    result.skipped = true;
    return result;
  }

  const std::string stem = Utils::fromUtf8Path(options.source_path.stem());
  if (stem.empty()) {
    result.error = std::format("Cannot determine backup name for '{}'.",
                               Utils::fromUtf8Path(options.source_path));
    return result;
  }

  const std::string ext = Utils::fromUtf8Path(options.source_path.extension());
  const std::string tag =
      options.operation_tag.empty() ? "backup" : std::string(options.operation_tag);
  const std::string ts = options.timestamp.empty()
                             ? formatBackupTimestamp()
                             : std::string(options.timestamp);
  const std::filesystem::path desired =
      options.source_path.parent_path() /
      Utils::toUtf8Path(std::format("{}_{}_{}{}", stem, tag, ts, ext));

  const auto target = deduplicatePath(desired);
  if (!target.has_value()) {
    result.error = std::format("Failed to allocate unique backup path for '{}'.",
                               Utils::fromUtf8Path(desired));
    return result;
  }

  MapSavingService saver(options.client_data, options.zone_codecs);
  const MapSaveResult save_res = saver.save(
      *target, map,
      MapSaveOptions{
          .client_version = options.client_version,
          .derive_fresh_sidecar_names = true,
          .emit_empty_sidecars = false,
          .always_make_backup = false,
          .is_save_as = true,
          .is_cancelled = options.is_cancelled,
      });

  if (save_res.cancelled) {
    result.cancelled = true;
    return result;
  }
  if (!save_res.success) {
    result.error =
        save_res.error.empty()
            ? std::format("Failed to save backup map snapshot to '{}'.",
                          Utils::fromUtf8Path(*target))
            : save_res.error;
    return result;
  }

  result.success = true;
  result.backup_path = *target;
  return result;
}

} // namespace MapEditor::Services
