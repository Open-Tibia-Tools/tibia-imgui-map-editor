#pragma once

#include "Platform/IWindow.h"

struct SDL_Window;

namespace MapEditor::Platform {

/**
 * Native SDL3 implementation of IWindow for SDL_GPU rendering.
 */
class SdlWindow final : public IWindow {
public:
    SdlWindow() = default;
    ~SdlWindow() override;

    SdlWindow(const SdlWindow&) = delete;
    SdlWindow& operator=(const SdlWindow&) = delete;
    SdlWindow(SdlWindow&&) = delete;
    SdlWindow& operator=(SdlWindow&&) = delete;

    bool initialize(int width, int height, const char* title) override;
    void shutdown() override;

    void pollEvents() override;
    [[nodiscard]] bool shouldClose() const override;

    void getSize(int& width, int& height) const override;
    void getFramebufferSize(int& width, int& height) const override;
    [[nodiscard]] float getDisplayScale() const override;
    [[nodiscard]] float getPixelDensity() const override;

    [[nodiscard]] void* getNativeHandle() const override { return window_; }
    [[nodiscard]] SDL_Window* getSdlWindow() const noexcept { return window_; }

    [[nodiscard]] bool isMaximized() const;
    void setMaximized(bool maximized);

private:
    bool initializeSDL(int width, int height, const char* title);

    SDL_Window* window_ = nullptr;
    bool sdl_video_initialized_ = false;
    bool should_close_ = false;
};

} // namespace MapEditor::Platform
