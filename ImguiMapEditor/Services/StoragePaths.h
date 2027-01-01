#pragma once

#include <filesystem>
#include <string_view>
#include <vector>

namespace MapEditor::Core {
class IPlatformPaths;
} // namespace MapEditor::Core

namespace MapEditor::Services {

/**
 * Resolves executable, user-config, cache, and bundled asset paths using an
 * explicitly injected Core::IPlatformPaths (or CWD fallback when null).
 * Lightweight, copyable value handle with zero process-global state.
 */
class StoragePaths {
public:
    StoragePaths() noexcept = default;
    explicit StoragePaths(const Core::IPlatformPaths* platform_paths) noexcept
        : platform_paths_(platform_paths) {}

    [[nodiscard]] const Core::IPlatformPaths* getPlatformPaths() const noexcept {
        return platform_paths_;
    }

    [[nodiscard]] std::filesystem::path getExecutableDir() const;
    [[nodiscard]] bool isPortableMode() const;
    [[nodiscard]] std::filesystem::path getUserConfigDir() const;
    [[nodiscard]] std::filesystem::path getConfigTomlPath() const;
    [[nodiscard]] std::filesystem::path getClientsSavedTomlPath() const;
    [[nodiscard]] std::filesystem::path getHotkeysTomlPath() const;
    [[nodiscard]] std::filesystem::path getPreviewItemsTomlPath() const;
    [[nodiscard]] std::filesystem::path getReplaceRulesTomlPath() const;
    [[nodiscard]] std::filesystem::path getVisualSimilarityCacheDir() const;
    [[nodiscard]] std::filesystem::path getImGuiIniPath() const;
    [[nodiscard]] std::vector<std::filesystem::path> getLoadWarningsLogPaths() const;
    [[nodiscard]] std::filesystem::path getBundledDataDir() const;
    [[nodiscard]] std::filesystem::path findBundledShadersDir() const;
    [[nodiscard]] std::filesystem::path findBundledFile(std::string_view relative_path) const;
    [[nodiscard]] std::filesystem::path findBundledTemplatesToml() const;
    [[nodiscard]] std::filesystem::path findBundledHotkeysToml() const;
    [[nodiscard]] std::filesystem::path findBundledMenuBarToml() const;
    [[nodiscard]] std::filesystem::path findBundledPreviewItemsToml() const;
    [[nodiscard]] std::filesystem::path resolveVersionDataDir(
        const std::filesystem::path& data_dir) const;

private:
    const Core::IPlatformPaths* platform_paths_ = nullptr;
};

} // namespace MapEditor::Services
