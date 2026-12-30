#pragma once

#include "Utils/PathUtf8.h"
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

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
 * the platform narrow code page (delegates to Utils/PathUtf8.h).
 */
[[nodiscard]] inline std::filesystem::path toUtf8Path(std::string_view utf8) {
    return Utils::toUtf8Path(utf8);
}

/**
 * Convert std::filesystem::path into a UTF-8 std::string (delegates to Utils/PathUtf8.h).
 */
[[nodiscard]] inline std::string fromUtf8Path(const std::filesystem::path& path) {
    return Utils::fromUtf8Path(path);
}

/**
 * Append a UTF-8 suffix directly to a path (delegates to Utils/PathUtf8.h).
 */
[[nodiscard]] inline std::filesystem::path appendUtf8Suffix(
    const std::filesystem::path& path,
    std::string_view suffix
) {
    return Utils::appendUtf8Suffix(path, suffix);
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

struct ResolvedSidecarFilePath {
    std::filesystem::path path;
    std::string utf8_relative;
    bool exists = false;
};

/**
 * Resolve a safe relative sidecar path from an OTBM header attribute against
 * `dir`. Prefers UTF-8, falling back to legacy Windows-1252 -> UTF-8 when the
 * header bytes are not valid UTF-8 or the UTF-8 path does not exist on disk.
 */
[[nodiscard]] inline ResolvedSidecarFilePath resolveSidecarFilePath(
    const std::filesystem::path& dir,
    std::string_view raw_relative) {
    if (!isSafeSidecarPath(raw_relative)) {
        return {};
    }

    auto isExistingFile = [](const std::filesystem::path& p) {
        std::error_code ec;
        return !p.empty() && std::filesystem::is_regular_file(p, ec) && !ec;
    };

    const bool valid_utf8 = Utils::isValidUtf8(raw_relative);
    if (valid_utf8) {
        const auto utf8_cand = dir / Utils::toUtf8Path(raw_relative);
        if (isExistingFile(utf8_cand)) {
            return {utf8_cand, std::string(raw_relative), true};
        }
    }

    const std::string legacy_utf8 = Utils::win1252ToUtf8(raw_relative);
    if (legacy_utf8 != raw_relative && isSafeSidecarPath(legacy_utf8)) {
        const auto legacy_cand = dir / Utils::toUtf8Path(legacy_utf8);
        if (isExistingFile(legacy_cand)) {
            return {legacy_cand, legacy_utf8, true};
        }
    }

    if (valid_utf8) {
        return {dir / Utils::toUtf8Path(raw_relative), std::string(raw_relative), false};
    }
    return {dir / Utils::toUtf8Path(legacy_utf8), legacy_utf8, false};
}

} // namespace MapEditor::IO
