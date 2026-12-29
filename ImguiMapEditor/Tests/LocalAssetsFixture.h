#pragma once

#include "Utils/PathUtf8.h"

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

namespace TestSupport::LocalAssets {

inline constexpr int kSkipReturnCode = 77;
inline constexpr const char *kEnvVarName = "TME_TESTY_DIR";

enum class ResolutionStatus {
  Available,
  EnvUnset,
  DirectoryMissing,
};

struct Resolution {
  ResolutionStatus status = ResolutionStatus::EnvUnset;
  std::filesystem::path root_dir;
  std::string raw_env_value;

  [[nodiscard]] bool isAvailable() const noexcept {
    return status == ResolutionStatus::Available;
  }
};

/**
 * Read a filesystem path from an environment variable using wide APIs on
 * Windows (avoiding narrow ACP code-page corruption) and UTF-8 on POSIX.
 * Returns std::nullopt when the variable is unset or empty.
 */
[[nodiscard]] inline std::optional<std::filesystem::path>
resolveEnvPath(const char *env_var = kEnvVarName) {
  if (!env_var || *env_var == '\0') {
    return std::nullopt;
  }
#ifdef _WIN32
  std::wstring wname;
  for (const char *p = env_var; *p != '\0'; ++p) {
    wname.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*p)));
  }
  wchar_t *raw = nullptr;
  size_t len = 0;
  if (_wdupenv_s(&raw, &len, wname.c_str()) != 0 || raw == nullptr) {
    return std::nullopt;
  }
  std::filesystem::path path(raw);
  std::free(raw);
  if (path.empty()) {
    return std::nullopt;
  }
  return path;
#else
  if (const char *raw = std::getenv(env_var); raw != nullptr && *raw != '\0') {
    const std::filesystem::path path = MapEditor::Utils::toUtf8Path(raw);
    if (!path.empty()) {
      return path;
    }
  }
  return std::nullopt;
#endif
}

[[nodiscard]] inline Resolution
resolveLocalAssetsRoot(const char *env_var = kEnvVarName) {
  const auto env_path = resolveEnvPath(env_var);
  if (!env_path.has_value()) {
    return Resolution{.status = ResolutionStatus::EnvUnset};
  }
  std::error_code ec;
  if (!std::filesystem::is_directory(*env_path, ec)) {
    return Resolution{
        .status = ResolutionStatus::DirectoryMissing,
        .root_dir = *env_path,
        .raw_env_value = MapEditor::Utils::fromUtf8Path(*env_path),
    };
  }
  return Resolution{
      .status = ResolutionStatus::Available,
      .root_dir = *env_path,
      .raw_env_value = MapEditor::Utils::fromUtf8Path(*env_path),
  };
}

/**
 * Resolve TME_TESTY_DIR for an opt-in CTest local-assets executable.
 * - Unset/empty: prints a [SKIPPED] banner and returns std::nullopt so the
 *   caller exits with kSkipReturnCode (77 -> CTest Skipped).
 * - Set to a missing/non-directory path: throws std::runtime_error so typos
 *   or broken explicit paths fail loudly rather than silently skipping.
 * - Available: returns the verified directory path.
 */
[[nodiscard]] inline std::optional<std::filesystem::path>
requireLocalAssetsRootOrSkip(std::string_view suite_name) {
  const Resolution res = resolveLocalAssetsRoot(kEnvVarName);
  if (res.status == ResolutionStatus::EnvUnset) {
    std::cout << "[SKIPPED] " << suite_name << ": " << kEnvVarName
              << " is not set (opt-in local copyrighted assets check)\n";
    return std::nullopt;
  }
  if (res.status == ResolutionStatus::DirectoryMissing) {
    throw std::runtime_error(
        std::string(suite_name) + ": " + kEnvVarName + " is set to '" +
        res.raw_env_value + "' which does not exist or is not a directory");
  }
  return res.root_dir;
}

[[nodiscard]] inline int reportSkippedDataset(std::string_view suite_name,
                                              std::string_view detail) {
  std::cout << "[SKIPPED] " << suite_name << ": " << detail << "\n";
  return kSkipReturnCode;
}

} // namespace TestSupport::LocalAssets
