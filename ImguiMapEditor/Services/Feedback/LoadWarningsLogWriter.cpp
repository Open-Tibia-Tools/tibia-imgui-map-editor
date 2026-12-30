#include "Services/Feedback/LoadWarningsLogWriter.h"

#include "IO/AtomicFile.h"
#include "Utils/PathUtf8.h"

#include <chrono>
#include <ctime>
#include <format>
#include <fstream>
#include <mutex>
#include <spdlog/spdlog.h>
#include <system_error>
#include <vector>

namespace MapEditor::Services::UserFeedback {

namespace {

[[nodiscard]] std::string formatCurrentLocalTimestamp() {
  const auto now = std::chrono::system_clock::now();
  const std::time_t raw_time = std::chrono::system_clock::to_time_t(now);
  std::tm local_tm{};
#ifdef _WIN32
  if (localtime_s(&local_tm, &raw_time) != 0) {
    return "0000-00-00 00:00:00";
  }
#else
  if (localtime_r(&raw_time, &local_tm) == nullptr) {
    return "0000-00-00 00:00:00";
  }
#endif
  return std::format("{:04d}-{:02d}-{:02d} {:02d}:{:02d}:{:02d}",
                     local_tm.tm_year + 1900, local_tm.tm_mon + 1,
                     local_tm.tm_mday, local_tm.tm_hour, local_tm.tm_min,
                     local_tm.tm_sec);
}

[[nodiscard]] bool isBlankAsciiLine(std::string_view line) noexcept {
  for (const char ch : line) {
    if (ch != ' ' && ch != '\t' && ch != '\r') {
      return false;
    }
  }
  return true;
}

[[nodiscard]] std::vector<std::string>
normalizeWarningLines(std::span<const std::string> warnings) {
  std::vector<std::string> lines;
  lines.reserve(warnings.size());

  for (const std::string &entry : warnings) {
    size_t start = 0;
    while (start <= entry.size()) {
      const size_t nl = entry.find('\n', start);
      const size_t end = (nl == std::string::npos) ? entry.size() : nl;
      std::string cleaned;
      cleaned.reserve(end - start);
      for (size_t i = start; i < end; ++i) {
        if (entry[i] != '\r') {
          cleaned.push_back(entry[i]);
        }
      }
      if (!cleaned.empty() && !isBlankAsciiLine(cleaned)) {
        lines.push_back(std::move(cleaned));
      }
      if (nl == std::string::npos) {
        break;
      }
      start = nl + 1u;
    }
  }
  return lines;
}

[[nodiscard]] std::string formatWarningBlock(std::string_view title,
                                             std::span<const std::string> lines) {
  const std::string_view effective_title =
      title.empty() ? std::string_view("Warnings") : title;
  const std::string ts = formatCurrentLocalTimestamp();

  std::string block;
  block.reserve(64u + effective_title.size() + lines.size() * 64u);
  block.append(std::format("[{}] {} ({})\n", ts, effective_title, lines.size()));
  for (const std::string &line : lines) {
    block.append("  ");
    block.append(line);
    block.push_back('\n');
  }
  return block;
}

} // namespace

LoadWarningsLogWriter::WriteResult LoadWarningsLogWriter::append(
    std::span<const std::filesystem::path> candidate_paths,
    std::string_view title, std::span<const std::string> warnings,
    uintmax_t max_log_bytes) {
  WriteResult result{};
  if (candidate_paths.empty()) {
    result.error = "No candidate log paths provided.";
    return result;
  }

  const std::vector<std::string> lines = normalizeWarningLines(warnings);
  if (lines.empty()) {
    for (const std::filesystem::path &candidate : candidate_paths) {
      if (!candidate.empty()) {
        result.status = WriteStatus::Written;
        result.path = candidate;
        result.error.clear();
        return result;
      }
    }
    result.error = "No valid candidate log path available.";
    return result;
  }

  const std::string block = formatWarningBlock(title, lines);
  const uintmax_t effective_limit = (max_log_bytes == 0u) ? 1u : max_log_bytes;

  static std::mutex s_write_mutex;
  std::lock_guard<std::mutex> write_lock(s_write_mutex);

  std::filesystem::path last_path;
  std::string last_error = "No valid candidate log path available.";

  for (size_t i = 0; i < candidate_paths.size(); ++i) {
    const std::filesystem::path &candidate = candidate_paths[i];
    if (candidate.empty()) {
      continue;
    }
    bool has_later_candidate = false;
    for (size_t j = i + 1u; j < candidate_paths.size(); ++j) {
      if (!candidate_paths[j].empty()) {
        has_later_candidate = true;
        break;
      }
    }

    last_path = candidate;
    const std::string path_utf8 = Utils::fromUtf8Path(candidate);

    std::error_code ec;
    const std::filesystem::path parent = candidate.parent_path();
    if (!parent.empty()) {
      std::filesystem::create_directories(parent, ec);
      if (ec) {
        last_error = std::format(
            "Failed to create directory for '{}' (error {}).", path_utf8,
            ec.value());
        continue;
      }
    }

    if (std::filesystem::is_directory(candidate, ec)) {
      last_error = std::format("Log path '{}' is a directory.", path_utf8);
      continue;
    }

    ec.clear();
    bool truncate_after_rotation_failure = false;
    std::string rotation_failure_note;
    if (std::filesystem::exists(candidate, ec) && !ec) {
      const uintmax_t current_size = std::filesystem::file_size(candidate, ec);
      if (!ec && current_size >= effective_limit) {
        const std::filesystem::path rotated =
            Utils::appendUtf8Suffix(candidate, ".1");
        std::string rotate_err;
        if (!IO::moveFileReplace(candidate, rotated, &rotate_err)) {
          if (has_later_candidate) {
            last_error = std::format("Failed to rotate '{}' to '{}': {}",
                                     path_utf8, Utils::fromUtf8Path(rotated),
                                     rotate_err);
            continue;
          }
          spdlog::warn("[LoadWarningsLogWriter] Failed to rotate '{}' to '{}': {}",
                       path_utf8, Utils::fromUtf8Path(rotated), rotate_err);
          if (current_size >= effective_limit * 2u) {
            truncate_after_rotation_failure = true;
            rotation_failure_note = std::format(
                "[Log truncated after rotation failure: {}]\n", rotate_err);
          }
        }
      }
    }

    const std::ios::openmode mode =
        std::ios::binary |
        (truncate_after_rotation_failure ? std::ios::trunc : std::ios::app);
    std::ofstream out(candidate, mode);
    if (!out.is_open()) {
      last_error = std::format("Failed to open '{}' for writing.", path_utf8);
      continue;
    }
    if (!rotation_failure_note.empty()) {
      out.write(rotation_failure_note.data(),
                static_cast<std::streamsize>(rotation_failure_note.size()));
    }

    out.write(block.data(), static_cast<std::streamsize>(block.size()));
    out.flush();
    const bool write_ok = out.good();
    out.close();
    if (!write_ok || out.fail()) {
      last_error = std::format("Failed while writing to '{}'.", path_utf8);
      continue;
    }

    result.status = WriteStatus::Written;
    result.path = candidate;
    result.error.clear();
    return result;
  }

  result.status = WriteStatus::Failed;
  result.path = std::move(last_path);
  result.error = std::move(last_error);
  return result;
}

} // namespace MapEditor::Services::UserFeedback
