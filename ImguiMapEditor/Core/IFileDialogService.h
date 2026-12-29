#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace MapEditor::Core {

struct FileFilter {
    std::string name;
    std::string pattern; // Semicolon-separated extensions without dots (e.g. "otbm;map") or "*"
};

enum class FileDialogOutcome : uint8_t {
    Selected,
    Cancelled,
    Error
};

struct FileDialogResult {
    FileDialogOutcome outcome = FileDialogOutcome::Cancelled;
    std::vector<std::filesystem::path> paths;
    std::string error;

    [[nodiscard]] bool isSelected() const noexcept {
        return outcome == FileDialogOutcome::Selected && !paths.empty();
    }

    [[nodiscard]] const std::filesystem::path& firstPath() const noexcept {
        static const std::filesystem::path kEmpty;
        return paths.empty() ? kEmpty : paths.front();
    }
};

/**
 * Weak generation token bound to a ScopedFileDialogOwner.
 * Callbacks bound to an invalidated token are dropped during main-thread drain.
 */
class FileDialogOwnerToken {
public:
    FileDialogOwnerToken() = default;
    FileDialogOwnerToken(std::shared_ptr<const std::atomic<uint64_t>> generation,
                         uint64_t expected_generation) noexcept
        : generation_(std::move(generation))
        , expected_generation_(expected_generation) {}

    [[nodiscard]] bool isAlive() const noexcept {
        const auto ptr = generation_.lock();
        return ptr && ptr->load(std::memory_order_acquire) == expected_generation_;
    }

private:
    std::weak_ptr<const std::atomic<uint64_t>> generation_;
    uint64_t expected_generation_ = 0;
};

/**
 * RAII cancellation owner for async file dialog requests.
 * Destroying or calling cancelPending() invalidates all tokens previously issued
 * by this owner so late OS callbacks never touch destroyed UI forms or tabs.
 */
class ScopedFileDialogOwner {
public:
    ScopedFileDialogOwner()
        : generation_(std::make_shared<std::atomic<uint64_t>>(1)) {}

    ~ScopedFileDialogOwner() {
        cancelPending();
    }

    ScopedFileDialogOwner(const ScopedFileDialogOwner&) = delete;
    ScopedFileDialogOwner& operator=(const ScopedFileDialogOwner&) = delete;
    ScopedFileDialogOwner(ScopedFileDialogOwner&&) = delete;
    ScopedFileDialogOwner& operator=(ScopedFileDialogOwner&&) = delete;

    void cancelPending() noexcept {
        if (generation_) {
            generation_->fetch_add(1, std::memory_order_acq_rel);
        }
    }

    [[nodiscard]] FileDialogOwnerToken token() const noexcept {
        return FileDialogOwnerToken(
            generation_,
            generation_ ? generation_->load(std::memory_order_acquire) : 0);
    }

private:
    std::shared_ptr<std::atomic<uint64_t>> generation_;
};

struct OpenFileDialogOptions {
    std::vector<FileFilter> filters;
    std::filesystem::path default_directory;
    bool allow_many = false;
};

struct SaveFileDialogOptions {
    std::vector<FileFilter> filters;
    std::filesystem::path default_directory;
    std::string default_filename;
    std::filesystem::path default_file_path;
};

struct OpenFolderDialogOptions {
    std::filesystem::path default_directory;
    bool allow_many = false;
};

/**
 * Non-blocking platform file dialog service.
 * Launches OS dialogs asynchronously and dispatches completed callbacks on the
 * main thread via drainMainThreadCallbacks().
 */
class IFileDialogService {
public:
    using Callback = std::function<void(const FileDialogResult&)>;

    virtual ~IFileDialogService() = default;

    virtual void showOpenFileDialog(const OpenFileDialogOptions& options,
                                    FileDialogOwnerToken owner,
                                    Callback callback) = 0;

    virtual void showSaveFileDialog(const SaveFileDialogOptions& options,
                                    FileDialogOwnerToken owner,
                                    Callback callback) = 0;

    virtual void showOpenFolderDialog(const OpenFolderDialogOptions& options,
                                      FileDialogOwnerToken owner,
                                      Callback callback) = 0;

    virtual void drainMainThreadCallbacks() = 0;
};

} // namespace MapEditor::Core
