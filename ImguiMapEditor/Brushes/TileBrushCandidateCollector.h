#pragma once

#include "Brushes/BrushPickTypes.h"
#include "Brushes/BrushTileResolver.h"
#include <optional>
#include <vector>

namespace MapEditor::Domain {
class Item;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Brushes {

class BrushRegistry;
class BuiltinBrushSet;

struct ItemBrushCandidateContext {
  const BrushRegistry *registry = nullptr;
  const BuiltinBrushSet *builtins = nullptr;
  bool allowRegistryDoorFallback = false;
  bool collectionOnly = false;
};

/**
 * Builds a RAW brush selection for a single valid item (or nullopt).
 */
[[nodiscard]] std::optional<ResolvedBrushSelection>
makeRawItemBrushSelection(const Domain::Item &item);

/**
 * Collects unique matching brush candidates for a single tile item and
 * BrushPickMode (Raw, Ground, Border, Wall, WallDecoration, Doodad, Carpet,
 * Table, Door) without mutating BrushRegistry.
 */
void collectItemBrushCandidates(const ItemBrushCandidateContext &ctx,
                                const Domain::Tile &tile,
                                const Domain::Item &item, bool isGround,
                                BrushPickMode mode,
                                std::vector<ResolvedBrushSelection> &out);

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
