#pragma once

#include <string>
#include <string_view>

struct SDL_Window;

namespace MapEditor::Platform {

/**
 * Native SDL3 window wrapper for SDL_GPU rendering.
 */
class SdlWindow final {
public:
    SdlWindow() = default;
    ~SdlWindow();

    SdlWindow(const SdlWindow&) = delete;
    SdlWindow& operator=(const SdlWindow&) = delete;
    SdlWindow(SdlWindow&&) = delete;
    SdlWindow& operator=(SdlWindow&&) = delete;

    bool initialize(int width, int height, const char* title);
    void shutdown();

    void pollEvents();
    [[nodiscard]] bool consumeWindowCloseRequest() noexcept;
    [[nodiscard]] bool consumeQuitRequest() noexcept;
    [[nodiscard]] bool consumeCloseRequest() noexcept;
    [[nodiscard]] bool isWindowDestroyed() const noexcept { return window_ == nullptr; }
    void setTitle(std::string_view title);
    [[nodiscard]] const std::string& getTitle() const noexcept { return cached_title_; }

    void getSize(int& width, int& height) const;
    [[nodiscard]] float getDisplayScale() const;
    [[nodiscard]] float getPixelDensity() const;

    [[nodiscard]] SDL_Window* getNativeHandle() const noexcept { return window_; }

    [[nodiscard]] bool isMaximized() const;
    void setMaximized(bool maximized);

private:
    bool initializeSDL(int width, int height, const char* title);

    SDL_Window* window_ = nullptr;
    bool sdl_video_initialized_ = false;
    bool window_close_requested_ = false;
    bool quit_requested_ = false;
    std::string cached_title_;
};

} // namespace MapEditor::Platform
