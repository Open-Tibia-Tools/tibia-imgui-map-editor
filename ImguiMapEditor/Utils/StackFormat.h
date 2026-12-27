#pragma once

#include <array>
#include <cstddef>
#include <format>
#include <string_view>
#include <utility>

namespace MapEditor::Utils {

/**
 * Formats into a fixed-size stack buffer with guaranteed null-termination and
 * zero heap allocations. Truncates cleanly if the formatted text exceeds N-1.
 */
template <size_t N, typename... Args>
  requires(N > 0)
[[nodiscard]] inline std::string_view
formatToStack(std::array<char, N> &buf, std::format_string<Args...> fmt,
              Args &&...args) {
  const auto res =
      std::format_to_n(buf.data(), static_cast<std::ptrdiff_t>(N - 1), fmt,
                       std::forward<Args>(args)...);
  const auto len = static_cast<size_t>(res.out - buf.data());
  buf[len] = '\0';
  return std::string_view(buf.data(), len);
}

} // namespace MapEditor::Utils
