#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <string_view>

namespace MapEditor::Utils {

[[nodiscard]] inline constexpr char toLowerAsciiChar(char ch) noexcept {
  return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
}

[[nodiscard]] inline constexpr bool isAsciiSpace(char ch) noexcept {
  return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f' ||
         ch == '\v';
}

[[nodiscard]] inline std::string toLowerAscii(std::string_view value) {
  std::string out;
  out.reserve(value.size());
  for (const char ch : value) {
    out.push_back(toLowerAsciiChar(ch));
  }
  return out;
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

[[nodiscard]] inline std::string_view
trimAscii(std::string_view value) noexcept {
  return trimAsciiWhitespace(value);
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

[[nodiscard]] inline bool equalsInsensitive(std::string_view lhs,
                                            std::string_view rhs) noexcept {
  return equalsIgnoreCaseAscii(lhs, rhs);
}

[[nodiscard]] inline int compareIgnoreCaseAscii(std::string_view a,
                                                std::string_view b) noexcept {
  const size_t minLen = a.size() < b.size() ? a.size() : b.size();
  for (size_t i = 0; i < minLen; ++i) {
    const unsigned char ca =
        static_cast<unsigned char>(toLowerAsciiChar(a[i]));
    const unsigned char cb =
        static_cast<unsigned char>(toLowerAsciiChar(b[i]));
    if (ca != cb) {
      return ca < cb ? -1 : 1;
    }
  }
  if (a.size() != b.size()) {
    return a.size() < b.size() ? -1 : 1;
  }
  return 0;
}

[[nodiscard]] inline int compareInsensitive(std::string_view a,
                                            std::string_view b) noexcept {
  return compareIgnoreCaseAscii(a, b);
}

[[nodiscard]] inline bool containsInsensitive(std::string_view haystack,
                                              std::string_view needle) noexcept {
  if (needle.empty()) {
    return true;
  }
  if (needle.size() > haystack.size()) {
    return false;
  }
  const size_t limit = haystack.size() - needle.size();
  for (size_t i = 0; i <= limit; ++i) {
    size_t j = 0;
    while (j < needle.size() &&
           toLowerAsciiChar(haystack[i + j]) == toLowerAsciiChar(needle[j])) {
      ++j;
    }
    if (j == needle.size()) {
      return true;
    }
  }
  return false;
}

[[nodiscard]] inline bool startsWithInsensitive(std::string_view text,
                                                std::string_view prefix) noexcept {
  if (prefix.size() > text.size()) {
    return false;
  }
  return equalsIgnoreCaseAscii(text.substr(0, prefix.size()), prefix);
}

[[nodiscard]] inline bool endsWithInsensitive(std::string_view text,
                                              std::string_view suffix) noexcept {
  if (suffix.size() > text.size()) {
    return false;
  }
  return equalsIgnoreCaseAscii(text.substr(text.size() - suffix.size()), suffix);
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
