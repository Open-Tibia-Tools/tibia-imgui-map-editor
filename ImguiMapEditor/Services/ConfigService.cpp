#include "Services/ConfigService.h"

#include "IO/AtomicFile.h"
#include "Services/StoragePaths.h"
#include "Utils/PathUtf8.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <spdlog/spdlog.h>

namespace MapEditor {
namespace Services {

namespace {

constexpr std::string_view kDefaultSection = "general";

std::vector<std::string_view> splitPath(std::string_view key) {
    std::vector<std::string_view> parts;
    size_t start = 0;
    while (start <= key.size()) {
        const size_t dot = key.find('.', start);
        if (dot == std::string_view::npos) {
            const auto seg = key.substr(start);
            if (!seg.empty()) {
                parts.push_back(seg);
            }
            break;
        }
        const auto seg = key.substr(start, dot - start);
        if (!seg.empty()) {
            parts.push_back(seg);
        }
        start = dot + 1;
    }
    return parts;
}

const toml::node* walkSegmentsConst(const toml::table& root,
                                    const std::vector<std::string_view>& segments) {
    if (segments.empty()) {
        return nullptr;
    }
    const toml::table* current = &root;
    for (size_t i = 0; i + 1 < segments.size(); ++i) {
        const toml::node* next = current->get(segments[i]);
        if (!next) {
            return nullptr;
        }
        current = next->as_table();
        if (!current) {
            return nullptr;
        }
    }
    return current->get(segments.back());
}

toml::table* walkParentConstOrMutable(toml::table& root,
                                      const std::vector<std::string_view>& segments,
                                      bool create_missing) {
    if (segments.empty()) {
        return nullptr;
    }
    toml::table* current = &root;
    for (size_t i = 0; i + 1 < segments.size(); ++i) {
        const std::string_view seg = segments[i];
        if (auto* existing = current->get(seg)) {
            if (auto* sub = existing->as_table()) {
                current = sub;
                continue;
            }
            if (!create_missing) {
                return nullptr;
            }
        } else if (!create_missing) {
            return nullptr;
        }
        auto [it, inserted] = current->insert_or_assign(seg, toml::table{});
        (void)inserted;
        current = it->second.as_table();
        if (!current) {
            return nullptr;
        }
    }
    return current;
}

} // namespace

ConfigService::ConfigService()
    : config_path_(StoragePaths::getConfigTomlPath()) {}

ConfigService::~ConfigService() {
    if (dirty_) {
        save();
    }
}

bool ConfigService::load() {
    if (config_path_.empty()) {
        spdlog::warn("Config path not set");
        return false;
    }

    std::error_code ec;
    if (!std::filesystem::exists(config_path_, ec) || ec) {
        spdlog::info("Config file does not exist, using defaults: {}",
                     Utils::fromUtf8Path(config_path_));
        config_ = toml::table{};
        dirty_ = false;
        return true;
    }

    const std::string config_path_utf8 = Utils::fromUtf8Path(config_path_);
    try {
        std::ifstream file(config_path_, std::ios::binary);
        if (!file.is_open()) {
            spdlog::error("Failed to open config file: {}", config_path_utf8);
            return false;
        }

        config_ = toml::parse(file, config_path_utf8);
        dirty_ = false;
        spdlog::info("Loaded config from: {}", config_path_utf8);
        return true;
    } catch (const toml::parse_error& e) {
        spdlog::error("Failed to parse TOML config '{}': {}",
                      config_path_utf8, e.description());
        config_ = toml::table{};
        return false;
    } catch (const std::exception& e) {
        spdlog::error("Failed to load config '{}': {}",
                      config_path_utf8, e.what());
        config_ = toml::table{};
        return false;
    }
}

bool ConfigService::save() {
    if (config_path_.empty()) {
        spdlog::warn("Config path not set, cannot save");
        return false;
    }

    const std::string config_path_utf8 = Utils::fromUtf8Path(config_path_);
    try {
        std::ostringstream oss;
        constexpr auto flags =
            toml::toml_formatter::default_flags & ~toml::format_flags::allow_literal_strings;
        oss << toml::toml_formatter(config_, flags) << '\n';

        const auto write_result = IO::writeFileAtomically(
            config_path_, oss.str(), /*create_backup=*/false);
        if (!write_result.ok) {
            spdlog::error("Failed to save config to '{}': {}",
                          config_path_utf8, write_result.error);
            return false;
        }

        dirty_ = false;
        spdlog::info("Saved config to: {}", config_path_utf8);
        return true;
    } catch (const std::exception& e) {
        spdlog::error("Failed to serialize config '{}': {}",
                      config_path_utf8, e.what());
        return false;
    }
}

void ConfigService::setConfigPath(const std::filesystem::path& path) {
    config_path_ = path;
    imgui_ini_path_.clear();
}

const toml::node* ConfigService::findNode(std::string_view key) const {
    const auto segments = splitPath(key);
    if (segments.empty()) {
        return nullptr;
    }

    if (segments.size() == 1) {
        if (const auto* general = config_.get(kDefaultSection)) {
            if (const auto* general_tbl = general->as_table()) {
                if (const auto* found = general_tbl->get(segments[0])) {
                    return found;
                }
            }
        }
        return config_.get(segments[0]);
    }

    return walkSegmentsConst(config_, segments);
}

std::pair<toml::table*, std::string>
ConfigService::resolveParentTableForWrite(std::string_view key) {
    auto segments = splitPath(key);
    if (segments.empty()) {
        return {nullptr, {}};
    }

    if (segments.size() == 1) {
        segments.insert(segments.begin(), kDefaultSection);
    }

    toml::table* parent = walkParentConstOrMutable(config_, segments, /*create_missing=*/true);
    return {parent, std::string(segments.back())};
}

std::pair<toml::table*, std::string>
ConfigService::resolveParentTableForArrayWrite(std::string_view key) {
    const auto segments = splitPath(key);
    if (segments.empty()) {
        return {nullptr, {}};
    }

    if (segments.size() == 1) {
        return {&config_, std::string(segments[0])};
    }

    toml::table* parent = walkParentConstOrMutable(config_, segments, /*create_missing=*/true);
    return {parent, std::string(segments.back())};
}

const toml::array* ConfigService::getArray(std::string_view key) const {
    const auto segments = splitPath(key);
    if (segments.empty()) {
        return nullptr;
    }

    if (segments.size() == 1) {
        if (const auto* root_node = config_.get(segments[0])) {
            if (const auto* arr = root_node->as_array()) {
                return arr;
            }
        }
        if (const auto* general = config_.get(kDefaultSection)) {
            if (const auto* general_tbl = general->as_table()) {
                if (const auto* node = general_tbl->get(segments[0])) {
                    return node->as_array();
                }
            }
        }
        return nullptr;
    }

    const toml::node* node = walkSegmentsConst(config_, segments);
    return node ? node->as_array() : nullptr;
}

void ConfigService::setArray(std::string_view key, toml::array value) {
    auto [table, leaf] = resolveParentTableForArrayWrite(key);
    if (!table || leaf.empty()) {
        return;
    }
    table->insert_or_assign(leaf, std::move(value));
    dirty_ = true;
}

bool ConfigService::contains(const std::string& key) const {
    return findNode(key) != nullptr;
}

void ConfigService::remove(const std::string& key) {
    const auto segments = splitPath(key);
    if (segments.empty()) {
        return;
    }

    bool erased = false;
    if (segments.size() == 1) {
        if (auto* general = config_.get(kDefaultSection)) {
            if (auto* general_tbl = general->as_table()) {
                erased |= general_tbl->erase(segments[0]) > 0;
            }
        }
        erased |= config_.erase(segments[0]) > 0;
    } else if (auto* parent = walkParentConstOrMutable(config_, segments, /*create_missing=*/false)) {
        erased |= parent->erase(segments.back()) > 0;
    }

    if (erased) {
        dirty_ = true;
    }
}

std::vector<std::string> ConfigService::getRecentFiles() const {
    return get<std::vector<std::string>>("general.recent_files", {});
}

void ConfigService::addRecentFile(const std::string& path) {
    auto recent = getRecentFiles();

    recent.erase(std::remove(recent.begin(), recent.end(), path), recent.end());
    recent.insert(recent.begin(), path);

    if (recent.size() > MAX_RECENT_FILES) {
        recent.resize(MAX_RECENT_FILES);
    }

    set("general.recent_files", recent);
}

void ConfigService::clearRecentFiles() {
    set("general.recent_files", std::vector<std::string>{});
}

bool ConfigService::getShowWelcomeDialog() const {
    return get<bool>("general.show_welcome_dialog", true);
}

void ConfigService::setShowWelcomeDialog(bool show) {
    set("general.show_welcome_dialog", show);
}

int ConfigService::getWindowWidth() const {
    return get<int>("window.width", 1280);
}

int ConfigService::getWindowHeight() const {
    return get<int>("window.height", 720);
}

bool ConfigService::getWindowMaximized() const {
    return get<bool>("window.maximized", false);
}

void ConfigService::setWindowState(int width, int height, bool maximized) {
    set("window.width", width);
    set("window.height", height);
    set("window.maximized", maximized);
}

const std::string& ConfigService::getImGuiIniPath() {
    if (imgui_ini_path_.empty()) {
        if (!config_path_.empty()) {
            imgui_ini_path_ = Utils::fromUtf8Path(config_path_.parent_path() / "imgui.ini");
        } else {
            imgui_ini_path_ = Utils::fromUtf8Path(StoragePaths::getImGuiIniPath());
        }
    }
    return imgui_ini_path_;
}

} // namespace Services
} // namespace MapEditor
