#pragma once

#include <cstddef>
#include <span>
#include <string_view>

namespace MapEditor::Utils {

[[nodiscard]] inline constexpr char toLowerAsciiChar(char ch) noexcept {
  return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
}

[[nodiscard]] inline constexpr bool isAsciiSpace(char ch) noexcept {
  return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f' ||
         ch == '\v';
}

[[nodiscard]] inline std::string_view
trimAsciiWhitespace(std::string_view value) noexcept {
  while (!value.empty() && isAsciiSpace(value.front())) {
    value.remove_prefix(1);
  }
  while (!value.empty() && isAsciiSpace(value.back())) {
    value.remove_suffix(1);
  }
  return value;
}

[[nodiscard]] inline bool
equalsIgnoreCaseAscii(std::string_view lhs, std::string_view rhs) noexcept {
  if (lhs.size() != rhs.size()) {
    return false;
  }
  for (size_t i = 0; i < lhs.size(); ++i) {
    if (toLowerAsciiChar(lhs[i]) != toLowerAsciiChar(rhs[i])) {
      return false;
    }
  }
  return true;
}

[[nodiscard]] inline bool toLowerAsciiInto(std::string_view input,
                                           std::span<char> buffer,
                                           std::string_view &out) noexcept {
  if (input.size() > buffer.size()) {
    out = {};
    return false;
  }
  for (size_t i = 0; i < input.size(); ++i) {
    buffer[i] = toLowerAsciiChar(input[i]);
  }
  out = std::string_view(buffer.data(), input.size());
  return true;
}

} // namespace MapEditor::Utils
