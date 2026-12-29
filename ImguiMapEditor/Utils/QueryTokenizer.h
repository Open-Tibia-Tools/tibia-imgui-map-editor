#pragma once

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "Utils/AsciiStringUtils.h"

namespace MapEditor::Utils {

struct QueryToken {
  std::string value;
  std::optional<uint32_t> numeric_value;
  bool numeric = false;
  bool prefix_wildcard = false;
  bool suffix_wildcard = false;
};

[[nodiscard]] inline constexpr bool isAsciiDigit(char ch) noexcept {
  return ch >= '0' && ch <= '9';
}

[[nodiscard]] inline constexpr bool isAsciiAlnum(char ch) noexcept {
  return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
         isAsciiDigit(ch);
}

[[nodiscard]] inline std::string_view
trimQueryTokenPunctuation(std::string_view value) noexcept {
  while (!value.empty() && !isAsciiAlnum(value.front()) &&
         value.front() != '*') {
    value.remove_prefix(1);
  }
  while (!value.empty() && !isAsciiAlnum(value.back()) &&
         value.back() != '*') {
    value.remove_suffix(1);
  }
  return value;
}

[[nodiscard]] inline std::optional<uint32_t>
parseUnsigned32(std::string_view text) noexcept {
  if (text.empty()) {
    return std::nullopt;
  }
  uint32_t value = 0;
  const char *begin = text.data();
  const char *end = begin + text.size();
  const auto [ptr, ec] = std::from_chars(begin, end, value);
  return (ec == std::errc{} && ptr == end) ? std::optional<uint32_t>{value}
                                           : std::nullopt;
}

[[nodiscard]] inline std::vector<QueryToken>
parseQueryTokens(std::string_view lower_text) {
  std::vector<QueryToken> tokens;
  size_t cursor = 0;

  while (cursor < lower_text.size()) {
    while (cursor < lower_text.size() && isAsciiSpace(lower_text[cursor])) {
      ++cursor;
    }
    if (cursor >= lower_text.size()) {
      break;
    }

    size_t next = cursor;
    while (next < lower_text.size() && !isAsciiSpace(lower_text[next])) {
      ++next;
    }

    std::string_view raw =
        trimQueryTokenPunctuation(lower_text.substr(cursor, next - cursor));
    cursor = next;
    if (raw.empty()) {
      continue;
    }

    QueryToken token;
    token.prefix_wildcard = raw.starts_with('*');
    token.suffix_wildcard = raw.ends_with('*');
    if (token.prefix_wildcard) {
      raw.remove_prefix(1);
    }
    if (token.suffix_wildcard && !raw.empty()) {
      raw.remove_suffix(1);
    }

    token.value.reserve(raw.size());
    bool all_digits = true;
    for (const char ch : raw) {
      if (isAsciiAlnum(ch)) {
        token.value.push_back(ch);
        all_digits = all_digits && isAsciiDigit(ch);
      }
    }
    if (token.value.empty()) {
      continue;
    }

    token.numeric = all_digits;
    if (token.numeric) {
      token.numeric_value = parseUnsigned32(token.value);
    }
    tokens.push_back(std::move(token));
  }
  return tokens;
}

[[nodiscard]] inline int
scoreQueryTokenAgainstTerm(const QueryToken &token,
                           std::string_view term) noexcept {
  if (term.empty()) {
    return -1;
  }
  if (token.value == term) {
    return 0;
  }
  if (token.prefix_wildcard && token.suffix_wildcard) {
    return (term.find(token.value) != std::string_view::npos)
               ? 30 + static_cast<int>(term.size() - token.value.size())
               : -1;
  }
  if (token.suffix_wildcard || (!token.numeric && !token.prefix_wildcard)) {
    return term.starts_with(token.value)
               ? 10 + static_cast<int>(term.size() - token.value.size())
               : -1;
  }
  if (token.prefix_wildcard) {
    return term.ends_with(token.value)
               ? 20 + static_cast<int>(term.size() - token.value.size())
               : -1;
  }
  return -1;
}

[[nodiscard]] inline int
scoreNumericQueryTokenAgainstId(const QueryToken &token,
                                uint32_t id) noexcept {
  if (id == 0) {
    return -1;
  }
  if (!token.prefix_wildcard && !token.suffix_wildcard) {
    return (token.numeric_value.has_value() && *token.numeric_value == id) ? 0
                                                                           : -1;
  }
  std::array<char, 16> buf{};
  const auto [ptr, ec] = std::to_chars(buf.data(), buf.data() + buf.size(), id);
  if (ec != std::errc{}) {
    return -1;
  }
  const std::string_view id_sv(buf.data(), static_cast<size_t>(ptr - buf.data()));
  return scoreQueryTokenAgainstTerm(token, id_sv);
}

} // namespace MapEditor::Utils
