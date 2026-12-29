#pragma once

#include <glad/glad.h>
#include <SDL3/SDL.h>
#include <stdexcept>
#include <string>

namespace TestSupport {

class SdlGlTestGuard {
public:
  explicit SdlGlTestGuard(const char *title = "TmeGlTest", int width = 64,
                          int height = 64, int gl_major = 4, int gl_minor = 5,
                          bool allow_fallback = true) {
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
      throw std::runtime_error(
          std::string("SDL_InitSubSystem(VIDEO) failed: ") + SDL_GetError());
    }
    video_initialized_ = true;

    if (!tryCreate(title, width, height, gl_major, gl_minor) &&
        allow_fallback) {
      if (!tryCreate(title, width, height, 3, 3)) {
        tryCreateDefault(title, width, height);
      }
    }

    if (!window_ || !context_) {
      const std::string err = SDL_GetError();
      cleanup();
      throw std::runtime_error(
          "Failed to create headless SDL3 GL window/context: " + err);
    }

    if (!SDL_GL_MakeCurrent(window_, context_)) {
      const std::string err = SDL_GetError();
      cleanup();
      throw std::runtime_error("SDL_GL_MakeCurrent failed: " + err);
    }

    (void)SDL_GL_SetSwapInterval(0);

    if (!gladLoadGLLoader(
            reinterpret_cast<GLADloadproc>(SDL_GL_GetProcAddress))) {
      cleanup();
      throw std::runtime_error("gladLoadGLLoader failed");
    }
  }

  ~SdlGlTestGuard() { cleanup(); }

  SdlGlTestGuard(const SdlGlTestGuard &) = delete;
  SdlGlTestGuard &operator=(const SdlGlTestGuard &) = delete;

  [[nodiscard]] SDL_Window *window() const noexcept { return window_; }
  [[nodiscard]] SDL_GLContext context() const noexcept { return context_; }

private:
  bool tryCreate(const char *title, int width, int height, int major,
                 int minor) {
    SDL_GL_ResetAttributes();
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,
                        SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, major);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, minor);
    window_ = SDL_CreateWindow(title, width, height,
                               SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (!window_) {
      return false;
    }
    context_ = SDL_GL_CreateContext(window_);
    if (!context_) {
      SDL_DestroyWindow(window_);
      window_ = nullptr;
      return false;
    }
    return true;
  }

  bool tryCreateDefault(const char *title, int width, int height) {
    SDL_GL_ResetAttributes();
    window_ = SDL_CreateWindow(title, width, height,
                               SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (!window_) {
      return false;
    }
    context_ = SDL_GL_CreateContext(window_);
    if (!context_) {
      SDL_DestroyWindow(window_);
      window_ = nullptr;
      return false;
    }
    return true;
  }

  void cleanup() noexcept {
    if (context_) {
      SDL_GL_DestroyContext(context_);
      context_ = nullptr;
    }
    if (window_) {
      SDL_DestroyWindow(window_);
      window_ = nullptr;
    }
    if (video_initialized_) {
      SDL_QuitSubSystem(SDL_INIT_VIDEO);
      video_initialized_ = false;
    }
  }

  SDL_Window *window_ = nullptr;
  SDL_GLContext context_ = nullptr;
  bool video_initialized_ = false;
};

} // namespace TestSupport
