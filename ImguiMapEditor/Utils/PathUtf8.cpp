#include "Utils/PathUtf8.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace MapEditor::Utils {

namespace {

[[nodiscard]] std::filesystem::path
normalizeCanonicalPath(const std::filesystem::path &path) {
  if (path.empty()) {
    return {};
  }
  std::error_code ec;
  std::filesystem::path norm = std::filesystem::weakly_canonical(path, ec);
  if (ec || norm.empty()) {
    norm = safeAbsolutePath(path).lexically_normal();
  }
  while (!norm.empty() && norm.filename().empty() && norm != norm.root_path()) {
    const auto parent = norm.parent_path();
    if (parent == norm) {
      break;
    }
    norm = parent;
  }
  norm.make_preferred();
  return norm;
}

#ifndef _WIN32
[[nodiscard]] char32_t foldLatinCodepoint(char32_t cp) noexcept {
  if (cp >= U'A' && cp <= U'Z') {
    return cp + (U'a' - U'A');
  }
  // Latin-1 Supplement uppercase: U+00C0..U+00DE excluding U+00D7 (multiplication sign)
  if (cp >= 0x00C0u && cp <= 0x00DEu && cp != 0x00D7u) {
    return cp + 0x20u;
  }
  // Latin Extended-A uppercase/lowercase pairs (even = upper for 0x0100..0x0136
  // excluding U+0130 'İ', and 0x014A..0x0176; odd = upper for 0x0139..0x0147,
  // 0x0179..0x017D; 0x0178 -> 0x00FF)
  if (cp == 0x0178u) {
    return 0x00FFu;
  }
  if ((cp >= 0x0100u && cp <= 0x0136u && cp != 0x0130u && (cp % 2u) == 0u) ||
      (cp >= 0x014Au && cp <= 0x0176u && (cp % 2u) == 0u)) {
    return cp + 1u;
  }
  if ((cp >= 0x0139u && cp <= 0x0147u && (cp % 2u) == 1u) ||
      (cp >= 0x0179u && cp <= 0x017Du && (cp % 2u) == 1u)) {
    return cp + 1u;
  }
  return cp;
}

[[nodiscard]] std::string foldUtf8PathForCompare(std::string_view utf8) {
  std::string out;
  out.reserve(utf8.size());
  size_t i = 0;
  const size_t n = utf8.size();
  while (i < n) {
    const uint8_t b0 = static_cast<uint8_t>(utf8[i]);
    if (b0 < 0x80u) {
      out.push_back(static_cast<char>(foldLatinCodepoint(b0)));
      ++i;
      continue;
    }
    if (b0 >= 0xC2u && b0 <= 0xDFu && i + 1u < n) {
      const uint8_t b1 = static_cast<uint8_t>(utf8[i + 1u]);
      if ((b1 & 0xC0u) == 0x80u) {
        const char32_t cp =
            (static_cast<char32_t>(b0 & 0x1Fu) << 6u) |
            static_cast<char32_t>(b1 & 0x3Fu);
        detail::appendUtf8Codepoint(out, foldLatinCodepoint(cp));
        i += 2u;
        continue;
      }
    } else if (b0 >= 0xE0u && b0 <= 0xEFu && i + 2u < n) {
      const uint8_t b1 = static_cast<uint8_t>(utf8[i + 1u]);
      const uint8_t b2 = static_cast<uint8_t>(utf8[i + 2u]);
      const bool valid_b1 =
          (b0 == 0xE0u) ? (b1 >= 0xA0u && b1 <= 0xBFu)
                        : (b0 == 0xEDu ? (b1 >= 0x80u && b1 <= 0x9Fu)
                                       : ((b1 & 0xC0u) == 0x80u));
      if (valid_b1 && (b2 & 0xC0u) == 0x80u) {
        out.append(utf8.substr(i, 3u));
        i += 3u;
        continue;
      }
    } else if (b0 >= 0xF0u && b0 <= 0xF4u && i + 3u < n) {
      const uint8_t b1 = static_cast<uint8_t>(utf8[i + 1u]);
      const uint8_t b2 = static_cast<uint8_t>(utf8[i + 2u]);
      const uint8_t b3 = static_cast<uint8_t>(utf8[i + 3u]);
      const bool valid_b1 =
          (b0 == 0xF0u) ? (b1 >= 0x90u && b1 <= 0xBFu)
                        : (b0 == 0xF4u ? (b1 >= 0x80u && b1 <= 0x8Fu)
                                       : ((b1 & 0xC0u) == 0x80u));
      if (valid_b1 && (b2 & 0xC0u) == 0x80u && (b3 & 0xC0u) == 0x80u) {
        out.append(utf8.substr(i, 4u));
        i += 4u;
        continue;
      }
    }
    out.push_back(utf8[i]);
    ++i;
  }
  return out;
}
#endif

} // namespace

void appendUniqueStrings(std::vector<std::string> &dst,
                         std::span<const std::string> src) {
  if (src.empty()) {
    return;
  }
  if (dst.size() + src.size() <= 16u) {
    for (const auto &entry : src) {
      if (!entry.empty() &&
          std::find(dst.begin(), dst.end(), entry) == dst.end()) {
        dst.push_back(entry);
      }
    }
    return;
  }
  std::unordered_set<std::string> seen(dst.begin(), dst.end());
  dst.reserve(dst.size() + src.size());
  for (const auto &entry : src) {
    if (!entry.empty() && seen.insert(entry).second) {
      dst.push_back(entry);
    }
  }
}

std::string formatErrorCode(const std::error_code &ec) {
  if (!ec) {
    return {};
  }
#ifdef _WIN32
  if (ec.category() == std::system_category()) {
    wchar_t *buffer = nullptr;
    constexpr DWORD kFlags = FORMAT_MESSAGE_ALLOCATE_BUFFER |
                             FORMAT_MESSAGE_FROM_SYSTEM |
                             FORMAT_MESSAGE_IGNORE_INSERTS;
    const DWORD length = FormatMessageW(
        kFlags, nullptr, static_cast<DWORD>(ec.value()),
        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
    std::string message;
    if (length > 0 && buffer != nullptr) {
      const int utf8_len = WideCharToMultiByte(
          CP_UTF8, 0, buffer, static_cast<int>(length), nullptr, 0, nullptr,
          nullptr);
      if (utf8_len > 0) {
        message.resize(static_cast<size_t>(utf8_len));
        WideCharToMultiByte(CP_UTF8, 0, buffer, static_cast<int>(length),
                            message.data(), utf8_len, nullptr, nullptr);
        while (!message.empty() &&
               (message.back() == '\r' || message.back() == '\n' ||
                message.back() == ' ')) {
          message.pop_back();
        }
      }
    }
    if (buffer != nullptr) {
      LocalFree(buffer);
    }
    if (!message.empty() && isValidUtf8(message)) {
      return message;
    }
    return std::format("Win32 error {}", ec.value());
  }
#endif
  const std::string raw = ec.message();
  if (!raw.empty() && isValidUtf8(raw)) {
    return raw;
  }
  if (!raw.empty()) {
    return win1252ToUtf8(raw);
  }
  return std::format("error {}", ec.value());
}

bool equalsPathIgnoreCase(const std::filesystem::path &a,
                          const std::filesystem::path &b) {
  if (a.empty() || b.empty()) {
    return a.empty() && b.empty();
  }
  std::error_code ec;
  if (std::filesystem::equivalent(a, b, ec) && !ec) {
    return true;
  }

  const std::filesystem::path na = normalizeCanonicalPath(a);
  const std::filesystem::path nb = normalizeCanonicalPath(b);

#ifdef _WIN32
  const std::wstring &wa = na.native();
  const std::wstring &wb = nb.native();
  constexpr auto kMaxInt = static_cast<size_t>(std::numeric_limits<int>::max());
  if (wa.size() <= kMaxInt && wb.size() <= kMaxInt) {
    return CompareStringOrdinal(wa.c_str(), static_cast<int>(wa.size()),
                                wb.c_str(), static_cast<int>(wb.size()),
                                TRUE) == CSTR_EQUAL;
  }
  return wa == wb;
#else
  return foldUtf8PathForCompare(toGenericUtf8Path(na)) ==
         foldUtf8PathForCompare(toGenericUtf8Path(nb));
#endif
}

std::string pathComparisonKey(const std::filesystem::path &path) {
  if (path.empty()) {
    return {};
  }
  const std::filesystem::path norm = normalizeCanonicalPath(path);
#ifdef _WIN32
  const std::wstring &native = norm.native();
  constexpr auto kMaxInt = static_cast<size_t>(std::numeric_limits<int>::max());
  if (!native.empty() && native.size() <= kMaxInt) {
    const int src_len = static_cast<int>(native.size());
    const int dst_len = LCMapStringEx(
        LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, native.c_str(), src_len,
        nullptr, 0, nullptr, nullptr, 0);
    if (dst_len > 0) {
      std::wstring upper(static_cast<size_t>(dst_len), L'\0');
      if (LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, native.c_str(),
                        src_len, upper.data(), dst_len, nullptr, nullptr,
                        0) > 0) {
        return toGenericUtf8Path(std::filesystem::path(std::move(upper)));
      }
    }
  }
  return toGenericUtf8Path(norm);
#else
  return toGenericUtf8Path(norm);
#endif
}

} // namespace MapEditor::Utils
