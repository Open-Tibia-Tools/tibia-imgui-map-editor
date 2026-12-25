#pragma once

#include "Brushes/BrushPickTypes.h"
#include "Brushes/BrushTileResolver.h"

namespace MapEditor::Domain {
class Item;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Brushes {

/**
 * Collects all matching brush candidates on a tile for a given BrushPickMode in
 * strict visual top-to-bottom tile stack order (OnTop -> Common -> OnBottom ->
 * Ground last), without mutating BrushRegistry.
 *
 * `primaryIndex` identifies the candidate corresponding to `preferredItem`
 * (the item/entity under selection) so context menu headers can display its
 * concrete sprite and select it on direct click without reordering the list.
 */
[[nodiscard]] BrushCandidateList
collectBrushCandidatesFromTile(const BrushTileResolver::Context &ctx,
                               const Domain::Tile &tile, BrushPickMode mode,
                               const Domain::Item *preferredItem = nullptr);

} // namespace MapEditor::Brushes
