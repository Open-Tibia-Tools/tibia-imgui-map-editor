#pragma once

#include <cstddef>
#include <cstdint>

namespace MapEditor::Rendering {

[[nodiscard]] inline const void *glByteOffset(size_t bytes) noexcept {
  return reinterpret_cast<const void *>(static_cast<uintptr_t>(bytes));
}

} // namespace MapEditor::Rendering
