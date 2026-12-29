#pragma once

#include "Core/IPlatformPaths.h"
#include <filesystem>

namespace MapEditor::Platform {

/**
 * SDL3-backed implementation of Core::IPlatformPaths.
 * Uses SDL_GetBasePath() and SDL_GetPrefPath() (both safe prior to SDL_Init).
 */
class SdlPlatformPaths final : public Core::IPlatformPaths {
public:
    SdlPlatformPaths() = default;
    ~SdlPlatformPaths() override = default;

    [[nodiscard]] std::filesystem::path getBaseDir() const override;
    [[nodiscard]] std::filesystem::path getPrefDir() const override;
};

} // namespace MapEditor::Platform
