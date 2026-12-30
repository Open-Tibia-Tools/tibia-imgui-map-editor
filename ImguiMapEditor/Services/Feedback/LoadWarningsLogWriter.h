#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace MapEditor::Services::UserFeedback {

/**
 * Appends timestamped UTF-8 warning blocks to load-warnings.log with bounded
 * 5 MiB size rotation (<path>.1). Never loses UTF-8 characters on Windows.
 */
struct LoadWarningsLogWriter {
  enum class WriteStatus : uint8_t {
    Written,
    Failed,
  };

  struct WriteResult {
    WriteStatus status = WriteStatus::Failed;
    std::filesystem::path path;
    std::string error;
  };

  static constexpr uintmax_t kMaxLogBytes = 5u * 1024u * 1024u;

  [[nodiscard]] static WriteResult
  append(std::span<const std::filesystem::path> candidate_paths,
         std::string_view title, std::span<const std::string> warnings,
         uintmax_t max_log_bytes = kMaxLogBytes);
};

} // namespace MapEditor::Services::UserFeedback
