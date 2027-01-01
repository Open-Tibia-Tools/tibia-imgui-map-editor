#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::Services::UserFeedback {

inline constexpr std::string_view kLoadWarningsLogFileName = "load-warnings.log";
inline constexpr std::uintmax_t kMaxLoadWarningsLogBytes = 5u * 1024u * 1024u;

enum class LoadWarningsLogStatus : uint8_t {
  Empty,
  Written,
  Failed,
};

struct LoadWarningsLogResult {
  LoadWarningsLogStatus status = LoadWarningsLogStatus::Failed;
  std::filesystem::path path;
  std::size_t line_count = 0;
};

// Splits raw warning entries on '\n', strips trailing '\r', and drops blank lines.
[[nodiscard]] std::vector<std::string>
splitNonEmptyWarningLines(std::span<const std::string> warnings);

// Formats current local time as "YYYY-MM-DD HH:MM:SS" (thread-safe).
[[nodiscard]] std::string formatCurrentLocalTimestamp();

// Formats one block for load-warnings.log: "[timestamp] title (N)" followed by
// optional indented summary and one indented line per non-empty warning line.
[[nodiscard]] std::string
formatLoadWarningsBlock(std::string_view timestamp, std::string_view title,
                        std::string_view summary,
                        std::span<const std::string> warnings);

// Appends a formatted warning block to the first writable candidate path,
// rotating to "<path>.1" (or truncating if rename fails) when file size
// reaches max_bytes.
[[nodiscard]] LoadWarningsLogResult tryAppendLoadWarnings(
    std::span<const std::filesystem::path> candidate_paths,
    std::string_view timestamp, std::string_view title,
    std::string_view summary, std::span<const std::string> warnings,
    std::uintmax_t max_bytes = kMaxLoadWarningsLogBytes);

} // namespace MapEditor::Services::UserFeedback
