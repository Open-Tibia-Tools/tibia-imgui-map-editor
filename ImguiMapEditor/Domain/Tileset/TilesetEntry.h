#pragma once

#include "Core/BrushId.h"
#include <string>
#include <utility>
#include <variant>

namespace MapEditor::Domain::Tileset {

/**
 * Represents a named separator line in a tileset category.
 * Used for visual organization of tiles within a category.
 */
struct TilesetSeparator {
  std::string name; // Display label, e.g. "--- Floor Tiles ---"

  TilesetSeparator() = default;
  explicit TilesetSeparator(std::string separatorName)
      : name(std::move(separatorName)) {}
};

/**
 * A tileset category entry can be either:
 * - A brush handle (Core::BrushId)
 * - A separator (visual divider with optional name)
 */
using TilesetEntry = std::variant<Core::BrushId, TilesetSeparator>;

/**
 * Helper functions for working with TilesetEntry
 */
[[nodiscard]] inline bool isSeparator(const TilesetEntry &entry) noexcept {
  return std::holds_alternative<TilesetSeparator>(entry);
}

[[nodiscard]] inline bool isBrush(const TilesetEntry &entry) noexcept {
  return std::holds_alternative<Core::BrushId>(entry);
}

[[nodiscard]] inline Core::BrushId getBrushId(const TilesetEntry &entry) {
  return std::get<Core::BrushId>(entry);
}

[[nodiscard]] inline const TilesetSeparator &
getSeparator(const TilesetEntry &entry) {
  return std::get<TilesetSeparator>(entry);
}

} // namespace MapEditor::Domain::Tileset
