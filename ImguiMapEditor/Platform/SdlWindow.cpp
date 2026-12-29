#include "Platform/SdlWindow.h"

#include "Core/Config.h"
#include <glad/glad.h>
#include <SDL3/SDL.h>
#include <cmath>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <spdlog/spdlog.h>

namespace MapEditor::Platform {

namespace {

bool tryCreateGlWindowAndContext(int width, int height, const char* title,
                                 int major, int minor,
                                 SDL_Window*& out_window,
                                 SDL_GLContext& out_context) {
    SDL_GL_ResetAttributes();
#ifdef __APPLE__
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
#else
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, 0);
#endif
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, major);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, minor);

    constexpr SDL_WindowFlags kWindowFlags =
        SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    SDL_Window* win = SDL_CreateWindow(title, width, height, kWindowFlags);
    if (!win) {
        return false;
    }

    SDL_GLContext ctx = SDL_GL_CreateContext(win);
    if (!ctx) {
        SDL_DestroyWindow(win);
        return false;
    }

    out_window = win;
    out_context = ctx;
    return true;
}

} // namespace

SdlWindow::~SdlWindow() {
    shutdown();
}

bool SdlWindow::initialize(int width, int height, const char* title) {
    if (width <= 0) {
        width = Config::Window::DEFAULT_WIDTH;
    }
    if (height <= 0) {
        height = Config::Window::DEFAULT_HEIGHT;
    }

    should_close_ = false;

    if (!initializeSDL(width, height, title)) {
        return false;
    }
    if (!initializeOpenGL()) {
        shutdown();
        return false;
    }
    return true;
}

bool SdlWindow::initializeSDL(int width, int height, const char* title) {
    SDL_SetHint(SDL_HINT_IME_IMPLEMENTED_UI, "0");

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        spdlog::error("Failed to initialize SDL3 video: {}", SDL_GetError());
        return false;
    }
    sdl_video_initialized_ = true;

    spdlog::debug("Attempting to create SDL3 window: {}x{} Title: '{}'",
                  width, height, title ? title : "");

    if (!tryCreateGlWindowAndContext(width, height, title, 4, 6, window_, gl_context_)) {
        spdlog::warn("OpenGL 4.6 not available, falling back to 3.3");
        if (!tryCreateGlWindowAndContext(width, height, title, 3, 3, window_, gl_context_)) {
            spdlog::error("Failed to create SDL3 window/OpenGL context: {}", SDL_GetError());
            shutdown();
            return false;
        }
    }

    if (!SDL_GL_MakeCurrent(window_, gl_context_)) {
        spdlog::error("Failed to make SDL3 OpenGL context current: {}", SDL_GetError());
        shutdown();
        return false;
    }

    if (!SDL_GL_SetSwapInterval(1)) {
        spdlog::warn("Failed to enable VSync via SDL_GL_SetSwapInterval(1): {}", SDL_GetError());
    }

    spdlog::info("SDL3 initialized, window created ({}x{})", width, height);
    return true;
}

bool SdlWindow::initializeOpenGL() {
    if (!gladLoadGLLoader(reinterpret_cast<GLADloadproc>(SDL_GL_GetProcAddress))) {
        spdlog::error("Failed to initialize GLAD");
        return false;
    }

    gl_version_major_ = GLVersion.major;
    gl_version_minor_ = GLVersion.minor;

    spdlog::info("OpenGL {}.{} initialized", gl_version_major_, gl_version_minor_);
    const auto* version_str = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    spdlog::info("GL_VERSION string: {}", version_str ? version_str : "Unknown");

    spdlog::debug("GLAD_GL_VERSION_4_3 = {}", GLAD_GL_VERSION_4_3);
    spdlog::debug("glMultiDrawElementsIndirect = {}",
                  reinterpret_cast<const void*>(glMultiDrawElementsIndirect));

    const auto* renderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    const auto* vendor = reinterpret_cast<const char*>(glGetString(GL_VENDOR));
    spdlog::info("GPU: {} ({})",
                 renderer ? renderer : "Unknown",
                 vendor ? vendor : "Unknown");

    if (gl_version_major_ >= 4) {
        spdlog::info("OpenGL 4.x features available:");
        if (gl_version_major_ > 4 || gl_version_minor_ >= 3) {
            spdlog::info("  - Multi-Draw Indirect (4.3+)");
        }
        if (gl_version_major_ > 4 || gl_version_minor_ >= 4) {
            spdlog::info("  - Persistent Mapped Buffers (4.4+)");
        }
        if (gl_version_major_ > 4 || gl_version_minor_ >= 5) {
            spdlog::info("  - Direct State Access (4.5+)");
        }
    } else {
        spdlog::info("Using OpenGL 3.3 mode");
    }

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    return true;
}

void SdlWindow::shutdown() {
    if (gl_context_) {
        SDL_GL_DestroyContext(gl_context_);
        gl_context_ = nullptr;
    }
    if (window_) {
        SDL_DestroyWindow(window_);
        window_ = nullptr;
    }
    if (sdl_video_initialized_) {
        SDL_Quit();
        sdl_video_initialized_ = false;
    }
}

void SdlWindow::pollEvents() {
    SDL_Event ev{};
    const SDL_WindowID main_window_id = window_ ? SDL_GetWindowID(window_) : 0;
    const bool has_imgui = (ImGui::GetCurrentContext() != nullptr);

    while (SDL_PollEvent(&ev)) {
        if (has_imgui) {
            ImGui_ImplSDL3_ProcessEvent(&ev);
        }
        if (ev.type == SDL_EVENT_QUIT) {
            should_close_ = true;
        } else if (ev.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED &&
                   main_window_id != 0 &&
                   ev.window.windowID == main_window_id) {
            should_close_ = true;
        }
    }
}

void SdlWindow::swapBuffers() {
    if (window_) {
        SDL_GL_SwapWindow(window_);
    }
}

bool SdlWindow::shouldClose() const {
    return !window_ || should_close_;
}

void SdlWindow::getSize(int& width, int& height) const {
    if (!window_ || !SDL_GetWindowSize(window_, &width, &height)) {
        width = 0;
        height = 0;
    }
}

void SdlWindow::getFramebufferSize(int& width, int& height) const {
    if (!window_ || !SDL_GetWindowSizeInPixels(window_, &width, &height)) {
        width = 0;
        height = 0;
    }
}

float SdlWindow::getDisplayScale() const {
    if (!window_) {
        return 1.0f;
    }
    const float scale = SDL_GetWindowDisplayScale(window_);
    return (scale > 0.0f && std::isfinite(scale)) ? scale : 1.0f;
}

float SdlWindow::getPixelDensity() const {
    if (!window_) {
        return 1.0f;
    }
    const float density = SDL_GetWindowPixelDensity(window_);
    return (density > 0.0f && std::isfinite(density)) ? density : 1.0f;
}

bool SdlWindow::isMaximized() const {
    if (!window_) {
        return false;
    }
    return (SDL_GetWindowFlags(window_) & SDL_WINDOW_MAXIMIZED) != 0;
}

void SdlWindow::setMaximized(bool maximized) {
    if (!window_) {
        return;
    }
    if (maximized) {
        SDL_MaximizeWindow(window_);
    } else {
        SDL_RestoreWindow(window_);
    }
}

} // namespace MapEditor::Platform
