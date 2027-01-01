#include "Utils/PathUtf8.h"

#include "Utils/AsciiStringUtils.h"
#include <algorithm>
#include <cstdint>
#include <format>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <vector>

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

void stripTrailingEmptySegments(std::filesystem::path &norm) {
  while (!norm.empty() && norm.filename().empty() && norm != norm.root_path()) {
    const auto parent = norm.parent_path();
    if (parent == norm) {
      break;
    }
    norm = parent;
  }
}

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
  stripTrailingEmptySegments(norm);
  norm.make_preferred();
  return norm;
}

#ifdef _WIN32
[[nodiscard]] std::string
uppercaseWindowsPathKey(const std::filesystem::path &norm) {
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
  return toGenericUtf8Path(na) == toGenericUtf8Path(nb);
#endif
}

std::string pathComparisonKey(const std::filesystem::path &path) {
  if (path.empty()) {
    return {};
  }
  const std::filesystem::path norm = normalizeCanonicalPath(path);
#ifdef _WIN32
  return uppercaseWindowsPathKey(norm);
#else
  return toGenericUtf8Path(norm);
#endif
}

std::string lexicalPathKey(const std::filesystem::path &path) {
  if (path.empty()) {
    return {};
  }
  std::filesystem::path norm =
      (path.is_absolute() ? path : safeAbsolutePath(path)).lexically_normal();
  stripTrailingEmptySegments(norm);
#ifdef _WIN32
  const std::wstring &native = norm.native();
  bool is_ascii = true;
  for (const wchar_t ch : native) {
    if (ch >= 0x80) {
      is_ascii = false;
      break;
    }
  }
  if (is_ascii) {
    std::string out;
    out.resize(native.size());
    for (size_t i = 0; i < native.size(); ++i) {
      char c = static_cast<char>(native[i]);
      if (c == '\\') {
        c = '/';
      } else if (c >= 'a' && c <= 'z') {
        c = static_cast<char>(c - ('a' - 'A'));
      }
      out[i] = c;
    }
    return out;
  }
  return uppercaseWindowsPathKey(norm);
#else
  return toGenericUtf8Path(norm);
#endif
}

bool isConfirmedMissingPath(const std::filesystem::path &path) noexcept {
  if (path.empty()) {
    return true;
  }
  std::error_code ec;
  if (std::filesystem::exists(path, ec)) {
    return false;
  }
  return !ec || ec == std::errc::no_such_file_or_directory ||
         ec == std::errc::not_a_directory;
}

std::filesystem::path findFileInDirIgnoreCase(const std::filesystem::path &dir,
                                              std::string_view filename) {
  if (dir.empty() || filename.empty()) {
    return {};
  }
  const std::filesystem::path exact = dir / toUtf8Path(filename);
  std::error_code ec;
  if (std::filesystem::is_regular_file(exact, ec) && !ec) {
    return exact;
  }
  ec.clear();
  if (!std::filesystem::is_directory(dir, ec) || ec) {
    return {};
  }
  std::vector<std::filesystem::path> matches;
  for (std::filesystem::directory_iterator it(dir, ec), end;
       !ec && it != end; it.increment(ec)) {
    std::error_code entry_ec;
    if (!it->is_regular_file(entry_ec) || entry_ec) {
      continue;
    }
    if (equalsIgnoreCaseAscii(fromUtf8Path(it->path().filename()), filename)) {
      matches.push_back(it->path().lexically_normal());
    }
  }
  if (matches.empty()) {
    return {};
  }
  std::sort(matches.begin(), matches.end());
  return matches.front();
}

} // namespace MapEditor::Utils
