#include "Services/Properties/PositionParser.h"

#include "Core/Config.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PositionUtils.h"
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace MapEditor::Services::Properties {

namespace {

constexpr size_t kMaxInputBytes = 4096u;

[[nodiscard]] constexpr bool isAsciiDigit(char ch) noexcept {
  return ch >= '0' && ch <= '9';
}

[[nodiscard]] constexpr bool isIdentChar(char ch) noexcept {
  return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
         isAsciiDigit(ch) || ch == '_';
}

[[nodiscard]] constexpr bool isTupleSeparator(char ch) noexcept {
  return ch == ',' || ch == ';' || ch == '/';
}

[[nodiscard]] std::optional<int64_t>
parseSignedIntAt(std::string_view text, size_t &pos) noexcept {
  while (pos < text.size() && Utils::isAsciiSpace(text[pos])) {
    ++pos;
  }
  if (pos >= text.size()) {
    return std::nullopt;
  }

  size_t start = pos;
  if (text[start] == '+') {
    ++start;
  }
  if (start >= text.size()) {
    return std::nullopt;
  }

  const char *begin = text.data() + start;
  const char *end = text.data() + text.size();
  int64_t value = 0;
  const auto [ptr, ec] = std::from_chars(begin, end, value);
  if (ec != std::errc{} || ptr == begin) {
    return std::nullopt;
  }

  pos = static_cast<size_t>(ptr - text.data());
  return value;
}

[[nodiscard]] std::optional<Domain::Position>
validatePosition(int64_t x, int64_t y, int64_t z,
                 const PositionParseOptions &options) noexcept {
  if (x < 0 || y < 0 || x > Config::Map::MAX_SIZE ||
      y > Config::Map::MAX_SIZE) {
    return std::nullopt;
  }
  if (!Utils::isWithinMapBounds(options.max_width, options.max_height, x, y,
                                z)) {
    return std::nullopt;
  }
  return Domain::Position{static_cast<int32_t>(x), static_cast<int32_t>(y),
                          static_cast<int16_t>(z)};
}

[[nodiscard]] std::optional<Domain::Position>
tryParseKeyed(std::string_view text,
              const PositionParseOptions &options) noexcept {
  std::optional<int64_t> x;
  std::optional<int64_t> y;
  std::optional<int64_t> z;

  size_t i = 0;
  while (i < text.size()) {
    const char ch = text[i];
    if (ch == '}') {
      // Closing a nested table before all three coordinates were found:
      // discard partial keys so the next nested table starts clean.
      if (!x || !y || !z) {
        x.reset();
        y.reset();
        z.reset();
      }
      ++i;
      continue;
    }

    char quote = '\0';
    size_t key_pos = i;
    if (ch == '"' || ch == '\'') {
      quote = ch;
      key_pos = i + 1;
    } else if (i > 0 && isIdentChar(text[i - 1])) {
      ++i;
      continue;
    }

    if (key_pos >= text.size()) {
      break;
    }

    const char lower = Utils::toLowerAsciiChar(text[key_pos]);
    if (lower != 'x' && lower != 'y' && lower != 'z') {
      ++i;
      continue;
    }

    size_t cursor = key_pos + 1;
    if (quote != '\0') {
      if (cursor >= text.size() || text[cursor] != quote) {
        ++i;
        continue;
      }
      ++cursor;
    } else if (cursor < text.size() && isIdentChar(text[cursor])) {
      ++i;
      continue;
    }

    while (cursor < text.size() && Utils::isAsciiSpace(text[cursor])) {
      ++cursor;
    }
    if (cursor >= text.size() || (text[cursor] != '=' && text[cursor] != ':')) {
      ++i;
      continue;
    }
    ++cursor;

    const auto parsed = parseSignedIntAt(text, cursor);
    if (!parsed.has_value()) {
      ++i;
      continue;
    }

    if (lower == 'x' && !x.has_value()) {
      x = *parsed;
    } else if (lower == 'y' && !y.has_value()) {
      y = *parsed;
    } else if (lower == 'z' && !z.has_value()) {
      z = *parsed;
    }

    if (x.has_value() && y.has_value() && z.has_value()) {
      return validatePosition(*x, *y, *z, options);
    }

    i = cursor;
  }

  return std::nullopt;
}

[[nodiscard]] bool isRangeBoundary(std::string_view rest) noexcept {
  rest = Utils::trimAsciiWhitespace(rest);
  if (rest.empty()) {
    return true;
  }
  if (rest.front() == '-' || rest.front() == '|' || rest.front() == '~') {
    return true;
  }
  if (rest.starts_with("..") || rest.starts_with("->")) {
    return true;
  }
  if (Utils::startsWithInsensitive(rest, "to") &&
      (rest.size() == 2 || !isIdentChar(rest[2]))) {
    return true;
  }
  return false;
}

[[nodiscard]] std::optional<Domain::Position>
tryParseThreeNumbers(std::string_view text, const PositionParseOptions &options,
                     bool allow_range_tail) noexcept {
  text = Utils::trimAsciiWhitespace(text);
  if (text.empty()) {
    return std::nullopt;
  }

  std::array<int64_t, 3> coords{};
  size_t pos = 0;
  for (size_t idx = 0; idx < 3; ++idx) {
    const auto val = parseSignedIntAt(text, pos);
    if (!val.has_value()) {
      return std::nullopt;
    }
    coords[idx] = *val;

    if (idx < 2) {
      const size_t before_sep = pos;
      while (pos < text.size() && Utils::isAsciiSpace(text[pos])) {
        ++pos;
      }
      bool consumed_sep = (pos > before_sep);
      if (pos < text.size() && isTupleSeparator(text[pos])) {
        ++pos;
        consumed_sep = true;
      }
      if (!consumed_sep) {
        return std::nullopt;
      }
    }
  }

  const std::string_view tail = Utils::trimAsciiWhitespace(text.substr(pos));
  if (!tail.empty()) {
    if (!allow_range_tail || !isRangeBoundary(tail)) {
      return std::nullopt;
    }
  }

  return validatePosition(coords[0], coords[1], coords[2], options);
}

[[nodiscard]] constexpr char matchingClose(char open) noexcept {
  switch (open) {
  case '(':
    return ')';
  case '[':
    return ']';
  case '{':
    return '}';
  default:
    return '\0';
  }
}

[[nodiscard]] std::optional<Domain::Position>
tryParseBracketedTuple(std::string_view text,
                       const PositionParseOptions &options) noexcept {
  // Scan for the first innermost (...), [...], or {...} span holding a 3-tuple.
  // Handles Position(x,y,z), (x,y,z), [x,y,z], {x,y,z}, {{x,y,z},{x2,y2,z2}},
  // and fromPos = Position(x,y,z), toPos = Position(x2,y2,z2).
  for (size_t i = 0; i < text.size(); ++i) {
    const char close = matchingClose(text[i]);
    if (close == '\0') {
      continue;
    }
    const size_t close_pos = text.find(close, i + 1);
    if (close_pos == std::string_view::npos) {
      continue;
    }
    const std::string_view inner = text.substr(i + 1, close_pos - i - 1);
    if (inner.find('(') != std::string_view::npos ||
        inner.find('[') != std::string_view::npos ||
        inner.find('{') != std::string_view::npos) {
      continue; // Not an innermost group; let outer loop step into nested group
    }
    if (auto pos = tryParseThreeNumbers(inner, options, false)) {
      return pos;
    }
  }
  return std::nullopt;
}

} // namespace

std::optional<Domain::Position>
parsePositionString(std::string_view input,
                    PositionParseOptions options) noexcept {
  input = Utils::trimAsciiWhitespace(input);
  if (input.empty() || input.size() > kMaxInputBytes) {
    return std::nullopt;
  }

  // Pass 1: Keyed formats (Lua {x=,y=,z=}, JSON {"x":,"y":,"z":}, keyed ranges)
  if (auto keyed = tryParseKeyed(input, options)) {
    return keyed;
  }

  // Pass 2: Bracketed / function / nested range tuples
  // e.g. Position(100,200,7), (100,200,7), [100,200,7], {{100,200,7},{110,210,7}}
  if (auto bracketed = tryParseBracketedTuple(input, options)) {
    return bracketed;
  }

  // Pass 3: Bare CSV / semicolon / slash / space-separated coordinates (or range)
  return tryParseThreeNumbers(input, options, true);
}

} // namespace MapEditor::Services::Properties
