#pragma once

#include "Platform/IWindow.h"

struct SDL_Window;
struct SDL_GLContextState;
using SDL_GLContext = SDL_GLContextState*;

namespace MapEditor::Platform {

/**
 * SDL3-based implementation of IWindow (with temporary W2-W3 OpenGL context bridge).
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
    void swapBuffers() override;
    [[nodiscard]] bool shouldClose() const override;

    void getSize(int& width, int& height) const override;
    void getFramebufferSize(int& width, int& height) const override;
    [[nodiscard]] float getDisplayScale() const override;
    [[nodiscard]] float getPixelDensity() const override;

    [[nodiscard]] void* getNativeHandle() const override { return window_; }
    [[nodiscard]] void* getGLContext() const override { return gl_context_; }

    [[nodiscard]] int getGLVersionMajor() const override { return gl_version_major_; }
    [[nodiscard]] int getGLVersionMinor() const override { return gl_version_minor_; }

    [[nodiscard]] bool isMaximized() const;
    void setMaximized(bool maximized);

private:
    bool initializeSDL(int width, int height, const char* title);
    bool initializeOpenGL();

    SDL_Window* window_ = nullptr;
    SDL_GLContext gl_context_ = nullptr;
    int gl_version_major_ = 3;
    int gl_version_minor_ = 3;
    bool sdl_video_initialized_ = false;
    bool should_close_ = false;
};

} // namespace MapEditor::Platform
