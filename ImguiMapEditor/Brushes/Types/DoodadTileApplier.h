#pragma once

#include "Brushes/Types/DoodadBrush.h"
#include <random>

namespace MapEditor::Domain {
class ChunkedMap;
class Item;
struct Position;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Brushes {

class BrushRegistry;

/**
 * Executes doodad tile mutations (placement plans, single-tile undraw, planned
 * erases), erase eligibility checks, and snapshot-safe two-phase ground/wall
 * redo-border rebuilds on a ChunkedMap.
 */
class DoodadTileApplier {
public:
  explicit DoodadTileApplier(BrushRegistry &registry) noexcept;

  [[nodiscard]] bool
  shouldEraseDoodadItem(const DoodadBrush &brush, const Domain::Item *item,
                        DoodadBrush::EraseOptions options) const;

  [[nodiscard]] static bool
  itemOwnerNeedsRedoBorders(const BrushRegistry &registry,
                            const Domain::Item *item);

  bool applyPlacementPlan(const DoodadBrush &brush, Domain::ChunkedMap &map,
                          const Domain::Position &center,
                          const DoodadBrush::PlacementPlan &plan,
                          const DrawContext &ctx) const;

  bool undrawTile(const DoodadBrush &brush, Domain::ChunkedMap &map,
                  Domain::Tile *tile, DoodadBrush::EraseOptions options,
                  bool autoBorder) const;

  bool applyErasePlan(const DoodadBrush &brush, Domain::ChunkedMap &map,
                      const DoodadBrush::ErasePlan &plan,
                      DoodadBrush::EraseOptions options,
                      bool autoBorder) const;

  void rebuildBrushesAtPosition(Domain::ChunkedMap &map,
                                const Domain::Position &position,
                                std::mt19937 *rng) const;

private:
  BrushRegistry &registry_;
};

} // namespace MapEditor::Brushes
