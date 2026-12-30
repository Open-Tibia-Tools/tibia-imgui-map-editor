#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <string_view>

namespace MapEditor::Utils {

/**
 * Walk backward from `index` to the nearest UTF-8 codepoint boundary so
 * slicing `text.substr(0, result)` never cuts inside a multi-byte sequence.
 */
[[nodiscard]] constexpr size_t
utf8PrevCharBoundary(std::string_view text, size_t index) noexcept {
  if (index >= text.size()) {
    return text.size();
  }
  while (index > 0u &&
         (static_cast<unsigned char>(text[index]) & 0xC0u) == 0x80u) {
    --index;
  }
  return index;
}

/**
 * Walk forward from `index` to the nearest UTF-8 codepoint boundary so
 * slicing `text.substr(result)` never begins inside a multi-byte sequence.
 */
[[nodiscard]] constexpr size_t
utf8NextCharBoundary(std::string_view text, size_t index) noexcept {
  if (index > text.size()) {
    return text.size();
  }
  while (index < text.size() &&
         (static_cast<unsigned char>(text[index]) & 0xC0u) == 0x80u) {
    ++index;
  }
  return index;
}

template <size_t N>
void copyTruncate(std::array<char, N> &destination, std::string_view source) {
  static_assert(N > 0, "Destination buffer must not be empty.");

  size_t copyLength = std::min(source.size(), N - 1);
  if (copyLength < source.size()) {
    copyLength = utf8PrevCharBoundary(source, copyLength);
  }
  if (copyLength > 0) {
    std::memcpy(destination.data(), source.data(), copyLength);
  }
  destination[copyLength] = '\0';
}

} // namespace MapEditor::Utils
