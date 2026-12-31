#pragma once

#include "Application/Coordination/OperationCoordinator.h"
#include "Core/IPlatformPaths.h"
#include "Services/MapMergeService.h"
#include "Services/StoragePaths.h"
#include "Tests/TestTempDir.h"

#include <chrono>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

namespace MapEditor::TestSupport {

struct TempPlatformPaths final : Core::IPlatformPaths {
  std::filesystem::path base_dir;
  std::filesystem::path pref_dir;

  TempPlatformPaths(std::filesystem::path base, std::filesystem::path pref)
      : base_dir(std::move(base)), pref_dir(std::move(pref)) {}

  std::filesystem::path getBaseDir() const override { return base_dir; }
  std::filesystem::path getPrefDir() const override { return pref_dir; }
};

struct IsolatedStorageEnv {
  TestHarness::ScopedTempDir tmp;
  TempPlatformPaths platform_paths;
  Services::StoragePaths storage_paths;

  explicit IsolatedStorageEnv(std::string_view prefix)
      : tmp(prefix), platform_paths(tmp.path, tmp.path / "cfg"),
        storage_paths(&platform_paths) {
    std::error_code ec;
    std::filesystem::create_directories(platform_paths.pref_dir, ec);
  }
};

inline void drainCoordinator(AppLogic::OperationCoordinator &coord,
                             int timeout_ms = 10000) {
  const auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::milliseconds{timeout_ms};
  while (coord.isRunning()) {
    if (std::chrono::steady_clock::now() >= deadline) {
      throw std::runtime_error(
          "Timed out waiting for OperationCoordinator to become idle");
    }
    coord.tick();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  coord.tick();
}

inline Services::MapMergeService::MergeResult runMergeForTest(
    Core::IMapDocumentView &target, const Domain::ChunkedMap &source,
    const Services::MapMergeService::MergeOptions &options = {},
    Domain::History::HistoryManager *history = nullptr) {
  auto result = std::make_shared<Services::MapMergeService::MergeResult>();
  auto task = Services::MapMergeService::createMergeTask({
      .target = &target,
      .source = std::shared_ptr<const Domain::ChunkedMap>(
          std::shared_ptr<void>{}, &source),
      .options = options,
      .history = history,
      .result = result,
  });
  (void)Core::Jobs::runTaskSynchronously(*task);
  return *result;
}

} // namespace MapEditor::TestSupport
