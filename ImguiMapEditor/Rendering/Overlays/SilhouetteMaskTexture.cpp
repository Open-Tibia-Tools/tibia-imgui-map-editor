#include "Rendering/Overlays/SilhouetteMaskTexture.h"

#include <algorithm>
#include <glad/glad.h>

namespace MapEditor::Rendering {

bool SilhouetteMaskTexture::uploadMask(int width, int height,
                                       const uint8_t *packed_r8,
                                       uint64_t revision) {
  if (width <= 0 || height <= 0 || !packed_r8) {
    return false;
  }
  if (glGenTextures == nullptr || glBindTexture == nullptr ||
      glTexImage2D == nullptr || glTexSubImage2D == nullptr ||
      glTexParameteri == nullptr || glPixelStorei == nullptr ||
      glGetIntegerv == nullptr || glActiveTexture == nullptr) {
    return false;
  }
  if (revision != 0u && revision == revision_ && width == width_ &&
      height == height_ && tex_.isValid()) {
    return true;
  }

  const bool created_tex = !tex_.isValid();
  if (created_tex) {
    tex_.create();
    if (!tex_.isValid()) {
      return false;
    }
  }

  GLint prev_unpack_align = 4;
  glGetIntegerv(GL_UNPACK_ALIGNMENT, &prev_unpack_align);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, tex_.get());
  if (created_tex) {
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  }

  if (width > alloc_width_ || height > alloc_height_) {
    alloc_width_ = (std::max(width, alloc_width_) + 255) & ~255;
    alloc_height_ = (std::max(height, alloc_height_) + 255) & ~255;
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, alloc_width_, alloc_height_, 0,
                 GL_RED, GL_UNSIGNED_BYTE, nullptr);
  }
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RED,
                  GL_UNSIGNED_BYTE, packed_r8);

  width_ = width;
  height_ = height;
  revision_ = revision;

  glBindTexture(GL_TEXTURE_2D, 0);
  glPixelStorei(GL_UNPACK_ALIGNMENT, prev_unpack_align);
  return true;
}

void SilhouetteMaskTexture::reset() noexcept {
  tex_.reset();
  width_ = 0;
  height_ = 0;
  alloc_width_ = 0;
  alloc_height_ = 0;
  revision_ = 0;
}

} // namespace MapEditor::Rendering
