#pragma once

#include <string_view>

namespace MapEditor::Presentation {

/**
 * Resolve a logical icon name from data/menubar.toml (e.g. "floppy-disk")
 * to its FontAwesome 6 UTF-8 glyph literal. Returns empty view if unknown.
 */
[[nodiscard]] std::string_view resolveMenuBarIcon(std::string_view icon_name) noexcept;

} // namespace MapEditor::Presentation
