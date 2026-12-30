#include "Services/Map/MapBackupService.h"

#include "Domain/ChunkedMap.h"
#include "IO/AtomicFile.h"
#include "Services/Map/MapSavingService.h"
#include "Utils/PathUtf8.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <ctime>
#include <format>
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>
#include <random>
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
#include <csignal>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace MapEditor::Services {

namespace {

[[nodiscard]] std::tm currentTm(bool utc) noexcept {
  const std::time_t now =
      std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
  std::tm out{};
#ifdef _WIN32
  (void)(utc ? gmtime_s(&out, &now) : localtime_s(&out, &now));
#else
  (void)(utc ? gmtime_r(&now, &out) : localtime_r(&now, &out));
#endif
  return out;
}

void appendError(std::string &dest, std::string_view msg) {
  if (msg.empty()) return;
  if (!dest.empty()) dest += "; ";
  dest.append(msg);
}

[[nodiscard]] bool isCrashMarkerFilename(std::string_view name) noexcept {
  return name.starts_with("saving.") && name.ends_with(".json") &&
         name.size() > std::string_view("saving..json").size();
}

[[nodiscard]] std::string sanitizeSnapshotTag(std::string_view tag) {
  std::string out;
  out.reserve(tag.size());
  for (const char ch : tag) {
    if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
        (ch >= '0' && ch <= '9') || ch == '_' || ch == '-') {
      out.push_back(ch);
    }
  }
  return out.empty() ? "backup" : out;
}

[[nodiscard]] bool hasParentTraversalSegment(
    const std::filesystem::path &path) noexcept {
  for (const auto &part : path) {
    if (part == "..") {
      return true;
    }
  }
  return false;
}

[[nodiscard]] bool readOptionalUint64Field(const nlohmann::json &obj,
                                           std::string_view key,
                                           uint64_t &out,
                                           const std::filesystem::path &marker,
                                           bool required = false) {
  const auto it = obj.find(key);
  if (it == obj.end()) {
    if (required) {
      spdlog::warn(
          "[MapBackupService] Ignoring crash marker '{}' missing required '{}' field",
          Utils::fromUtf8Path(marker), key);
      return false;
    }
    return true;
  }
  if (!it->is_number_unsigned()) {
    spdlog::warn(
        "[MapBackupService] Ignoring crash marker '{}' with invalid '{}' type",
        Utils::fromUtf8Path(marker), key);
    return false;
  }
  out = it->get<uint64_t>();
  return true;
}

[[nodiscard]] bool readOptionalStringField(const nlohmann::json &obj,
                                           std::string_view key,
                                           std::string &out,
                                           const std::filesystem::path &marker) {
  const auto it = obj.find(key);
  if (it == obj.end()) {
    return true;
  }
  if (!it->is_string()) {
    spdlog::warn(
        "[MapBackupService] Ignoring crash marker '{}' with invalid '{}' type",
        Utils::fromUtf8Path(marker), key);
    return false;
  }
  out = it->get<std::string>();
  return true;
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
      spdlog::warn("[MapBackupService] Linked archive '{}' but failed to unlink '{}': {}",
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

[[nodiscard]] constexpr unsigned daysInCivilMonth(unsigned year,
                                                  unsigned mon) noexcept {
  switch (mon) {
  case 1u: case 3u: case 5u: case 7u: case 8u: case 10u: case 12u:
    return 31u;
  case 4u: case 6u: case 9u: case 11u:
    return 30u;
  case 2u: {
    const bool leap =
        (year % 4u == 0u) && ((year % 100u != 0u) || (year % 400u == 0u));
    return leap ? 29u : 28u;
  }
  default:
    return 0u;
  }
}

[[nodiscard]] std::optional<std::filesystem::path>
deduplicatePath(const std::filesystem::path &base_path,
                uint64_t instance_salt = 0u) {
  std::error_code ec;
  const bool base_exists = std::filesystem::exists(base_path, ec);
  if (!ec && !base_exists) return base_path;
  if (ec) return std::nullopt;
  const auto dir = base_path.parent_path();
  const std::string stem = Utils::fromUtf8Path(base_path.stem());
  const std::string ext = Utils::fromUtf8Path(base_path.extension());
  for (uint32_t n = 1u; n < 10000u; ++n) {
    const std::string candidate_name =
        (instance_salt != 0u)
            ? std::format("{}.{:x}.{}{}", stem,
                          static_cast<uint32_t>(instance_salt & 0xFFFFFFFFu), n,
                          ext)
            : std::format("{}.{}{}", stem, n, ext);
    const auto cand = dir / Utils::toUtf8Path(candidate_name);
    ec.clear();
    const bool cand_exists = std::filesystem::exists(cand, ec);
    if (!ec && !cand_exists) return cand;
    if (ec) return std::nullopt;
  }
  return std::nullopt;
}

[[nodiscard]] constexpr int64_t daysFromCivil(int64_t y, unsigned m,
                                              unsigned d) noexcept {
  y -= (m <= 2u) ? 1 : 0;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned mp = (m > 2u) ? (m - 3u) : (m + 9u);
  const unsigned doy = (153u * mp + 2u) / 5u + d - 1u;
  const unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
  return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

[[nodiscard]] std::optional<int64_t>
parseIsoUtcTimestampSeconds(std::string_view iso) noexcept {
  // Expected: YYYY-MM-DDTHH:MM:SSZ (20 chars)
  if (iso.size() != 20u || iso[4] != '-' || iso[7] != '-' || iso[10] != 'T' ||
      iso[13] != ':' || iso[16] != ':' || iso[19] != 'Z') {
    return std::nullopt;
  }
  auto parsePart = [&](size_t pos, size_t len, unsigned &out) noexcept -> bool {
    const char *first = iso.data() + pos;
    const char *last = first + len;
    const auto [ptr, ec] = std::from_chars(first, last, out);
    return ec == std::errc{} && ptr == last;
  };
  unsigned year = 0u, mon = 0u, day = 0u, hour = 0u, min = 0u, sec = 0u;
  if (!parsePart(0u, 4u, year) || !parsePart(5u, 2u, mon) ||
      !parsePart(8u, 2u, day) || !parsePart(11u, 2u, hour) ||
      !parsePart(14u, 2u, min) || !parsePart(17u, 2u, sec)) {
    return std::nullopt;
  }
  const unsigned max_day = daysInCivilMonth(year, mon);
  if (max_day == 0u || day < 1u || day > max_day || hour > 23u ||
      min > 59u || sec > 59u) {
    return std::nullopt;
  }
  const int64_t days = daysFromCivil(static_cast<int64_t>(year), mon, day);
  return days * 86400ll + static_cast<int64_t>(hour) * 3600ll +
         static_cast<int64_t>(min) * 60ll + static_cast<int64_t>(sec);
}

[[nodiscard]] std::optional<int64_t> queryOsBootEpochSeconds() noexcept {
  const int64_t now_sec = std::chrono::duration_cast<std::chrono::seconds>(
                              std::chrono::system_clock::now().time_since_epoch())
                              .count();
#ifdef _WIN32
  const int64_t uptime_sec = static_cast<int64_t>(GetTickCount64() / 1000ull);
  return now_sec - uptime_sec;
#else
  try {
    std::ifstream in("/proc/uptime");
    if (!in.is_open()) return std::nullopt;
    std::string tok;
    if (!(in >> tok) || tok.empty()) return std::nullopt;
    const size_t dot = tok.find('.');
    const std::string_view int_part =
        (dot == std::string::npos) ? std::string_view(tok)
                                   : std::string_view(tok).substr(0u, dot);
    uint64_t uptime_sec = 0u;
    const auto [ptr, ec] =
        std::from_chars(int_part.data(), int_part.data() + int_part.size(),
                        uptime_sec);
    if (ec != std::errc{} || ptr != int_part.data() + int_part.size()) {
      return std::nullopt;
    }
    return now_sec - static_cast<int64_t>(uptime_sec);
  } catch (const std::exception &) {
    return std::nullopt;
  }
#endif
}

[[nodiscard]] bool isTimestampBeforeOsBoot(std::string_view started_at_utc,
                                           uint64_t process_start_time) noexcept {
  const auto boot_sec = queryOsBootEpochSeconds();
  if (!boot_sec.has_value()) return false;
  constexpr int64_t kClockSkewToleranceSec = 60ll;
  if (const auto started_sec = parseIsoUtcTimestampSeconds(started_at_utc);
      started_sec.has_value() &&
      (*started_sec + kClockSkewToleranceSec) < *boot_sec) {
    return true;
  }
#ifdef _WIN32
  // Win32 FILETIME is 100-ns intervals since 1601-01-01 UTC.
  constexpr uint64_t kWinToUnixEpochSec = 11644473600ull;
  if (process_start_time >= kWinToUnixEpochSec * 10000000ull) {
    const int64_t start_sec =
        static_cast<int64_t>((process_start_time / 10000000ull) -
                             kWinToUnixEpochSec);
    if ((start_sec + kClockSkewToleranceSec) < *boot_sec) {
      return true;
    }
  }
#else
  (void)process_start_time;
#endif
  return false;
}

#ifdef _WIN32
struct ScopedWin32Handle {
  HANDLE handle = nullptr;
  explicit ScopedWin32Handle(HANDLE h) noexcept : handle(h) {}
  ~ScopedWin32Handle() {
    if (handle != nullptr) CloseHandle(handle);
  }
  ScopedWin32Handle(const ScopedWin32Handle &) = delete;
  ScopedWin32Handle &operator=(const ScopedWin32Handle &) = delete;
};

[[nodiscard]] uint64_t fileTimeToUint64(const FILETIME &ft) noexcept {
  return (static_cast<uint64_t>(ft.dwHighDateTime) << 32u) |
         static_cast<uint64_t>(ft.dwLowDateTime);
}
#else
struct LinuxProcStatInfo {
  bool valid = false;
  char state = '\0';
  uint64_t start_time = 0u;
};

[[nodiscard]] LinuxProcStatInfo readLinuxProcStat(uint64_t pid) noexcept {
  LinuxProcStatInfo info{};
  if (pid == 0u) return info;
  try {
    std::ifstream in("/proc/" + std::to_string(pid) + "/stat");
    if (!in.is_open()) return info;
    std::string line;
    std::getline(in, line);
    const size_t rparen = line.rfind(')');
    if (rparen == std::string::npos || rparen + 2u >= line.size()) {
      return info;
    }
    const std::string_view rest = std::string_view(line).substr(rparen + 1u);
    size_t pos = 0u;
    size_t field_idx = 0u; // 0 = field 3 (state), 19 = field 22 (starttime)
    while (pos < rest.size()) {
      while (pos < rest.size() && rest[pos] == ' ') ++pos;
      if (pos >= rest.size()) break;
      const size_t start = pos;
      while (pos < rest.size() && rest[pos] != ' ') ++pos;
      const std::string_view tok = rest.substr(start, pos - start);
      if (field_idx == 0u && !tok.empty()) {
        info.state = tok[0];
      } else if (field_idx == 19u) {
        uint64_t val = 0u;
        const auto [ptr, ec] =
            std::from_chars(tok.data(), tok.data() + tok.size(), val);
        if (ec == std::errc{} && ptr == tok.data() + tok.size()) {
          info.start_time = val;
          info.valid = true;
        }
        break;
      }
      ++field_idx;
    }
  } catch (const std::exception &) {
    return LinuxProcStatInfo{};
  }
  return info;
}
#endif

} // namespace

std::filesystem::path
MapBackupService::crashRecoveryDir(const std::filesystem::path &user_config_dir) {
  return user_config_dir.empty()
             ? std::filesystem::path{}
             : (user_config_dir / Utils::toUtf8Path(kCrashRecoveryDirName));
}

uint64_t MapBackupService::currentProcessInstanceId() noexcept {
  static const uint64_t kInstanceId = []() noexcept -> uint64_t {
    uint64_t val = 0u;
    try {
      std::random_device rd;
      val = (static_cast<uint64_t>(rd()) << 32u) ^
            static_cast<uint64_t>(rd());
    } catch (const std::exception &) {
      val = 0u;
    }
    if (val == 0u) {
      const uint64_t t1 = static_cast<uint64_t>(
          std::chrono::steady_clock::now().time_since_epoch().count());
      const uint64_t t2 = static_cast<uint64_t>(
          std::chrono::system_clock::now().time_since_epoch().count());
      val = t1 ^ (t2 * 0x9E3779B97F4A7C15ull) ^ (IO::currentProcessId() << 16u);
      if (val == 0u) val = 1u;
    }
    return val;
  }();
  return kInstanceId;
}

uint64_t MapBackupService::currentProcessStartTime() noexcept {
  static const uint64_t kStartTime = []() noexcept -> uint64_t {
#ifdef _WIN32
    FILETIME ct{}, et{}, kt{}, ut{};
    if (GetProcessTimes(GetCurrentProcess(), &ct, &et, &kt, &ut) != 0) {
      return fileTimeToUint64(ct);
    }
    return 0u;
#else
    const auto info = readLinuxProcStat(IO::currentProcessId());
    return info.valid ? info.start_time : 0u;
#endif
  }();
  return kStartTime;
}

std::filesystem::path MapBackupService::allocateCrashMarkerPath(
    const std::filesystem::path &user_config_dir) {
  const auto dir = crashRecoveryDir(user_config_dir);
  if (dir.empty()) return {};
  return dir / Utils::toUtf8Path(std::format("saving.{}.{:016x}.{}.json",
                                             IO::currentProcessId(),
                                             currentProcessInstanceId(),
                                             IO::nextTempSequence()));
}

std::string MapBackupService::serializeCrashMarkerJson(
    uint64_t pid, std::string_view started_at,
    const std::filesystem::path &target_otbm,
    std::span<const std::filesystem::path> backup_paths,
    std::optional<uint64_t> instance_id,
    std::optional<uint64_t> process_start_time) {
  const bool is_self = (pid != 0u && pid == IO::currentProcessId());
  const uint64_t eff_instance_id =
      instance_id.value_or(is_self ? currentProcessInstanceId() : 0u);
  const uint64_t eff_start_time =
      process_start_time.value_or(is_self ? currentProcessStartTime() : 0u);

  nlohmann::json paths = nlohmann::json::array();
  for (const auto &p : backup_paths) {
    if (!p.empty()) paths.push_back(Utils::fromUtf8Path(p));
  }
  return nlohmann::json{{"pid", pid},
                        {"instance_id", eff_instance_id},
                        {"process_start_time", eff_start_time},
                        {"started_at", std::string(started_at)},
                        {"target_otbm", Utils::fromUtf8Path(target_otbm)},
                        {"backup_paths", std::move(paths)}}
      .dump(2);
}

std::string MapBackupService::formatIsoUtcTimestamp() {
  const std::tm utc = currentTm(true);
  return std::format("{:04}-{:02}-{:02}T{:02}:{:02}:{:02}Z",
                     utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday,
                     utc.tm_hour, utc.tm_min, utc.tm_sec);
}

std::string MapBackupService::formatBackupTimestamp() {
  const std::tm loc = currentTm(false);
  return std::format("{:04}-{:02}-{:02}-{:02}-{:02}-{:02}",
                     loc.tm_year + 1900, loc.tm_mon + 1, loc.tm_mday,
                     loc.tm_hour, loc.tm_min, loc.tm_sec);
}

std::string MapBackupService::formatSnapshotTimestamp() {
  const std::tm loc = currentTm(false);
  return std::format("{:04}{:02}{:02}_{:02}{:02}{:02}", loc.tm_year + 1900,
                     loc.tm_mon + 1, loc.tm_mday, loc.tm_hour, loc.tm_min,
                     loc.tm_sec);
}

bool MapBackupService::isMarkerProcessAlive(
    uint64_t pid, uint64_t instance_id, uint64_t process_start_time,
    std::string_view started_at_utc) noexcept {
  if (pid == 0u) return false;
  if (pid == IO::currentProcessId()) {
    // Never treat self-PID markers from a prior crashed instance as alive.
    if (instance_id != currentProcessInstanceId()) {
      return false;
    }
    if (process_start_time != 0u) {
      const uint64_t cur_start = currentProcessStartTime();
      if (cur_start != 0u && process_start_time != cur_start) {
        return false;
      }
    }
    return true;
  }

#ifdef _WIN32
  if (pid > static_cast<uint64_t>(std::numeric_limits<DWORD>::max())) {
    return false;
  }
  const HANDLE raw = OpenProcess(
      PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE,
      static_cast<DWORD>(pid));
  if (raw == nullptr) {
    if (GetLastError() != ERROR_ACCESS_DENIED) {
      return false;
    }
    return !isTimestampBeforeOsBoot(started_at_utc, process_start_time);
  }
  const ScopedWin32Handle guard(raw);
  if (WaitForSingleObject(guard.handle, 0u) != WAIT_TIMEOUT) {
    return false;
  }
  if (process_start_time != 0u) {
    FILETIME ct{}, et{}, kt{}, ut{};
    if (GetProcessTimes(guard.handle, &ct, &et, &kt, &ut) != 0) {
      const uint64_t live_start = fileTimeToUint64(ct);
      if (live_start != 0u && live_start != process_start_time) {
        return false;
      }
    }
  }
  return true;
#else
  if (pid > static_cast<uint64_t>(std::numeric_limits<pid_t>::max())) {
    return false;
  }
  const int rc = ::kill(static_cast<pid_t>(pid), 0);
  const bool access_denied = (rc != 0 && errno == EPERM);
  if (rc != 0 && !access_denied) {
    return false;
  }
  const auto stat = readLinuxProcStat(pid);
  if (stat.valid) {
    if (stat.state == 'Z') {
      return false;
    }
    if (process_start_time != 0u && stat.start_time != 0u &&
        stat.start_time != process_start_time) {
      return false;
    }
  }
  if (access_denied &&
      isTimestampBeforeOsBoot(started_at_utc, process_start_time)) {
    return false;
  }
  return true;
#endif
}

std::vector<CrashRecoveryRecord> MapBackupService::scanCrashMarkers(
    const std::filesystem::path &user_config_dir) {
  std::vector<CrashRecoveryRecord> records;
  const auto dir = crashRecoveryDir(user_config_dir);
  std::error_code dir_ec;
  if (dir.empty() || !std::filesystem::is_directory(dir, dir_ec) || dir_ec) {
    return records;
  }

  std::vector<std::filesystem::path> marker_files;
  for (std::filesystem::directory_iterator it(dir, dir_ec), end;
       !dir_ec && it != end; it.increment(dir_ec)) {
    std::error_code file_ec;
    if (it->is_regular_file(file_ec) && !file_ec &&
        isCrashMarkerFilename(Utils::fromUtf8Path(it->path().filename()))) {
      marker_files.push_back(it->path());
    }
  }
  std::sort(marker_files.begin(), marker_files.end(),
            [](const auto &a, const auto &b) {
              return Utils::fromUtf8Path(a) < Utils::fromUtf8Path(b);
            });

  for (const auto &marker_path : marker_files) {
    try {
      std::ifstream in(marker_path, std::ios::binary);
      if (!in.is_open()) continue;
      const auto parsed = nlohmann::json::parse(in, nullptr, false);
      if (parsed.is_discarded() || !parsed.is_object()) {
        spdlog::warn("[MapBackupService] Ignoring malformed crash marker '{}'",
                     Utils::fromUtf8Path(marker_path));
        continue;
      }

      uint64_t pid = 0u;
      uint64_t instance_id = 0u;
      uint64_t process_start_time = 0u;
      std::string started_at;
      std::string target_otbm_str;
      if (!readOptionalUint64Field(parsed, "pid", pid, marker_path,
                                   /*required=*/true) ||
          pid == 0u ||
          !readOptionalUint64Field(parsed, "instance_id", instance_id,
                                   marker_path) ||
          !readOptionalUint64Field(parsed, "process_start_time",
                                   process_start_time, marker_path) ||
          !readOptionalStringField(parsed, "started_at", started_at,
                                   marker_path) ||
          !readOptionalStringField(parsed, "target_otbm", target_otbm_str,
                                   marker_path)) {
        continue;
      }

      const auto bp_it = parsed.find("backup_paths");
      if (bp_it == parsed.end() || !bp_it->is_array()) {
        continue;
      }

      if (isMarkerProcessAlive(pid, instance_id, process_start_time,
                               started_at)) {
        continue;
      }

      std::vector<std::filesystem::path> existing_backups;
      for (const auto &elem : *bp_it) {
        if (!elem.is_string()) continue;
        const auto bp = Utils::toUtf8Path(elem.get<std::string>());
        if (hasParentTraversalSegment(bp)) {
          spdlog::warn(
              "[MapBackupService] Ignoring backup path with '..' traversal in '{}': {}",
              Utils::fromUtf8Path(marker_path), Utils::fromUtf8Path(bp));
          continue;
        }
        std::error_code exists_ec;
        if (restoreTargetFromBackupPath(bp).has_value() &&
            std::filesystem::is_regular_file(bp, exists_ec) && !exists_ec) {
          existing_backups.push_back(bp);
        }
      }
      if (existing_backups.empty()) continue;

      records.push_back(CrashRecoveryRecord{
          .marker_path = marker_path,
          .pid = pid,
          .instance_id = instance_id,
          .process_start_time = process_start_time,
          .started_at = std::move(started_at),
          .target_otbm = Utils::toUtf8Path(target_otbm_str),
          .backup_paths = std::move(existing_backups),
      });
    } catch (const nlohmann::json::exception &e) {
      spdlog::warn(
          "[MapBackupService] Ignoring corrupted crash marker '{}': {}",
          Utils::fromUtf8Path(marker_path), e.what());
    }
  }
  return records;
}

bool MapBackupService::deleteCrashMarker(
    const std::filesystem::path &marker_path,
    std::string *error_out) noexcept {
  if (marker_path.empty()) return true;
  std::error_code ec;
  (void)std::filesystem::remove(marker_path, ec);
  if (ec && error_out) {
    try {
      *error_out = "Failed to delete crash marker '" +
                   Utils::fromUtf8Path(marker_path) + "': " +
                   Utils::formatErrorCode(ec);
    } catch (const std::exception &) {
    }
  }
  return !ec;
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

CrashRecoveryResult
MapBackupService::recoverFromBackups(const CrashRecoveryRecord &record) {
  CrashRecoveryResult result;
  if (record.backup_paths.empty()) {
    result.error = "No backup files listed in crash recovery record.";
    return result;
  }
  for (const auto &backup_path : record.backup_paths) {
    const auto target_opt = restoreTargetFromBackupPath(backup_path);
    std::error_code exists_ec;
    if (!target_opt.has_value()) {
      result.failed_paths.push_back(backup_path);
      appendError(result.error,
                  "Invalid backup filename: " + Utils::fromUtf8Path(backup_path));
      continue;
    }
    if (!std::filesystem::is_regular_file(backup_path, exists_ec) || exists_ec) {
      result.failed_paths.push_back(backup_path);
      appendError(result.error,
                  "Backup file missing: " + Utils::fromUtf8Path(backup_path));
      continue;
    }
    std::string move_err;
    if (!IO::moveFileReplace(backup_path, *target_opt, &move_err)) {
      result.failed_paths.push_back(backup_path);
      appendError(result.error,
                  move_err.empty()
                      ? ("Failed to restore " + Utils::fromUtf8Path(backup_path))
                      : move_err);
      continue;
    }
    result.restored_paths.push_back(*target_opt);
    ++result.restored_count;
  }
  result.success = result.failed_paths.empty() && result.restored_count > 0u;
  return result;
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
      const auto dst = deduplicatePath(
          *desired, attempt > 0u ? currentProcessInstanceId() : 0u);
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

MapBackupSnapshotResult
MapBackupService::createSnapshot(const Domain::ChunkedMap &map,
                                 const MapBackupSnapshotOptions &options) {
  MapBackupSnapshotResult result;
  if (options.is_cancelled && options.is_cancelled()) {
    result.cancelled = true;
    result.error = "Safety snapshot cancelled.";
    return result;
  }
  const auto orig_path = Utils::toUtf8Path(map.getFilename());
  std::filesystem::path target_dir = options.fallback_dir;
  std::string stem = "untitled";
  if (!orig_path.empty()) {
    if (!orig_path.parent_path().empty()) {
      target_dir = orig_path.parent_path();
    }
    if (const std::string s = Utils::fromUtf8Path(orig_path.stem());
        !s.empty()) {
      stem = s;
    }
  }
  if (target_dir.empty()) {
    result.error = "Snapshot target directory is empty.";
    return result;
  }
  std::error_code dir_ec;
  std::filesystem::create_directories(target_dir, dir_ec);
  if (dir_ec) {
    result.error = "Failed to create snapshot directory '" +
                   Utils::fromUtf8Path(target_dir) + "': " +
                   Utils::formatErrorCode(dir_ec);
    return result;
  }

  const auto snapshot_path_opt = deduplicatePath(
      target_dir / Utils::toUtf8Path(std::format(
                       "{}_{}_{}.otbm", stem, sanitizeSnapshotTag(options.tag),
                       formatSnapshotTimestamp())),
      currentProcessInstanceId());
  if (!snapshot_path_opt.has_value()) {
    result.error = "Failed to allocate unique safety snapshot path in '" +
                   Utils::fromUtf8Path(target_dir) + "'.";
    return result;
  }
  const auto &snapshot_path = *snapshot_path_opt;
  MapSavingService saver(options.client_data, options.zone_codecs);
  saver.setSaveHouses(true);
  saver.setSaveSpawns(true);
  const MapSaveResult save_res = saver.save(
      snapshot_path, map,
      MapSaveOptions{.client_version = options.client_version,
                     .derive_fresh_sidecar_names = true,
                     .emit_empty_sidecars = false,
                     .always_make_backup = false,
                     .is_save_as = true,
                     .is_cancelled = options.is_cancelled,
                     .progress = options.progress});
  if (!save_res.success) {
    result.cancelled = save_res.cancelled ||
                       (options.is_cancelled && options.is_cancelled());
    result.error = save_res.error.empty()
                       ? (result.cancelled ? "Safety snapshot cancelled."
                                           : "Failed to create safety snapshot.")
                       : save_res.error;
    return result;
  }
  result.success = true;
  result.snapshot_path = snapshot_path;
  return result;
}

} // namespace MapEditor::Services
