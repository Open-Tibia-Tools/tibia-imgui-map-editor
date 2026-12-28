#pragma once

#include <cstdint>

namespace MapEditor::Core {

/**
 * Opaque backend-agnostic GPU texture handle replacing raw GLuint and
 * ImTextureID integer/pointer casts across Core, Rendering, Presentation, and
 * UI layers.
 */
struct TextureHandle {
  uint64_t raw = 0;

  [[nodiscard]] constexpr bool isValid() const noexcept { return raw != 0; }
  [[nodiscard]] explicit constexpr operator bool() const noexcept {
    return raw != 0;
  }

  [[nodiscard]] static constexpr TextureHandle fromUint(uint64_t v) noexcept {
    return TextureHandle{v};
  }

  [[nodiscard]] static TextureHandle fromPtr(const void *p) noexcept {
    return TextureHandle{reinterpret_cast<uintptr_t>(p)};
  }

  [[nodiscard]] constexpr uint32_t asUint32() const noexcept {
    return static_cast<uint32_t>(raw);
  }

  constexpr bool operator==(const TextureHandle &) const noexcept = default;
};

} // namespace MapEditor::Core
