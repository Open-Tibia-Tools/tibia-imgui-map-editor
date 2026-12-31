#include "Services/Map/MapBackupService.h"

#include "IO/AtomicFile.h"
#include "Utils/PathUtf8.h"

#include <chrono>
#include <ctime>
#include <format>
#include <spdlog/spdlog.h>
#include <system_error>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <unistd.h>
#endif

namespace MapEditor::Services {

namespace {

void appendError(std::string &dest, std::string_view msg) {
  if (msg.empty()) return;
  if (!dest.empty()) dest += "; ";
  dest.append(msg);
}

[[nodiscard]] bool moveFileNoReplace(const std::filesystem::path &src,
                                     const std::filesystem::path &dst,
                                     bool &already_exists,
                                     std::string *error_out = nullptr) {
  already_exists = false;
#ifdef _WIN32
  if (MoveFileExW(src.c_str(), dst.c_str(), MOVEFILE_COPY_ALLOWED) != 0) {
    return true;
  }
  const DWORD err = GetLastError();
  if (err == ERROR_ALREADY_EXISTS || err == ERROR_FILE_EXISTS) {
    already_exists = true;
    return false;
  }
  if (error_out) {
    *error_out =
        std::format("Failed to archive '{}' to '{}': {}",
                    Utils::fromUtf8Path(src), Utils::fromUtf8Path(dst),
                    Utils::formatErrorCode(
                        std::error_code(static_cast<int>(err),
                                        std::system_category())));
  }
  return false;
#else
  if (::link(src.c_str(), dst.c_str()) == 0) {
    if (::unlink(src.c_str()) != 0) {
      const int uerr = errno;
      spdlog::warn(
          "[MapBackupService] Linked archive '{}' but failed to unlink '{}': {}",
          Utils::fromUtf8Path(dst), Utils::fromUtf8Path(src),
          Utils::formatErrorCode(
              std::error_code(uerr, std::generic_category())));
    }
    return true;
  }
  const int lerr = errno;
  if (lerr == EEXIST) {
    already_exists = true;
    return false;
  }
  if (lerr == EXDEV || lerr == EPERM || lerr == EOPNOTSUPP) {
    std::error_code ec;
    if (std::filesystem::exists(dst, ec) && !ec) {
      already_exists = true;
      return false;
    }
    return IO::moveFileReplace(src, dst, error_out);
  }
  if (error_out) {
    *error_out =
        std::format("Failed to archive '{}' to '{}': {}",
                    Utils::fromUtf8Path(src), Utils::fromUtf8Path(dst),
                    Utils::formatErrorCode(
                        std::error_code(lerr, std::generic_category())));
  }
  return false;
#endif
}

[[nodiscard]] std::optional<std::filesystem::path>
deduplicatePath(const std::filesystem::path &base_path) {
  std::error_code ec;
  const bool base_exists = std::filesystem::exists(base_path, ec);
  if (!ec && !base_exists) return base_path;
  if (ec) return std::nullopt;
  const auto dir = base_path.parent_path();
  const std::string stem = Utils::fromUtf8Path(base_path.stem());
  const std::string ext = Utils::fromUtf8Path(base_path.extension());
  for (uint32_t n = 1u; n < 10000u; ++n) {
    const auto cand =
        dir / Utils::toUtf8Path(std::format("{}.{}{}", stem, n, ext));
    ec.clear();
    const bool cand_exists = std::filesystem::exists(cand, ec);
    if (!ec && !cand_exists) return cand;
    if (ec) return std::nullopt;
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
    std::error_code exists_ec;
    if (!std::filesystem::is_regular_file(backup_path, exists_ec) || exists_ec) {
      continue;
    }
    const auto desired = archivePathForBackup(backup_path, ts);
    if (!desired.has_value()) {
      result.success = false;
      result.failed_paths.push_back(backup_path);
      continue;
    }
    bool archived = false;
    std::string move_err;
    for (uint32_t attempt = 0u; attempt < 64u && !archived; ++attempt) {
      const auto dst = deduplicatePath(*desired);
      if (!dst.has_value()) {
        move_err = "Failed to allocate unique archive path for " +
                   Utils::fromUtf8Path(backup_path);
        break;
      }
      bool already_exists = false;
      move_err.clear();
      if (moveFileNoReplace(backup_path, *dst, already_exists, &move_err)) {
        result.archived_paths.push_back(*dst);
        archived = true;
      } else if (!already_exists) {
        break;
      }
    }
    if (!archived) {
      result.success = false;
      result.failed_paths.push_back(backup_path);
      appendError(result.error,
                  move_err.empty()
                      ? ("Failed to archive " + Utils::fromUtf8Path(backup_path))
                      : move_err);
      continue;
    }
  }
  return result;
}

} // namespace MapEditor::Services
