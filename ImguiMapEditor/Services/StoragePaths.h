#pragma once

#include <filesystem>

namespace MapEditor::Services {

class StoragePaths {
public:
    static std::filesystem::path getExecutableDir();
    static bool isPortableMode();
    static std::filesystem::path getUserConfigDir();
    static std::filesystem::path getConfigTomlPath();
    static std::filesystem::path getClientsSavedTomlPath();
    static std::filesystem::path getHotkeysTomlPath();
    static std::filesystem::path getImGuiIniPath();
    static std::filesystem::path getBundledDataDir();
    static std::filesystem::path findBundledShadersDir();
    static std::filesystem::path findBundledTemplatesToml();
    static std::filesystem::path findBundledHotkeysToml();
    static std::filesystem::path findBundledMenuBarToml();
    static std::filesystem::path resolveVersionDataDir(const std::filesystem::path& data_dir);
};

} // namespace MapEditor::Services
