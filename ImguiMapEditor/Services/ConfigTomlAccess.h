#pragma once

#include "Services/ConfigService.h"

#include <string_view>
#include <toml++/toml.hpp>

namespace MapEditor::Services {

struct ConfigTomlAccess {
    [[nodiscard]] static const toml::array*
    getArray(const ConfigService& config, std::string_view key) {
        return static_cast<const toml::array*>(config.getArrayErased(key));
    }

    static void setArray(ConfigService& config, std::string_view key,
                         toml::array value) {
        config.setArrayErased(key, &value);
    }
};

[[nodiscard]] inline const toml::array*
getConfigArray(const ConfigService& config, std::string_view key) {
    return ConfigTomlAccess::getArray(config, key);
}

inline void setConfigArray(ConfigService& config, std::string_view key,
                           toml::array value) {
    ConfigTomlAccess::setArray(config, key, std::move(value));
}

} // namespace MapEditor::Services
