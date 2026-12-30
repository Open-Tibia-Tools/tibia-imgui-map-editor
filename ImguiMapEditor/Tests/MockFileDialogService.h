#pragma once

#include "Core/IFileDialogService.h"
#include <deque>
#include <filesystem>
#include <stdexcept>
#include <utility>
#include <vector>

namespace MapEditor::TestSupport {

/**
 * Shared configurable mock IFileDialogService for unit and UI tests.
 *
 * Dispatch modes:
 * - QueuedDrain (default): queues callbacks and invokes them on
 *   drainMainThreadCallbacks(), matching SdlFileDialogService.
 * - Immediate: invokes callbacks synchronously inside show*Dialog().
 * - ManualResolve: buffers requests in pending_opens / pending_saves /
 *   pending_folders until the test calls resolveNextOpen/Save/Folder().
 */
class MockFileDialogService final : public Core::IFileDialogService {
public:
  enum class DispatchMode {
    QueuedDrain,
    Immediate,
    ManualResolve,
  };

  struct PendingOpen {
    Core::OpenFileDialogOptions options;
    Core::FileDialogOwnerToken owner;
    Callback callback;
  };

  struct PendingSave {
    Core::SaveFileDialogOptions options;
    Core::FileDialogOwnerToken owner;
    Callback callback;
  };

  struct PendingFolder {
    Core::OpenFolderDialogOptions options;
    Core::FileDialogOwnerToken owner;
    Callback callback;
  };

  explicit MockFileDialogService(
      DispatchMode mode = DispatchMode::QueuedDrain) noexcept
      : dispatch_mode_(mode) {}

  void setDispatchMode(DispatchMode mode) noexcept { dispatch_mode_ = mode; }

  void setNextOpenPath(const std::filesystem::path &path) {
    next_open_result = makePathResult(path);
  }
  void setNextSavePath(const std::filesystem::path &path) {
    next_save_result = makePathResult(path);
  }
  void setNextFolderPath(const std::filesystem::path &path) {
    next_folder_result = makePathResult(path);
  }

  void showOpenFileDialog(const Core::OpenFileDialogOptions &options,
                          Core::FileDialogOwnerToken owner,
                          Callback callback) override {
    last_open_options = options;
    ++open_dialog_calls;
    if (dispatch_mode_ == DispatchMode::ManualResolve) {
      pending_opens.push_back(
          PendingOpen{options, std::move(owner), std::move(callback)});
      return;
    }
    const auto res = consumeResult(queued_open_results, next_open_result);
    dispatchOrQueue(std::move(owner), std::move(callback), res);
  }

  void showSaveFileDialog(const Core::SaveFileDialogOptions &options,
                          Core::FileDialogOwnerToken owner,
                          Callback callback) override {
    last_save_options = options;
    ++save_dialog_calls;
    if (dispatch_mode_ == DispatchMode::ManualResolve) {
      pending_saves.push_back(
          PendingSave{options, std::move(owner), std::move(callback)});
      return;
    }
    const auto res = consumeResult(queued_save_results, next_save_result);
    dispatchOrQueue(std::move(owner), std::move(callback), res);
  }

  void showOpenFolderDialog(const Core::OpenFolderDialogOptions &options,
                            Core::FileDialogOwnerToken owner,
                            Callback callback) override {
    last_folder_options = options;
    ++folder_dialog_calls;
    if (dispatch_mode_ == DispatchMode::ManualResolve) {
      pending_folders.push_back(
          PendingFolder{options, std::move(owner), std::move(callback)});
      return;
    }
    const auto res = consumeResult(queued_folder_results, next_folder_result);
    dispatchOrQueue(std::move(owner), std::move(callback), res);
  }

  void drainMainThreadCallbacks() override {
    auto batch = std::move(queued_callbacks_);
    queued_callbacks_.clear();
    for (auto &item : batch) {
      if (item.owner.isAlive() && item.callback) {
        item.callback(item.result);
      }
    }
  }

  void resolveNextOpen(const Core::FileDialogResult &result) {
    resolveNext(pending_opens, result, "Expected a pending open dialog");
  }

  void resolveNextSave(const Core::FileDialogResult &result) {
    resolveNext(pending_saves, result, "Expected a pending save dialog");
  }

  void resolveNextFolder(const Core::FileDialogResult &result) {
    resolveNext(pending_folders, result, "Expected a pending folder dialog");
  }

  Core::FileDialogResult next_open_result{};
  Core::FileDialogResult next_save_result{};
  Core::FileDialogResult next_folder_result{};

  std::deque<Core::FileDialogResult> queued_open_results;
  std::deque<Core::FileDialogResult> queued_save_results;
  std::deque<Core::FileDialogResult> queued_folder_results;

  Core::OpenFileDialogOptions last_open_options{};
  Core::SaveFileDialogOptions last_save_options{};
  Core::OpenFolderDialogOptions last_folder_options{};

  int open_dialog_calls = 0;
  int save_dialog_calls = 0;
  int folder_dialog_calls = 0;

  std::vector<PendingOpen> pending_opens;
  std::vector<PendingSave> pending_saves;
  std::vector<PendingFolder> pending_folders;

private:
  struct QueuedCallback {
    Core::FileDialogOwnerToken owner;
    Callback callback;
    Core::FileDialogResult result;
  };

  [[nodiscard]] static Core::FileDialogResult
  makePathResult(const std::filesystem::path &path) {
    Core::FileDialogResult res;
    if (!path.empty()) {
      res.outcome = Core::FileDialogOutcome::Selected;
      res.paths.push_back(path);
    }
    return res;
  }

  [[nodiscard]] static Core::FileDialogResult
  consumeResult(std::deque<Core::FileDialogResult> &queue,
                const Core::FileDialogResult &fallback) {
    if (!queue.empty()) {
      auto res = std::move(queue.front());
      queue.pop_front();
      return res;
    }
    return fallback;
  }

  void dispatchOrQueue(Core::FileDialogOwnerToken owner, Callback callback,
                       Core::FileDialogResult result) {
    if (dispatch_mode_ == DispatchMode::Immediate) {
      if (owner.isAlive() && callback) {
        callback(result);
      }
      return;
    }
    queued_callbacks_.push_back(QueuedCallback{
        std::move(owner), std::move(callback), std::move(result)});
  }

  template <typename PendingT>
  static void resolveNext(std::vector<PendingT> &pending,
                          const Core::FileDialogResult &result,
                          const char *empty_msg) {
    if (pending.empty()) {
      throw std::runtime_error(empty_msg);
    }
    auto req = std::move(pending.front());
    pending.erase(pending.begin());
    if (req.owner.isAlive() && req.callback) {
      req.callback(result);
    }
  }

  DispatchMode dispatch_mode_ = DispatchMode::QueuedDrain;
  std::vector<QueuedCallback> queued_callbacks_;
};

} // namespace MapEditor::TestSupport
