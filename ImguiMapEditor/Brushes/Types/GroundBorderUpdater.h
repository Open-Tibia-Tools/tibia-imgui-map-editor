#pragma once

namespace MapEditor::Domain {
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Brushes {

class BrushRegistry;

namespace GroundBorderUpdater {

/**
 * Returns true when `tile` contains any ground-border item or BorderBrush-owned
 * item in its stacked item list. Used to guard RME-exact interior fast-paths
 * when `mergeBorderBrush` or stale-border cleanup must run.
 */
[[nodiscard]] bool
hasAnyBorderOrBorderBrushItem(const Domain::Tile &tile,
                              const BrushRegistry &registry) noexcept;

} // namespace GroundBorderUpdater
} // namespace MapEditor::Brushes
