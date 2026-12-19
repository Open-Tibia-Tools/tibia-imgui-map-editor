#include "Services/StoragePaths.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace MapEditor::Services {

namespace {

#ifdef _WIN32
std::optional<std::filesystem::path> getEnvPath(const wchar_t* name) {
    if (!name || name[0] == L'\0') {
        return std::nullopt;
    }
    wchar_t* raw = nullptr;
    size_t len = 0;
    if (_wdupenv_s(&raw, &len, name) != 0 || !raw) {
        return std::nullopt;
    }
    std::filesystem::path result(raw);
    std::free(raw);
    if (result.empty()) {
        return std::nullopt;
    }
    return result;
}
#else
std::optional<std::filesystem::path> getEnvPath(const char* name) {
    if (!name || name[0] == '\0') {
        return std::nullopt;
    }
    const char* raw = std::getenv(name);
    if (!raw || raw[0] == '\0') {
        return std::nullopt;
    }
    return std::filesystem::path(raw);
}
#endif

std::filesystem::path safeCurrentPath() {
    std::error_code ec;
    auto cwd = std::filesystem::current_path(ec);
    return ec ? std::filesystem::path{} : cwd;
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

std::string toLowerAscii(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return value;
}

std::filesystem::path stripLeadingDataSegment(const std::filesystem::path& path) {
    auto it = path.begin();
    while (it != path.end() && (*it == "." || *it == "..")) {
        ++it;
    }
    if (it != path.end() && toLowerAscii(it->string()) == "data") {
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

std::filesystem::path StoragePaths::getExecutableDir() {
#ifdef _WIN32
    std::vector<wchar_t> buffer(512, L'\0');
    while (buffer.size() <= 32768) {
        const DWORD len = GetModuleFileNameW(
            nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (len == 0) {
            break;
        }
        if (len < buffer.size()) {
            return std::filesystem::path(buffer.data(), buffer.data() + len)
                .parent_path()
                .lexically_normal();
        }
        buffer.resize(buffer.size() * 2, L'\0');
    }
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    if (size > 0) {
        std::vector<char> buffer(size + 1, '\0');
        if (_NSGetExecutablePath(buffer.data(), &size) == 0) {
            std::error_code ec;
            auto canonical = std::filesystem::weakly_canonical(buffer.data(), ec);
            if (!ec && !canonical.empty()) {
                return canonical.parent_path().lexically_normal();
            }
            return std::filesystem::path(buffer.data()).parent_path().lexically_normal();
        }
    }
#else
    std::error_code ec;
    const auto exe_path = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (!ec && !exe_path.empty()) {
        return exe_path.parent_path().lexically_normal();
    }
#endif
    return safeCurrentPath();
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

#ifdef _WIN32
    if (auto appdata = getEnvPath(L"APPDATA")) {
        return (*appdata / "TibiaMapEditor").lexically_normal();
    }
    if (auto profile = getEnvPath(L"USERPROFILE")) {
        return (*profile / "AppData" / "Roaming" / "TibiaMapEditor").lexically_normal();
    }
#else
    if (auto xdg = getEnvPath("XDG_CONFIG_HOME")) {
        return (*xdg / "TibiaMapEditor").lexically_normal();
    }
    if (auto home = getEnvPath("HOME")) {
        return (*home / ".config" / "TibiaMapEditor").lexically_normal();
    }
#endif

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

std::filesystem::path StoragePaths::findBundledTemplatesToml() {
    const auto exe_dir = getExecutableDir();
    const auto cwd = safeCurrentPath();

    std::vector<std::filesystem::path> candidates;
    if (!exe_dir.empty()) {
        candidates.push_back(exe_dir / "data" / "clients_templates.toml");
        candidates.push_back(exe_dir / "clients_templates.toml");
        candidates.push_back(exe_dir / ".." / "ImguiMapEditor" / "clients_templates.toml");
        candidates.push_back(exe_dir / ".." / "data" / "clients_templates.toml");
        candidates.push_back(exe_dir / ".." / ".." / "ImguiMapEditor" / "clients_templates.toml");
    }
    if (!cwd.empty()) {
        candidates.push_back(cwd / "data" / "clients_templates.toml");
        candidates.push_back(cwd / "clients_templates.toml");
        candidates.push_back(cwd / "ImguiMapEditor" / "clients_templates.toml");
        candidates.push_back(cwd / ".." / "data" / "clients_templates.toml");
        candidates.push_back(cwd / ".." / "ImguiMapEditor" / "clients_templates.toml");
    }

    return findFirstExistingFile(candidates);
}

std::filesystem::path StoragePaths::findBundledHotkeysToml() {
    const auto exe_dir = getExecutableDir();
    const auto cwd = safeCurrentPath();

    std::vector<std::filesystem::path> candidates;
    if (!exe_dir.empty()) {
        candidates.push_back(exe_dir / "data" / "hotkeys.toml");
        candidates.push_back(exe_dir / "hotkeys.toml");
        candidates.push_back(exe_dir / ".." / "data" / "hotkeys.toml");
        candidates.push_back(exe_dir / ".." / ".." / "data" / "hotkeys.toml");
    }
    if (!cwd.empty()) {
        candidates.push_back(cwd / "data" / "hotkeys.toml");
        candidates.push_back(cwd / ".." / "data" / "hotkeys.toml");
        candidates.push_back(cwd / "hotkeys.toml");
    }

    return findFirstExistingFile(candidates);
}

std::filesystem::path StoragePaths::findBundledMenuBarToml() {
    const auto exe_dir = getExecutableDir();
    const auto cwd = safeCurrentPath();

    std::vector<std::filesystem::path> candidates;
    if (!exe_dir.empty()) {
        candidates.push_back(exe_dir / "data" / "menubar.toml");
        candidates.push_back(exe_dir / "menubar.toml");
        candidates.push_back(exe_dir / ".." / "data" / "menubar.toml");
        candidates.push_back(exe_dir / ".." / ".." / "data" / "menubar.toml");
    }
    if (!cwd.empty()) {
        candidates.push_back(cwd / "data" / "menubar.toml");
        candidates.push_back(cwd / ".." / "data" / "menubar.toml");
        candidates.push_back(cwd / "menubar.toml");
    }

    return findFirstExistingFile(candidates);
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
