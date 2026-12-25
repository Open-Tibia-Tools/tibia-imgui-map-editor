#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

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

} // namespace detail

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

} // namespace MapEditor::Utils
