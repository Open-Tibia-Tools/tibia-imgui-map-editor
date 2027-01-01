#pragma once

#include "Core/TextureHandle.h"
#include <cstdint>

namespace MapEditor::Core {

struct UiTextureRegion {
  TextureHandle texture{};
  uint16_t width = 0;
  uint16_t height = 0;
  float u0 = 0.0f;
  float v0 = 0.0f;
  float u1 = 1.0f;
  float v1 = 1.0f;

  [[nodiscard]] constexpr bool isValid() const noexcept {
    return texture.isValid() && width > 0u && height > 0u;
  }
  [[nodiscard]] explicit constexpr operator bool() const noexcept {
    return isValid();
  }
  constexpr bool operator==(const UiTextureRegion &) const noexcept = default;
};

} // namespace MapEditor::Core
