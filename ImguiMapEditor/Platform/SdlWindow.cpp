#include "Platform/SdlWindow.h"

#include "Core/Config.h"
#include <SDL3/SDL.h>
#include <cmath>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor::Platform {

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

    window_close_requested_ = false;
    quit_requested_ = false;
    return initializeSDL(width, height, title);
}

bool SdlWindow::initializeSDL(int width, int height, const char* title) {
    SDL_SetHint(SDL_HINT_IME_IMPLEMENTED_UI, "0");
    SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0");

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        spdlog::error("Failed to initialize SDL3 video: {}", SDL_GetError());
        return false;
    }
    sdl_video_initialized_ = true;

    spdlog::debug("Attempting to create SDL3 window: {}x{} Title: '{}'",
                  width, height, title ? title : "");

    constexpr SDL_WindowFlags kWindowFlags =
        SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    window_ = SDL_CreateWindow(title, width, height, kWindowFlags);
    if (!window_) {
        spdlog::error("Failed to create SDL3 window: {}", SDL_GetError());
        shutdown();
        return false;
    }

    cached_title_ = title ? title : "";
    spdlog::info("SDL3 initialized, window created ({}x{})", width, height);
    return true;
}

void SdlWindow::shutdown() {
    if (window_) {
        SDL_DestroyWindow(window_);
        window_ = nullptr;
    }
    cached_title_.clear();
    window_close_requested_ = false;
    quit_requested_ = false;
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
            quit_requested_ = true;
        } else if (ev.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED &&
                   main_window_id != 0 &&
                   ev.window.windowID == main_window_id) {
            window_close_requested_ = true;
        }
    }
}

bool SdlWindow::consumeWindowCloseRequest() noexcept {
    return std::exchange(window_close_requested_, false);
}

bool SdlWindow::consumeQuitRequest() noexcept {
    return std::exchange(quit_requested_, false);
}

bool SdlWindow::consumeCloseRequest() noexcept {
    const bool win_close = std::exchange(window_close_requested_, false);
    const bool quit_req = std::exchange(quit_requested_, false);
    return win_close || quit_req;
}

void SdlWindow::setTitle(std::string_view title) {
    if (!window_ || title == cached_title_) {
        return;
    }
    cached_title_.assign(title);
    SDL_SetWindowTitle(window_, cached_title_.c_str());
}

void SdlWindow::getSize(int& width, int& height) const {
    if (!window_ || !SDL_GetWindowSize(window_, &width, &height)) {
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
