#pragma once

#include "Domain/MenuBarDefinition.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::IO {

struct MenuBarLoadResult {
    bool success = false;
    Domain::MenuBarDefinition definition;
    std::vector<std::string> warnings;
    std::string error;
};

/**
 * Loads a menu bar definition tree from a TOML file or string.
 * Operates strictly on pure data (Domain::MenuBarDefinition).
 */
class MenuBarTomlReader {
public:
    [[nodiscard]] static MenuBarLoadResult loadFromFile(const std::filesystem::path& path);
    [[nodiscard]] static MenuBarLoadResult loadFromString(std::string_view toml_text,
                                                          std::string_view source_name = "<memory>");
};

} // namespace MapEditor::IO
