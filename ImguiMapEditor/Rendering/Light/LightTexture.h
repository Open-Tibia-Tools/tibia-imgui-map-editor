#pragma once

#include "Rendering/Core/GLHandle.h"
#include <cstdint>
#include <glm/vec2.hpp>
#include <vector>

namespace MapEditor {
namespace Rendering {

/**
 * Manages the light map GPU texture with monotonic 256-aligned backing storage
 * to avoid glTexImage2D reallocations during zoom changes and support dirty
 * sub-rectangle uploads during brush edits.
 */
class LightTexture {
public:
  LightTexture();
  ~LightTexture();

  LightTexture(const LightTexture &) = delete;
  LightTexture &operator=(const LightTexture &) = delete;

  bool initialize();

  void upload(const std::vector<uint8_t> &buffer, int width, int height);
  void uploadSubRect(const uint8_t *rgba_data, int x, int y, int w, int h);

  uint32_t getTextureId() const { return texture_.get(); }
  int getWidth() const { return width_; }
  int getHeight() const { return height_; }
  int getAllocWidth() const { return alloc_width_; }
  int getAllocHeight() const { return alloc_height_; }

  glm::vec2 getUvScale() const {
    if (alloc_width_ <= 0 || alloc_height_ <= 0) {
      return {1.0f, 1.0f};
    }
    return {static_cast<float>(width_) / static_cast<float>(alloc_width_),
            static_cast<float>(height_) / static_cast<float>(alloc_height_)};
  }

  glm::vec2 getUvMin() const {
    if (alloc_width_ <= 0 || alloc_height_ <= 0) {
      return {0.0f, 0.0f};
    }
    return {0.5f / static_cast<float>(alloc_width_),
            0.5f / static_cast<float>(alloc_height_)};
  }

  glm::vec2 getUvMax() const {
    if (alloc_width_ <= 0 || alloc_height_ <= 0 || width_ <= 0 || height_ <= 0) {
      return {1.0f, 1.0f};
    }
    return {(static_cast<float>(width_) - 0.5f) / static_cast<float>(alloc_width_),
            (static_cast<float>(height_) - 0.5f) / static_cast<float>(alloc_height_)};
  }

private:
  DeferredTextureHandle texture_;
  int width_ = 0;
  int height_ = 0;
  int alloc_width_ = 0;
  int alloc_height_ = 0;
  bool initialized_ = false;
};

} // namespace Rendering
} // namespace MapEditor
