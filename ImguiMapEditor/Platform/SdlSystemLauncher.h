#pragma once

#include "Core/ISystemLauncher.h"
#include <filesystem>
#include <string>

namespace MapEditor::Platform {

/**
 * SDL3-backed launcher using SDL_OpenURL with escaped file:/// URIs.
 */
class SdlSystemLauncher final : public Core::ISystemLauncher {
public:
    SdlSystemLauncher() = default;
    ~SdlSystemLauncher() override = default;

    bool openDirectory(const std::filesystem::path& dir) override;

    [[nodiscard]] static std::string buildFileUri(const std::filesystem::path& path);
};

} // namespace MapEditor::Platform
