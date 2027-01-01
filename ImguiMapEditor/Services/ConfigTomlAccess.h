#pragma once

#include "Services/ConfigService.h"

#include <string_view>
#include <toml++/toml.hpp>

namespace MapEditor::Services {

[[nodiscard]] inline const toml::array*
getConfigArray(const ConfigService& config, std::string_view key) {
    return config.getArrayAs<toml::array>(key);
}

} // namespace MapEditor::Services
