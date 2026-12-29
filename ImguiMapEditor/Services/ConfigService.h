#pragma once

#include "Core/Config.h"
#include "Services/StoragePaths.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include <toml++/toml.hpp>

namespace MapEditor {
namespace Services {

/**
 * Service for application configuration persistence.
 * Uses clean TOML format written atomically to the user config directory
 * (or executable directory in portable mode).
 */
class ConfigService {
public:
    /// Default-constructed ConfigService is in-memory only (empty config_path_);
    /// destructor will not touch disk until a path is supplied via constructor
    /// or setConfigPath().
    ConfigService() = default;
    explicit ConfigService(std::filesystem::path config_path);
    explicit ConfigService(const StoragePaths& storage_paths);
    ~ConfigService();

    // Load/save configuration
    bool load();
    bool save();

    // File path management
    void setConfigPath(const std::filesystem::path& path);
    const std::filesystem::path& getConfigPath() const { return config_path_; }

    // Generic value access (dotted keys map to [section] key; undotted keys map to [general])
    template <typename T>
    T get(const std::string& key, const T& default_value = T{}) const {
        const toml::node* node = findNode(key);
        if (!node) {
            return default_value;
        }

        using Decayed = std::decay_t<T>;
        if constexpr (std::is_same_v<Decayed, bool>) {
            return node->value<bool>().value_or(default_value);
        } else if constexpr (std::is_integral_v<Decayed>) {
            if (auto val = node->value<int64_t>()) {
                return static_cast<T>(*val);
            }
            return default_value;
        } else if constexpr (std::is_floating_point_v<Decayed>) {
            if (auto val = node->value<double>()) {
                return static_cast<T>(*val);
            }
            return default_value;
        } else if constexpr (std::is_same_v<Decayed, std::string>) {
            return node->value<std::string>().value_or(default_value);
        } else if constexpr (std::is_same_v<Decayed, std::vector<std::string>>) {
            const auto* arr = node->as_array();
            if (!arr) {
                return default_value;
            }
            std::vector<std::string> result;
            result.reserve(arr->size());
            for (const auto& elem : *arr) {
                if (auto str = elem.value<std::string>()) {
                    result.push_back(std::move(*str));
                }
            }
            return result;
        } else {
            static_assert(dependentFalse<T>, "Unsupported ConfigService::get<T> type");
        }
    }

    template <typename T>
    void set(const std::string& key, const T& value) {
        auto [table, leaf] = resolveParentTableForWrite(key);
        if (!table || leaf.empty()) {
            return;
        }

        using Decayed = std::decay_t<T>;
        if constexpr (std::is_same_v<Decayed, bool>) {
            table->insert_or_assign(leaf, value);
        } else if constexpr (std::is_integral_v<Decayed>) {
            table->insert_or_assign(leaf, static_cast<int64_t>(value));
        } else if constexpr (std::is_floating_point_v<Decayed>) {
            table->insert_or_assign(leaf, static_cast<double>(value));
        } else if constexpr (std::is_array_v<T> &&
                             std::is_same_v<std::remove_cv_t<std::remove_extent_t<T>>, char>) {
            table->insert_or_assign(leaf, std::string(value));
        } else if constexpr (std::is_same_v<Decayed, const char*> ||
                             std::is_same_v<Decayed, char*>) {
            table->insert_or_assign(leaf, value ? std::string(value) : std::string{});
        } else if constexpr (std::is_same_v<Decayed, std::string> ||
                             std::is_same_v<Decayed, std::string_view>) {
            table->insert_or_assign(leaf, std::string(value));
        } else if constexpr (std::is_same_v<Decayed, std::vector<std::string>>) {
            toml::array arr;
            for (const auto& item : value) {
                arr.push_back(item);
            }
            table->insert_or_assign(leaf, std::move(arr));
        } else {
            static_assert(dependentFalse<T>, "Unsupported ConfigService::set<T> type");
        }
        dirty_ = true;
    }

    // Structured TOML array access (undotted keys map to root [[key]] array-of-tables)
    [[nodiscard]] const toml::array* getArray(std::string_view key) const;
    void setArray(std::string_view key, toml::array value);

    [[nodiscard]] bool contains(const std::string& key) const;
    void remove(const std::string& key);

    // Common settings shortcuts
    [[nodiscard]] std::vector<std::string> getRecentFiles() const;
    void addRecentFile(const std::string& path);

    // Window state
    [[nodiscard]] int getWindowWidth() const;
    [[nodiscard]] int getWindowHeight() const;
    [[nodiscard]] bool getWindowMaximized() const;
    void setWindowState(int width, int height, bool maximized);

    // ImGui settings path (same directory as config.toml)
    const std::string& getImGuiIniPath();

private:
    template <typename>
    static constexpr bool dependentFalse = false;

    [[nodiscard]] const toml::node* findNode(std::string_view key) const;
    std::pair<toml::table*, std::string> resolveParentTableForWrite(std::string_view key);
    std::pair<toml::table*, std::string> resolveParentTableForArrayWrite(std::string_view key);

    StoragePaths storage_paths_;
    std::filesystem::path config_path_;
    toml::table config_;
    bool dirty_ = false;
    std::string imgui_ini_path_; // Stable string for ImGui IniFilename pointer

    static constexpr size_t MAX_RECENT_FILES = Config::Data::MAX_RECENT_FILES;
};

} // namespace Services
} // namespace MapEditor
