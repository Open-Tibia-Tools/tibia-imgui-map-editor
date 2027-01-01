#pragma once

#include "Core/Config.h"
#include "Services/StoragePaths.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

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
    ConfigService();
    explicit ConfigService(std::filesystem::path config_path);
    explicit ConfigService(const StoragePaths& storage_paths);
    ~ConfigService();

    ConfigService(const ConfigService&) = delete;
    ConfigService& operator=(const ConfigService&) = delete;
    ConfigService(ConfigService&&) noexcept;
    ConfigService& operator=(ConfigService&&) noexcept;

    // Load/save configuration
    bool load();
    bool save();

    // File path management
    void setConfigPath(const std::filesystem::path& path);
    const std::filesystem::path& getConfigPath() const { return config_path_; }

    // Generic value access (dotted keys map to [section] key; undotted keys map to [general])
    template <typename T>
    T get(const std::string& key, const T& default_value = T{}) const {
        using Decayed = std::decay_t<T>;
        if constexpr (std::is_same_v<Decayed, bool>) {
            return getBool(key, default_value);
        } else if constexpr (std::is_integral_v<Decayed>) {
            return static_cast<T>(getInt64(key, static_cast<int64_t>(default_value)));
        } else if constexpr (std::is_floating_point_v<Decayed>) {
            return static_cast<T>(getDouble(key, static_cast<double>(default_value)));
        } else if constexpr (std::is_same_v<Decayed, std::string>) {
            return getString(key, default_value);
        } else if constexpr (std::is_same_v<Decayed, std::vector<std::string>>) {
            return getStringList(key, default_value);
        } else {
            static_assert(dependentFalse<T>, "Unsupported ConfigService::get<T> type");
        }
    }

    template <typename T>
    void set(const std::string& key, const T& value) {
        using Decayed = std::decay_t<T>;
        if constexpr (std::is_same_v<Decayed, bool>) {
            setBool(key, value);
        } else if constexpr (std::is_integral_v<Decayed>) {
            setInt64(key, static_cast<int64_t>(value));
        } else if constexpr (std::is_floating_point_v<Decayed>) {
            setDouble(key, static_cast<double>(value));
        } else if constexpr (std::is_array_v<T> &&
                             std::is_same_v<std::remove_cv_t<std::remove_extent_t<T>>, char>) {
            setString(key, std::string_view(value));
        } else if constexpr (std::is_same_v<Decayed, const char*> ||
                             std::is_same_v<Decayed, char*>) {
            setString(key, value ? std::string_view(value) : std::string_view{});
        } else if constexpr (std::is_same_v<Decayed, std::string> ||
                             std::is_same_v<Decayed, std::string_view>) {
            setString(key, value);
        } else if constexpr (std::is_same_v<Decayed, std::vector<std::string>>) {
            setStringList(key, value);
        } else {
            static_assert(dependentFalse<T>, "Unsupported ConfigService::set<T> type");
        }
    }

    // Structured TOML array access (undotted keys map to root [[key]] array-of-tables)
    template <typename TomlArray>
    [[nodiscard]] const TomlArray* getArrayAs(std::string_view key) const {
        return static_cast<const TomlArray*>(getArrayErased(key));
    }

    template <typename TomlArray>
    void setArray(std::string_view key, TomlArray value) {
        setArrayErased(key, &value);
    }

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

    [[nodiscard]] bool getBool(std::string_view key, bool default_value) const;
    [[nodiscard]] int64_t getInt64(std::string_view key, int64_t default_value) const;
    [[nodiscard]] double getDouble(std::string_view key, double default_value) const;
    [[nodiscard]] std::string getString(std::string_view key,
                                        const std::string& default_value) const;
    [[nodiscard]] std::vector<std::string> getStringList(
        std::string_view key, const std::vector<std::string>& default_value) const;

    void setBool(std::string_view key, bool value);
    void setInt64(std::string_view key, int64_t value);
    void setDouble(std::string_view key, double value);
    void setString(std::string_view key, std::string_view value);
    void setStringList(std::string_view key, const std::vector<std::string>& value);

    [[nodiscard]] const void* getArrayErased(std::string_view key) const;
    void setArrayErased(std::string_view key, void* moved_toml_array);

    struct Impl;
    std::unique_ptr<Impl> impl_;
    StoragePaths storage_paths_;
    std::filesystem::path config_path_;
    bool dirty_ = false;
    std::string imgui_ini_path_; // Stable string for ImGui IniFilename pointer

    static constexpr size_t MAX_RECENT_FILES = Config::Data::MAX_RECENT_FILES;
};

} // namespace Services
} // namespace MapEditor
