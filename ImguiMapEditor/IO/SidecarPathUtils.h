#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <utility>

namespace MapEditor::IO {

namespace Detail {

[[nodiscard]] constexpr bool isAsciiAlpha(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

[[nodiscard]] constexpr bool isPathSeparator(char c) noexcept {
    return c == '/' || c == '\\';
}

} // namespace Detail

/**
 * Convert a UTF-8 byte string into std::filesystem::path without using
 * the platform narrow code page (avoids ACP failures on Windows).
 */
[[nodiscard]] inline std::filesystem::path toUtf8Path(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

/**
 * Convert std::filesystem::path into a UTF-8 std::string.
 */
[[nodiscard]] inline std::string fromUtf8Path(const std::filesystem::path& path) {
    const std::u8string u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

/**
 * Append a UTF-8 suffix directly to a path without narrow-codepage transcoding.
 */
[[nodiscard]] inline std::filesystem::path appendUtf8Suffix(
    const std::filesystem::path& path,
    std::string_view suffix
) {
    std::u8string u8 = path.u8string();
    u8.append(reinterpret_cast<const char8_t*>(suffix.data()), suffix.size());
    return std::filesystem::path(std::move(u8));
}

/**
 * Validate that a sidecar reference is a safe relative path on both Windows and POSIX.
 * Rejects empty strings, embedded NULs, absolute paths, root-relative paths (/foo, \foo),
 * Windows drive-prefixed paths (C:\foo, C:/foo, C:foo), and any segment equal to "..".
 * Allows benign ".." substrings inside filenames (e.g., "world..v2-spawn.xml").
 */
[[nodiscard]] inline bool isSafeSidecarPath(std::string_view raw) noexcept {
    if (raw.empty()) {
        return false;
    }
    if (raw.find('\0') != std::string_view::npos) {
        return false;
    }
    if (Detail::isPathSeparator(raw.front())) {
        return false;
    }
    if (raw.size() >= 2 && Detail::isAsciiAlpha(raw[0]) && raw[1] == ':') {
        return false;
    }

    size_t pos = 0;
    while (pos <= raw.size()) {
        size_t sep = pos;
        while (sep < raw.size() && !Detail::isPathSeparator(raw[sep])) {
            ++sep;
        }
        const std::string_view segment = raw.substr(pos, sep - pos);
        if (segment == "..") {
            return false;
        }
        if (sep == raw.size()) {
            break;
        }
        pos = sep + 1;
    }
    return true;
}

/**
 * Normalize a safe relative sidecar path using forward slashes ('/') while
 * preserving subdirectories (never strips directory components via .filename()).
 * Returns an empty string if the input is unsafe, ends with a separator, or
 * collapses to empty (e.g., ".").
 */
[[nodiscard]] inline std::string serializeSafeRelativeSidecar(std::string_view raw) {
    if (!isSafeSidecarPath(raw)) {
        return {};
    }
    if (Detail::isPathSeparator(raw.back())) {
        return {};
    }

    std::string normalized;
    normalized.reserve(raw.size());

    size_t pos = 0;
    while (pos < raw.size()) {
        size_t sep = pos;
        while (sep < raw.size() && !Detail::isPathSeparator(raw[sep])) {
            ++sep;
        }
        const std::string_view segment = raw.substr(pos, sep - pos);
        if (!segment.empty() && segment != ".") {
            if (!normalized.empty()) {
                normalized.push_back('/');
            }
            normalized.append(segment);
        }
        if (sep == raw.size()) {
            break;
        }
        pos = sep + 1;
    }
    return normalized;
}

} // namespace MapEditor::IO
