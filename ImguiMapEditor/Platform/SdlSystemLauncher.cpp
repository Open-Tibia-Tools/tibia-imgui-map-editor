#include "Platform/SdlSystemLauncher.h"

#include "Utils/PathUtf8.h"
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_misc.h>
#include <array>
#include <spdlog/spdlog.h>
#include <system_error>

namespace MapEditor::Platform {

namespace {

[[nodiscard]] constexpr bool isUriUnreservedOrSlash(unsigned char ch) noexcept {
    return (ch >= 'A' && ch <= 'Z') ||
           (ch >= 'a' && ch <= 'z') ||
           (ch >= '0' && ch <= '9') ||
           ch == '-' || ch == '_' || ch == '.' || ch == '~' || ch == '/';
}

[[nodiscard]] constexpr bool isAsciiAlpha(unsigned char ch) noexcept {
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
}

void appendPercentEncoded(std::string& out, unsigned char byte) {
    constexpr std::array<char, 16> kHex = {
        '0', '1', '2', '3', '4', '5', '6', '7',
        '8', '9', 'A', 'B', 'C', 'D', 'E', 'F'};
    out.push_back('%');
    out.push_back(kHex[(byte >> 4) & 0x0F]);
    out.push_back(kHex[byte & 0x0F]);
}

} // namespace

std::string SdlSystemLauncher::buildFileUri(const std::filesystem::path& path) {
    if (path.empty()) {
        return {};
    }

    const std::filesystem::path abs = Utils::safeAbsolutePath(path).lexically_normal();
    std::string generic = Utils::toGenericUtf8Path(abs);
    if (generic.empty()) {
        return {};
    }

    std::string uri;
    uri.reserve(generic.size() + 16);

    if (generic.size() >= 2 && generic[0] == '/' && generic[1] == '/') {
        // UNC path (//server/share/...) -> file://server/share/...
        uri = "file:";
    } else if (generic.front() == '/') {
        // POSIX absolute path (/foo/bar) -> file:///foo/bar
        uri = "file://";
    } else {
        // Windows drive path (C:/foo/bar) -> file:///C:/foo/bar
        uri = "file:///";
    }

    const bool has_drive_colon =
        generic.size() >= 2 &&
        isAsciiAlpha(static_cast<unsigned char>(generic[0])) &&
        generic[1] == ':';

    for (size_t i = 0; i < generic.size(); ++i) {
        const unsigned char ch = static_cast<unsigned char>(generic[i]);
        if (isUriUnreservedOrSlash(ch) || (has_drive_colon && i == 1)) {
            uri.push_back(static_cast<char>(ch));
        } else {
            appendPercentEncoded(uri, ch);
        }
    }

    return uri;
}

bool SdlSystemLauncher::openDirectory(const std::filesystem::path& dir) {
    std::error_code ec;
    if (dir.empty() || !std::filesystem::exists(dir, ec)) {
        spdlog::warn("Containing folder does not exist: {}", Utils::fromUtf8Path(dir));
        return false;
    }

    const std::string uri = buildFileUri(dir);
    if (uri.empty()) {
        spdlog::warn("Failed to build file URI for directory: {}", Utils::fromUtf8Path(dir));
        return false;
    }

    if (!SDL_OpenURL(uri.c_str())) {
        spdlog::warn("SDL_OpenURL failed for '{}': {}", uri, SDL_GetError());
        return false;
    }
    return true;
}

} // namespace MapEditor::Platform
