#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>

namespace MapEditor::Utils {

struct TransparentStringHash {
  using is_transparent = void;

  [[nodiscard]] size_t operator()(std::string_view sv) const noexcept {
    return std::hash<std::string_view>{}(sv);
  }
  [[nodiscard]] size_t operator()(const std::string &s) const noexcept {
    return std::hash<std::string_view>{}(s);
  }
  [[nodiscard]] size_t operator()(const char *s) const noexcept {
    return std::hash<std::string_view>{}(s);
  }
};

using TransparentStringEqual = std::equal_to<>;

} // namespace MapEditor::Utils
