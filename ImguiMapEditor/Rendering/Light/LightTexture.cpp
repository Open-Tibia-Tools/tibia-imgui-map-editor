#include "LightTexture.h"
#include <algorithm>
#include <glad/glad.h>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace Rendering {

namespace {
int alignUp256(int v) { return (v + 255) & ~255; }
} // namespace

LightTexture::LightTexture() = default;

LightTexture::~LightTexture() {
  if (texture_id_ != 0) {
    glDeleteTextures(1, &texture_id_);
    texture_id_ = 0;
  }
}

bool LightTexture::initialize() {
  if (initialized_) {
    return true;
  }

  glGenTextures(1, &texture_id_);
  if (texture_id_ == 0) {
    return false;
  }

  glBindTexture(GL_TEXTURE_2D, texture_id_);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glBindTexture(GL_TEXTURE_2D, 0);

  initialized_ = true;
  return true;
}

void LightTexture::upload(const std::vector<uint8_t> &buffer, int width,
                          int height) {
  if (!initialized_ || texture_id_ == 0) {
    return;
  }
  if (buffer.empty() || width <= 0 || height <= 0) {
    return;
  }

  glBindTexture(GL_TEXTURE_2D, texture_id_);

  if (width > alloc_width_ || height > alloc_height_) {
    alloc_width_ = alignUp256(std::max(width, alloc_width_));
    alloc_height_ = alignUp256(std::max(height, alloc_height_));
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, alloc_width_, alloc_height_, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    spdlog::debug("LightTexture: Backing storage grown to {}x{}", alloc_width_,
                  alloc_height_);
  }

  width_ = width;
  height_ = height;
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA,
                  GL_UNSIGNED_BYTE, buffer.data());

  glBindTexture(GL_TEXTURE_2D, 0);
}

void LightTexture::uploadSubRect(const uint8_t *rgba_data, int x, int y, int w,
                                 int h) {
  if (!initialized_ || texture_id_ == 0 || !rgba_data || w <= 0 || h <= 0) {
    return;
  }
  if (x < 0 || y < 0 || x + w > width_ || y + h > height_) {
    return;
  }

  glBindTexture(GL_TEXTURE_2D, texture_id_);
  glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, w, h, GL_RGBA, GL_UNSIGNED_BYTE,
                  rgba_data);
  glBindTexture(GL_TEXTURE_2D, 0);
}

} // namespace Rendering
} // namespace MapEditor
