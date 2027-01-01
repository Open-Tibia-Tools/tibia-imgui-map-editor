#include "Services/Feedback/LoadWarningsLog.h"

#include <chrono>
#include <ctime>
#include <format>
#include <fstream>
#include <system_error>

namespace MapEditor::Services::UserFeedback {
namespace {

[[nodiscard]] std::string
formatBlockFromLines(std::string_view timestamp, std::string_view title,
                     std::string_view summary,
                     std::span<const std::string> lines) {
  if (lines.empty()) {
    return {};
  }

  const std::string_view effective_title =
      title.empty() ? std::string_view("Warnings") : title;
  std::string block =
      std::format("[{}] {} ({})\n", timestamp, effective_title, lines.size());
  if (!summary.empty()) {
    block += "  ";
    block += summary;
    block += '\n';
  }
  for (const std::string &line : lines) {
    block += "  ";
    block += line;
    block += '\n';
  }
  return block;
}

} // namespace

std::vector<std::string>
splitNonEmptyWarningLines(std::span<const std::string> warnings) {
  std::vector<std::string> lines;
  for (const std::string &warning : warnings) {
    std::string_view rest = warning;
    while (true) {
      const size_t eol = rest.find('\n');
      std::string_view line = rest.substr(0, eol);
      if (line.ends_with('\r')) {
        line.remove_suffix(1);
      }
      if (!line.empty()) {
        lines.emplace_back(line);
      }
      if (eol == std::string_view::npos) {
        break;
      }
      rest.remove_prefix(eol + 1);
    }
  }
  return lines;
}

std::string formatCurrentLocalTimestamp() {
  const auto now = std::chrono::system_clock::now();
  const std::time_t value = std::chrono::system_clock::to_time_t(now);
  std::tm local_tm{};
#ifdef _WIN32
  localtime_s(&local_tm, &value);
#else
  localtime_r(&value, &local_tm);
#endif
  return std::format("{:04d}-{:02d}-{:02d} {:02d}:{:02d}:{:02d}",
                     local_tm.tm_year + 1900, local_tm.tm_mon + 1,
                     local_tm.tm_mday, local_tm.tm_hour, local_tm.tm_min,
                     local_tm.tm_sec);
}

std::string formatLoadWarningsBlock(std::string_view timestamp,
                                    std::string_view title,
                                    std::string_view summary,
                                    std::span<const std::string> warnings) {
  const std::vector<std::string> lines = splitNonEmptyWarningLines(warnings);
  return formatBlockFromLines(timestamp, title, summary, lines);
}

LoadWarningsLogResult tryAppendLoadWarnings(
    std::span<const std::filesystem::path> candidate_paths,
    std::string_view timestamp, std::string_view title,
    std::string_view summary, std::span<const std::string> warnings,
    std::uintmax_t max_bytes) {
  const std::vector<std::string> lines = splitNonEmptyWarningLines(warnings);
  if (lines.empty()) {
    return LoadWarningsLogResult{
        .status = LoadWarningsLogStatus::Empty,
        .path = {},
        .line_count = 0u,
    };
  }

  const std::string block =
      formatBlockFromLines(timestamp, title, summary, lines);
  std::filesystem::path last_attempted;

  for (const std::filesystem::path &path : candidate_paths) {
    if (path.empty()) {
      continue;
    }
    last_attempted = path;

    std::error_code ec;
    if (const std::filesystem::path parent = path.parent_path();
        !parent.empty()) {
      std::filesystem::create_directories(parent, ec);
      if (ec) {
        continue;
      }
    }

    std::ios_base::openmode open_mode = std::ios::app | std::ios::binary;
    const std::uintmax_t existing_size = std::filesystem::file_size(path, ec);
    if (!ec && existing_size >= max_bytes) {
      std::filesystem::path rotated = path;
      rotated += ".1";
      std::error_code rotate_ec;
      std::filesystem::remove(rotated, rotate_ec);
      rotate_ec.clear();
      std::filesystem::rename(path, rotated, rotate_ec);
      if (rotate_ec) {
        open_mode = std::ios::trunc | std::ios::binary;
      }
    }

    std::ofstream log(path, open_mode);
    if (!log) {
      continue;
    }
    log.write(block.data(), static_cast<std::streamsize>(block.size()));
    log.flush();
    if (!log) {
      continue;
    }

    return LoadWarningsLogResult{
        .status = LoadWarningsLogStatus::Written,
        .path = path,
        .line_count = lines.size(),
    };
  }

  return LoadWarningsLogResult{
      .status = LoadWarningsLogStatus::Failed,
      .path = last_attempted,
      .line_count = lines.size(),
  };
}

} // namespace MapEditor::Services::UserFeedback
