#pragma once

#include "Core/IFileDialogService.h"
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::Platform {

class SdlWindow;

/**
 * SDL3-backed non-blocking implementation of Core::IFileDialogService.
 * Uses SDL_ShowOpenFileDialog / SDL_ShowSaveFileDialog / SDL_ShowOpenFolderDialog
 * with parent SDL_Window* and marshals callbacks back to the main thread.
 */
class SdlFileDialogService final : public Core::IFileDialogService {
public:
    SdlFileDialogService();
    ~SdlFileDialogService() override;

    SdlFileDialogService(const SdlFileDialogService&) = delete;
    SdlFileDialogService& operator=(const SdlFileDialogService&) = delete;

    void setWindow(SdlWindow* window) noexcept { window_ = window; }

    void showOpenFileDialog(const Core::OpenFileDialogOptions& options,
                            Core::FileDialogOwnerToken owner,
                            Callback callback) override;

    void showSaveFileDialog(const Core::SaveFileDialogOptions& options,
                            Core::FileDialogOwnerToken owner,
                            Callback callback) override;

    void showOpenFolderDialog(const Core::OpenFolderDialogOptions& options,
                              Core::FileDialogOwnerToken owner,
                              Callback callback) override;

    void drainMainThreadCallbacks() override;

    /**
     * Parse and enqueue an SDL file dialog callback completion for main-thread
     * dispatch via drainMainThreadCallbacks(). Shared by sdlDialogCallback().
     */
    void deliverDialogResult(Core::FileDialogOwnerToken owner,
                             Callback callback,
                             const char* const* filelist,
                             const char* sdl_error = nullptr);

    [[nodiscard]] static std::string normalizeFilterPattern(std::string_view pattern);
    [[nodiscard]] static std::string sanitizeDefaultFilename(std::string_view filename);
    [[nodiscard]] static std::string formatDefaultDirectoryLocation(
        const std::filesystem::path& dir);
    [[nodiscard]] static std::string formatDefaultSaveLocation(
        const std::filesystem::path& default_directory,
        std::string_view default_filename);
    [[nodiscard]] static Core::FileDialogResult parseSdlCallbackResult(
        const char* const* filelist,
        const char* sdl_error);

private:
    struct CompletedDialog {
        Core::FileDialogOwnerToken owner;
        Callback callback;
        Core::FileDialogResult result;
    };

    struct SharedQueue {
        std::mutex mutex;
        std::vector<CompletedDialog> completed;
        bool alive = true;
    };

    struct DialogRequestContext;

    static void deliverToQueue(const std::weak_ptr<SharedQueue>& weak_queue,
                               Core::FileDialogOwnerToken owner,
                               Callback callback,
                               const char* const* filelist,
                               const char* sdl_error);

    static void sdlDialogCallback(void* userdata,
                                  const char* const* filelist,
                                  int filter);

    [[nodiscard]] std::unique_ptr<DialogRequestContext> buildRequestContext(
        const std::vector<Core::FileFilter>& filters,
        std::string default_location,
        Core::FileDialogOwnerToken owner,
        Callback callback) const;

    SdlWindow* window_ = nullptr;
    std::shared_ptr<SharedQueue> queue_;
};

} // namespace MapEditor::Platform
