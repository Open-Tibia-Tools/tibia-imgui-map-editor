#pragma once

#include <filesystem>

namespace MapEditor::Core {

/**
 * Platform service for launching external directories/URLs with the OS shell.
 */
class ISystemLauncher {
public:
    virtual ~ISystemLauncher() = default;

    virtual bool openDirectory(const std::filesystem::path& dir) = 0;
};

} // namespace MapEditor::Core
