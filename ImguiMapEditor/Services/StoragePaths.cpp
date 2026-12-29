#include "Services/StoragePaths.h"

#include "Core/IPlatformPaths.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace MapEditor::Services {

namespace {

const Core::IPlatformPaths* g_platform_paths = nullptr;

std::filesystem::path safeCurrentPath() {
    std::error_code ec;
    auto cwd = std::filesystem::current_path(ec);
    return ec ? std::filesystem::path{} : cwd;
}

const std::filesystem::path& initialFallbackDir() {
    static const std::filesystem::path dir = safeCurrentPath();
    return dir;
}

std::vector<std::filesystem::path> bundledDataRoots() {
    std::vector<std::filesystem::path> roots;
    const auto exe_dir = StoragePaths::getExecutableDir();
    const auto cwd = safeCurrentPath();

    if (!exe_dir.empty()) {
        roots.push_back(exe_dir / "data");
        roots.push_back(exe_dir / ".." / "data");
    }
    if (!cwd.empty()) {
        roots.push_back(cwd / "data");
        roots.push_back(cwd / ".." / "data");
    }
    if (!exe_dir.empty()) {
        roots.push_back(exe_dir / ".." / ".." / "data");
    }
    return roots;
}

std::filesystem::path findFirstExistingFile(
    const std::vector<std::filesystem::path>& candidates) {
    std::error_code ec;
    for (const auto& candidate : candidates) {
        if (candidate.empty()) {
            continue;
        }
        if (std::filesystem::is_regular_file(candidate, ec) && !ec) {
            return candidate.lexically_normal();
        }
        ec.clear();
    }
    return {};
}

bool isValidShadersDir(const std::filesystem::path& dir) {
    if (dir.empty()) {
        return false;
    }
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec) || ec) {
        return false;
    }
    for (const std::string_view sub : {"spv", "dxil", "msl"}) {
        const std::string vert_name =
            std::string("sprite_batch.vert.").append(sub);
        const std::string frag_name =
            std::string("sprite_batch.frag.").append(sub);
        for (const auto& base : {dir / "compiled" / sub, dir / sub}) {
            ec.clear();
            const bool has_vert =
                std::filesystem::is_regular_file(base / vert_name, ec) && !ec;
            ec.clear();
            const bool has_frag =
                std::filesystem::is_regular_file(base / frag_name, ec) && !ec;
            if (has_vert && has_frag) {
                return true;
            }
        }
    }
    return false;
}

std::filesystem::path findBundledFileImpl(std::string_view relative_path,
                                          bool include_source_tree_fallbacks = false) {
    const auto exe_dir = StoragePaths::getExecutableDir();
    const auto cwd = safeCurrentPath();
    const auto rel = Utils::toUtf8Path(relative_path);

    std::vector<std::filesystem::path> candidates;
    if (!exe_dir.empty()) {
        candidates.push_back(exe_dir / "data" / rel);
        candidates.push_back(exe_dir / rel);
        if (include_source_tree_fallbacks) {
            candidates.push_back(exe_dir / ".." / "ImguiMapEditor" / rel);
        }
        candidates.push_back(exe_dir / ".." / "data" / rel);
        if (include_source_tree_fallbacks) {
            candidates.push_back(exe_dir / ".." / ".." / "ImguiMapEditor" / rel);
        } else {
            candidates.push_back(exe_dir / ".." / ".." / "data" / rel);
        }
    }
    if (!cwd.empty()) {
        candidates.push_back(cwd / "data" / rel);
        if (include_source_tree_fallbacks) {
            candidates.push_back(cwd / rel);
            candidates.push_back(cwd / "ImguiMapEditor" / rel);
            candidates.push_back(cwd / ".." / "data" / rel);
            candidates.push_back(cwd / ".." / "ImguiMapEditor" / rel);
        } else {
            candidates.push_back(cwd / ".." / "data" / rel);
            candidates.push_back(cwd / rel);
        }
    }

    return findFirstExistingFile(candidates);
}

std::filesystem::path stripLeadingDataSegment(const std::filesystem::path& path) {
    auto it = path.begin();
    while (it != path.end() && (*it == "." || *it == "..")) {
        ++it;
    }
    if (it != path.end() && Utils::equalsIgnoreCaseAscii(Utils::fromUtf8Path(*it), "data")) {
        ++it;
        std::filesystem::path stripped;
        for (; it != path.end(); ++it) {
            stripped /= *it;
        }
        if (!stripped.empty()) {
            return stripped;
        }
    }
    return path;
}

} // namespace

void StoragePaths::setPlatformPaths(const Core::IPlatformPaths* platform_paths) noexcept {
    g_platform_paths = platform_paths;
}

std::filesystem::path StoragePaths::getExecutableDir() {
    if (g_platform_paths) {
        if (auto base = g_platform_paths->getBaseDir(); !base.empty()) {
            return base.lexically_normal();
        }
    }
    return initialFallbackDir();
}

bool StoragePaths::isPortableMode() {
    const auto exe_dir = getExecutableDir();
    if (exe_dir.empty()) {
        return false;
    }
    std::error_code ec;
    if (std::filesystem::exists(exe_dir / "portable.flag", ec) && !ec) {
        return true;
    }
    ec.clear();
    if (std::filesystem::exists(exe_dir / "clients_saved.toml", ec) && !ec) {
        return true;
    }
    return false;
}

std::filesystem::path StoragePaths::getUserConfigDir() {
    if (isPortableMode()) {
        return getExecutableDir();
    }

    if (g_platform_paths) {
        if (auto pref = g_platform_paths->getPrefDir(); !pref.empty()) {
            return pref.lexically_normal();
        }
    }

    return getExecutableDir();
}

std::filesystem::path StoragePaths::getConfigTomlPath() {
    return getUserConfigDir() / "config.toml";
}

std::filesystem::path StoragePaths::getClientsSavedTomlPath() {
    return getUserConfigDir() / "clients_saved.toml";
}

std::filesystem::path StoragePaths::getHotkeysTomlPath() {
    return getUserConfigDir() / "hotkeys.toml";
}

std::filesystem::path StoragePaths::getPreviewItemsTomlPath() {
    return getUserConfigDir() / "preview_items.toml";
}

std::filesystem::path StoragePaths::getReplaceRulesTomlPath() {
    return getUserConfigDir() / "replace_rules.toml";
}

std::filesystem::path StoragePaths::getVisualSimilarityCacheDir() {
    const auto exe_dir = getExecutableDir();
    if (exe_dir.empty()) {
        return (std::filesystem::path("data") / "visual_similarity_cache").lexically_normal();
    }
    return (exe_dir / "data" / "visual_similarity_cache").lexically_normal();
}

std::filesystem::path StoragePaths::getImGuiIniPath() {
    return getUserConfigDir() / "imgui.ini";
}

std::filesystem::path StoragePaths::getBundledDataDir() {
    std::error_code ec;
    for (const auto& root : bundledDataRoots()) {
        if (std::filesystem::is_directory(root, ec) && !ec) {
            return root.lexically_normal();
        }
        ec.clear();
    }
    const auto exe_dir = getExecutableDir();
    return exe_dir.empty() ? std::filesystem::path("data")
                           : (exe_dir / "data").lexically_normal();
}

std::filesystem::path StoragePaths::findBundledShadersDir() {
    const auto exe_dir = getExecutableDir();
    const auto cwd = safeCurrentPath();

    std::vector<std::filesystem::path> candidates;
    if (!exe_dir.empty()) {
        candidates.push_back(exe_dir / "data" / "shaders");
        candidates.push_back(exe_dir / "shaders");
    }
    for (const auto& root : bundledDataRoots()) {
        candidates.push_back(root / "shaders");
    }
    if (!cwd.empty()) {
        candidates.push_back(cwd / "data" / "shaders");
        candidates.push_back(cwd / "shaders");
    }
    // Dev-only source tree fallbacks when running out of build directories.
    if (!exe_dir.empty()) {
        candidates.push_back(exe_dir / ".." / "ImguiMapEditor" / "shaders");
        candidates.push_back(exe_dir / ".." / ".." / "ImguiMapEditor" / "shaders");
        candidates.push_back(exe_dir / ".." / ".." / ".." / "ImguiMapEditor" / "shaders");
    }
    if (!cwd.empty()) {
        candidates.push_back(cwd / "ImguiMapEditor" / "shaders");
        candidates.push_back(cwd / ".." / "ImguiMapEditor" / "shaders");
    }

    for (const auto& candidate : candidates) {
        if (isValidShadersDir(candidate)) {
            return candidate.lexically_normal();
        }
    }
    return {};
}

std::filesystem::path StoragePaths::findBundledFile(std::string_view relative_path) {
    return findBundledFileImpl(relative_path, false);
}

std::filesystem::path StoragePaths::findBundledTemplatesToml() {
    return findBundledFileImpl("clients_templates.toml", true);
}

std::filesystem::path StoragePaths::findBundledHotkeysToml() {
    return findBundledFile("hotkeys.toml");
}

std::filesystem::path StoragePaths::findBundledMenuBarToml() {
    return findBundledFile("menubar.toml");
}

std::filesystem::path StoragePaths::findBundledPreviewItemsToml() {
    return findBundledFile("preview_items.toml");
}

std::filesystem::path StoragePaths::resolveVersionDataDir(
    const std::filesystem::path& data_dir) {
    if (data_dir.empty()) {
        return {};
    }

    std::error_code ec;
    if (data_dir.is_absolute()) {
        if (std::filesystem::is_directory(data_dir, ec) && !ec) {
            return data_dir.lexically_normal();
        }
        return {};
    }

    const auto rel_sub = stripLeadingDataSegment(data_dir);
    for (const auto& root : bundledDataRoots()) {
        const auto candidate = root / rel_sub;
        if (std::filesystem::is_directory(candidate, ec) && !ec) {
            return candidate.lexically_normal();
        }
        ec.clear();
    }

    if (std::filesystem::is_directory(data_dir, ec) && !ec) {
        return data_dir.lexically_normal();
    }
    ec.clear();

    const auto exe_dir = getExecutableDir();
    if (!exe_dir.empty()) {
        const auto exe_candidate = exe_dir / data_dir;
        if (std::filesystem::is_directory(exe_candidate, ec) && !ec) {
            return exe_candidate.lexically_normal();
        }
    }

    return {};
}

} // namespace MapEditor::Services
