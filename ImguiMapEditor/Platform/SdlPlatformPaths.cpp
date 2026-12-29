#include "Platform/SdlPlatformPaths.h"

#include "Utils/PathUtf8.h"
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_stdinc.h>
#include <string_view>

namespace MapEditor::Platform {

namespace {

[[nodiscard]] std::filesystem::path normalizeDirectory(std::string_view utf8_dir) {
    if (utf8_dir.empty()) {
        return {};
    }
    std::filesystem::path path = Utils::toUtf8Path(utf8_dir).lexically_normal();
    if (!path.empty() && path.filename().empty() && path != path.root_path() && path.has_parent_path()) {
        path = path.parent_path();
    }
    return path;
}

} // namespace

std::filesystem::path SdlPlatformPaths::getBaseDir() const {
    const char* raw_base = SDL_GetBasePath();
    if (!raw_base || raw_base[0] == '\0') {
        return {};
    }
    return normalizeDirectory(raw_base);
}

std::filesystem::path SdlPlatformPaths::getPrefDir() const {
    char* raw_pref = SDL_GetPrefPath(nullptr, "TibiaMapEditor");
    if (!raw_pref) {
        return {};
    }
    std::filesystem::path result = (raw_pref[0] != '\0')
        ? normalizeDirectory(raw_pref)
        : std::filesystem::path{};
    SDL_free(raw_pref);
    return result;
}

} // namespace MapEditor::Platform
