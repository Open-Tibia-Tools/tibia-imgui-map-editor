#pragma once

#include <filesystem>
#include <string_view>

namespace MapEditor::Core {
class IPlatformPaths;
} // namespace MapEditor::Core

namespace MapEditor::Services {

class StoragePaths {
public:
    static void setPlatformPaths(const Core::IPlatformPaths* platform_paths) noexcept;
    static std::filesystem::path getExecutableDir();
    static bool isPortableMode();
    static std::filesystem::path getUserConfigDir();
    static std::filesystem::path getConfigTomlPath();
    static std::filesystem::path getClientsSavedTomlPath();
    static std::filesystem::path getHotkeysTomlPath();
    static std::filesystem::path getPreviewItemsTomlPath();
    static std::filesystem::path getReplaceRulesTomlPath();
    static std::filesystem::path getVisualSimilarityCacheDir();
    static std::filesystem::path getImGuiIniPath();
    static std::filesystem::path getBundledDataDir();
    static std::filesystem::path findBundledShadersDir();
    [[nodiscard]] static std::filesystem::path findBundledFile(std::string_view relative_path);
    static std::filesystem::path findBundledTemplatesToml();
    static std::filesystem::path findBundledHotkeysToml();
    static std::filesystem::path findBundledMenuBarToml();
    static std::filesystem::path findBundledPreviewItemsToml();
    static std::filesystem::path resolveVersionDataDir(const std::filesystem::path& data_dir);
};

} // namespace MapEditor::Services
