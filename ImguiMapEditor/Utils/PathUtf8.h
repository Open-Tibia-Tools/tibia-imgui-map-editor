#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace MapEditor::Utils {

namespace detail {

[[nodiscard]] inline std::string u8ToUtf8String(const std::u8string &u8) {
  std::string out;
  out.reserve(u8.size());
  for (const char8_t ch : u8) {
    out.push_back(static_cast<char>(ch));
  }
  return out;
}

[[nodiscard]] constexpr bool isAsciiPathWhitespace(char ch) noexcept {
  return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

[[nodiscard]] constexpr std::string_view
trimAsciiPathWhitespace(std::string_view sv) noexcept {
  while (!sv.empty() && isAsciiPathWhitespace(sv.front())) {
    sv.remove_prefix(1);
  }
  while (!sv.empty() && isAsciiPathWhitespace(sv.back())) {
    sv.remove_suffix(1);
  }
  return sv;
}

inline void appendUtf8Codepoint(std::string &out, char32_t cp) {
  if (cp < 0x80u) {
    out.push_back(static_cast<char>(cp));
  } else if (cp < 0x800u) {
    out.push_back(static_cast<char>(0xC0u | (cp >> 6u)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
  } else if (cp < 0x10000u) {
    out.push_back(static_cast<char>(0xE0u | (cp >> 12u)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
  } else {
    out.push_back(static_cast<char>(0xF0u | (cp >> 18u)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 12u) & 0x3Fu)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
  }
}

// Complete Windows-1252 (CP-1252) mapping table for bytes 0x80..0x9F.
inline constexpr std::array<char32_t, 32> kWin1252HighControlTable = {
    0x20ACu, 0x0081u, 0x201Au, 0x0192u, 0x201Eu, 0x2026u, 0x2020u, 0x2021u,
    0x02C6u, 0x2030u, 0x0160u, 0x2039u, 0x0152u, 0x008Du, 0x017Du, 0x008Fu,
    0x0090u, 0x2018u, 0x2019u, 0x201Cu, 0x201Du, 0x2022u, 0x2013u, 0x2014u,
    0x02DCu, 0x2122u, 0x0161u, 0x203Au, 0x0153u, 0x009Du, 0x017Eu, 0x0178u,
};

} // namespace detail

/**
 * Return true if `ch` is illegal in a filename on Windows/POSIX (`<>:"/\|?*`
 * or ASCII control characters `0x00..0x1F`). Preserves `;` and UTF-8 bytes.
 */
[[nodiscard]] constexpr bool isOsIllegalFilenameChar(char ch) noexcept {
  const unsigned char u = static_cast<unsigned char>(ch);
  return u < 0x20u || u == 0x7Fu || ch == '<' || ch == '>' || ch == ':' ||
         ch == '"' || ch == '/' || ch == '\\' || ch == '|' || ch == '?' ||
         ch == '*';
}

/**
 * Return true if `name` contains any OS-illegal filename character.
 */
[[nodiscard]] constexpr bool
hasOsIllegalFilenameChar(std::string_view name) noexcept {
  for (const char ch : name) {
    if (isOsIllegalFilenameChar(ch)) {
      return true;
    }
  }
  return false;
}

/**
 * Trim surrounding ASCII whitespace and a single matching pair of double quotes
 * (e.g. Windows Explorer "Copy as path" strings).
 */
[[nodiscard]] constexpr std::string_view
stripSurroundingQuotes(std::string_view input) noexcept {
  std::string_view sv = detail::trimAsciiPathWhitespace(input);
  if (sv.size() >= 2u && sv.front() == '"' && sv.back() == '"') {
    sv.remove_prefix(1);
    sv.remove_suffix(1);
    sv = detail::trimAsciiPathWhitespace(sv);
  }
  return sv;
}

/**
 * Strict RFC 3629 UTF-8 validator (rejects overlong sequences, UTF-16
 * surrogates, truncated sequences, and codepoints above U+10FFFF).
 */
[[nodiscard]] constexpr bool isValidUtf8(std::string_view text) noexcept {
  const size_t n = text.size();
  size_t i = 0;
  while (i < n) {
    const uint8_t b0 = static_cast<uint8_t>(text[i]);
    if (b0 <= 0x7Fu) {
      ++i;
      continue;
    }
    if (b0 >= 0xC2u && b0 <= 0xDFu) {
      if (i + 1u >= n) {
        return false;
      }
      const uint8_t b1 = static_cast<uint8_t>(text[i + 1u]);
      if ((b1 & 0xC0u) != 0x80u) {
        return false;
      }
      i += 2u;
      continue;
    }
    if (b0 >= 0xE0u && b0 <= 0xEFu) {
      if (i + 2u >= n) {
        return false;
      }
      const uint8_t b1 = static_cast<uint8_t>(text[i + 1u]);
      const uint8_t b2 = static_cast<uint8_t>(text[i + 2u]);
      if ((b2 & 0xC0u) != 0x80u) {
        return false;
      }
      if (b0 == 0xE0u) {
        if (b1 < 0xA0u || b1 > 0xBFu) {
          return false;
        }
      } else if (b0 == 0xEDu) {
        if (b1 < 0x80u || b1 > 0x9Fu) {
          return false;
        }
      } else if ((b1 & 0xC0u) != 0x80u) {
        return false;
      }
      i += 3u;
      continue;
    }
    if (b0 >= 0xF0u && b0 <= 0xF4u) {
      if (i + 3u >= n) {
        return false;
      }
      const uint8_t b1 = static_cast<uint8_t>(text[i + 1u]);
      const uint8_t b2 = static_cast<uint8_t>(text[i + 2u]);
      const uint8_t b3 = static_cast<uint8_t>(text[i + 3u]);
      if ((b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u) {
        return false;
      }
      if (b0 == 0xF0u) {
        if (b1 < 0x90u || b1 > 0xBFu) {
          return false;
        }
      } else if (b0 == 0xF4u) {
        if (b1 < 0x80u || b1 > 0x8Fu) {
          return false;
        }
      } else if ((b1 & 0xC0u) != 0x80u) {
        return false;
      }
      i += 4u;
      continue;
    }
    return false;
  }
  return true;
}

/**
 * Convert legacy Windows-1252 (CP-1252) bytes into UTF-8 (handles full
 * 0x80..0x9F table plus 0xA0..0xFF Latin-1 characters such as ç, ã, é, ó, ê).
 */
[[nodiscard]] inline std::string win1252ToUtf8(std::string_view raw) {
  std::string out;
  out.reserve(raw.size() + raw.size() / 4u);
  for (const char ch : raw) {
    const uint8_t byte = static_cast<uint8_t>(ch);
    if (byte < 0x80u) {
      out.push_back(ch);
    } else if (byte < 0xA0u) {
      detail::appendUtf8Codepoint(
          out, detail::kWin1252HighControlTable[byte - 0x80u]);
    } else {
      detail::appendUtf8Codepoint(out, static_cast<char32_t>(byte));
    }
  }
  return out;
}

/**
 * Convert a UTF-8 byte string into std::filesystem::path without using
 * the platform narrow code page (avoids ACP failures on Windows).
 */
[[nodiscard]] inline std::filesystem::path toUtf8Path(std::string_view utf8) {
  if (utf8.empty()) {
    return {};
  }
  std::u8string u8;
  u8.reserve(utf8.size());
  for (const char ch : utf8) {
    u8.push_back(static_cast<char8_t>(static_cast<unsigned char>(ch)));
  }
  return std::filesystem::path(std::move(u8));
}

/**
 * Convert std::filesystem::path into a native UTF-8 std::string.
 */
[[nodiscard]] inline std::string
fromUtf8Path(const std::filesystem::path &path) {
  return detail::u8ToUtf8String(path.u8string());
}

/**
 * Convert std::filesystem::path into a generic (forward-slash) UTF-8 string.
 */
[[nodiscard]] inline std::string
toGenericUtf8Path(const std::filesystem::path &path) {
  return detail::u8ToUtf8String(path.generic_u8string());
}

/**
 * Append a UTF-8 suffix directly to a path without narrow-codepage transcoding.
 */
[[nodiscard]] inline std::filesystem::path
appendUtf8Suffix(const std::filesystem::path &path, std::string_view suffix) {
  std::u8string u8 = path.u8string();
  u8.reserve(u8.size() + suffix.size());
  for (const char ch : suffix) {
    u8.push_back(static_cast<char8_t>(static_cast<unsigned char>(ch)));
  }
  return std::filesystem::path(std::move(u8));
}

/**
 * Resolve an absolute path without throwing; returns input on error.
 */
[[nodiscard]] inline std::filesystem::path
safeAbsolutePath(const std::filesystem::path &path) {
  std::error_code ec;
  const auto abs = std::filesystem::absolute(path, ec);
  return ec ? path : abs;
}

/**
 * Pass through valid UTF-8 unchanged; otherwise convert legacy Windows-1252
 * bytes into valid UTF-8.
 */
[[nodiscard]] inline std::string
normalizeLegacyBytesToUtf8(std::string_view raw) {
  return isValidUtf8(raw) ? std::string(raw) : win1252ToUtf8(raw);
}

/**
 * Append strings from `src` into `dst`, preserving insertion order and
 * deduplicating against existing entries.
 */
void appendUniqueStrings(std::vector<std::string> &dst,
                         std::span<const std::string> src);

inline void appendUniqueString(std::vector<std::string> &dst,
                               std::string_view value) {
  if (!value.empty() && std::ranges::find(dst, value) == dst.end()) {
    dst.emplace_back(value);
  }
}

/**
 * Format std::error_code into a guaranteed-UTF-8 string (uses FormatMessageW +
 * WideCharToMultiByte(CP_UTF8) on Windows to avoid narrow ACP corruption).
 */
[[nodiscard]] std::string formatErrorCode(const std::error_code &ec);

/**
 * Platform-native path equivalence comparison (checks
 * std::filesystem::equivalent first, then Win32 CompareStringOrdinal on
 * Windows for NTFS-accurate Unicode case folding, and canonical case-sensitive
 * UTF-8 comparison on POSIX — matching pathComparisonKey).
 */
[[nodiscard]] bool equalsPathIgnoreCase(const std::filesystem::path &a,
                                        const std::filesystem::path &b);

/**
 * Produce a canonical hash/lookup key for a path (Unicode-uppercased on
 * Windows via LCMapStringEx; case-sensitive generic UTF-8 on POSIX).
 */
[[nodiscard]] std::string pathComparisonKey(const std::filesystem::path &path);

/**
 * Produce a zero-syscall lexical hash/lookup key for a path (no
 * `weakly_canonical` disk probes). Normalizes `.`/`..`, trailing slashes, and
 * path separators, and case-folds on Windows with an ASCII fast path.
 */
[[nodiscard]] std::string lexicalPathKey(const std::filesystem::path &path);

/**
 * Return true only when `path` is empty or the filesystem confirms it does not
 * exist (ENOENT/ENOTDIR), avoiding false positives on permission or
 * disconnected-drive errors.
 */
[[nodiscard]] bool
isConfirmedMissingPath(const std::filesystem::path &path) noexcept;

/**
 * Find a file in `dir` matching `filename` (exact O(1) check first, then ASCII
 * case-insensitive directory scan sorted deterministically on ties).
 */
[[nodiscard]] std::filesystem::path
findFileInDirIgnoreCase(const std::filesystem::path &dir,
                        std::string_view filename);

} // namespace MapEditor::Utils
