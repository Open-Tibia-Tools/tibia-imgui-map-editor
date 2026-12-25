#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace TestHarness {

[[nodiscard]] inline uint64_t currentProcessId() noexcept {
#ifdef _WIN32
  return static_cast<uint64_t>(_getpid());
#else
  return static_cast<uint64_t>(getpid());
#endif
}

[[nodiscard]] inline std::filesystem::path
makeUniqueTempDirPath(std::string_view prefix) {
  static std::atomic<uint64_t> counter{0u};
  const uint64_t seq = counter.fetch_add(1u, std::memory_order_relaxed);
  const auto ticks = static_cast<uint64_t>(
      std::chrono::steady_clock::now().time_since_epoch().count());
  std::string dirName;
  dirName.reserve(prefix.size() + 48u);
  dirName.append(prefix);
  dirName.push_back('_');
  dirName.append(std::to_string(currentProcessId()));
  dirName.push_back('_');
  dirName.append(std::to_string(ticks));
  dirName.push_back('_');
  dirName.append(std::to_string(seq));
  return std::filesystem::temp_directory_path() / dirName;
}

struct ScopedTempDir {
  std::filesystem::path path;

  explicit ScopedTempDir(std::string_view prefix)
      : path(makeUniqueTempDirPath(prefix)) {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
    ec.clear();
    std::filesystem::create_directories(path, ec);
  }

  ~ScopedTempDir() {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
  }

  ScopedTempDir(const ScopedTempDir &) = delete;
  ScopedTempDir &operator=(const ScopedTempDir &) = delete;
};

} // namespace TestHarness
