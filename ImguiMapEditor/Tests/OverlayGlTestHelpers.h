#pragma once

#include <glad/glad.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include "IO/ISpriteSource.h"
#include <algorithm>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace OverlayGlTests {

inline void requireCheck(bool cond, std::string_view msg) {
  if (!cond) {
    throw std::runtime_error(std::string(msg));
  }
}

struct GlGuard {
  GLFWwindow *win = nullptr;
  explicit GlGuard(const char *windowTitle = "SilhouetteOverlayGlTests") {
    if (!glfwInit()) {
      throw std::runtime_error("glfwInit failed");
    }
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 5);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    win = glfwCreateWindow(128, 128, windowTitle, nullptr, nullptr);
    if (!win) {
      glfwDefaultWindowHints();
      glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
      win = glfwCreateWindow(128, 128, windowTitle, nullptr, nullptr);
    }
    if (!win) {
      glfwTerminate();
      throw std::runtime_error("glfwCreateWindow failed");
    }
    glfwMakeContextCurrent(win);
    if (!gladLoadGLLoader(reinterpret_cast<GLADloadproc>(glfwGetProcAddress))) {
      glfwDestroyWindow(win);
      glfwTerminate();
      throw std::runtime_error("gladLoadGLLoader failed");
    }
  }
  ~GlGuard() {
    if (win) {
      glfwDestroyWindow(win);
    }
    glfwTerminate();
  }
  GlGuard(const GlGuard &) = delete;
  GlGuard &operator=(const GlGuard &) = delete;
};

struct OffscreenFbo {
  GLuint fbo = 0;
  GLuint tex = 0;
  int w = 0;
  int h = 0;

  OffscreenFbo(int width, int height) : w(width), h(height) {
    glGenFramebuffers(1, &fbo);
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                 nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                           tex, 0);
  }
  ~OffscreenFbo() {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (tex) {
      glDeleteTextures(1, &tex);
    }
    if (fbo) {
      glDeleteFramebuffers(1, &fbo);
    }
  }
  OffscreenFbo(const OffscreenFbo &) = delete;
  OffscreenFbo &operator=(const OffscreenFbo &) = delete;

  void clear(float r, float g, float b, float a) const {
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, w, h);
    glClearColor(r, g, b, a);
    glClear(GL_COLOR_BUFFER_BIT);
  }

  std::vector<uint8_t> readRgba() const {
    std::vector<uint8_t> buf(static_cast<size_t>(w) * static_cast<size_t>(h) *
                             4u);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, buf.data());
    return buf;
  }
};

struct SolidSpriteSource final : public MapEditor::IO::ISpriteSource {
  std::unordered_map<uint32_t, MapEditor::IO::DecodedSprite> sprites;
  uint32_t max_id = 0;

  void add(uint32_t id, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    MapEditor::IO::DecodedSprite sp;
    sp.width = 32;
    sp.height = 32;
    sp.rgba_data.resize(32u * 32u * 4u);
    for (size_t i = 0; i < 32u * 32u; ++i) {
      sp.rgba_data[i * 4 + 0] = r;
      sp.rgba_data[i * 4 + 1] = g;
      sp.rgba_data[i * 4 + 2] = b;
      sp.rgba_data[i * 4 + 3] = a;
    }
    sprites[id] = std::move(sp);
    max_id = std::max(max_id, id);
  }

  uint32_t getSpriteCount() const override { return max_id; }
  uint32_t getSignature() const override { return 0xABCDu; }
  bool isTransparent() const override { return true; }
  std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t) const override {
    return {32u, 32u};
  }
  std::optional<MapEditor::IO::DecodedSprite>
  loadDecodedSprite(uint32_t id) override {
    auto it = sprites.find(id);
    return it == sprites.end()
               ? std::nullopt
               : std::optional<MapEditor::IO::DecodedSprite>(it->second);
  }
};

} // namespace OverlayGlTests
