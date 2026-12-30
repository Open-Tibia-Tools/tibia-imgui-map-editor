#pragma once

#include "Core/ScopedOwnerToken.h"
#include <cstdint>
#include <filesystem>
#include <functional>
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

using FileDialogOwnerToken = ScopedOwnerToken;
using ScopedFileDialogOwner = ScopedOwner;

struct OpenFileDialogOptions {
    std::vector<FileFilter> filters;
    std::filesystem::path default_directory;
};

struct SaveFileDialogOptions {
    std::vector<FileFilter> filters;
    std::filesystem::path default_directory;
    std::string default_filename;
};

struct OpenFolderDialogOptions {
    std::filesystem::path default_directory;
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
