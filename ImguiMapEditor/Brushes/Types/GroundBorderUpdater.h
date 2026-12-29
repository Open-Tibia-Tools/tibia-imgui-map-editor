#pragma once

#include <random>

namespace MapEditor::Domain {
class ChunkedMap;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Brushes {

class BrushRegistry;
struct DrawContext;

/**
 * Rebuilds ground border clusters, fuses compatible BorderBrush items, emits
 * sorted border items, and dispatches specific-case rules for a tile.
 */
class GroundBorderUpdater {
public:
  explicit GroundBorderUpdater(BrushRegistry &registry) noexcept;

  void updateTileBorders(Domain::ChunkedMap &map, Domain::Tile &tile,
                         std::mt19937 *rng = nullptr,
                         const DrawContext *ctx = nullptr) const;

  /**
   * Returns true when `tile` contains any ground-border item or BorderBrush-owned
   * item in its stacked item list. Used to guard RME-exact interior fast-paths
   * when `mergeBorderBrush` or stale-border cleanup must run.
   */
  [[nodiscard]] static bool
  hasAnyBorderOrBorderBrushItem(const Domain::Tile &tile,
                                const BrushRegistry &registry) noexcept;

private:
  BrushRegistry &registry_;
};

} // namespace MapEditor::Brushes
