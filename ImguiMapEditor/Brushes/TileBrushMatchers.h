#pragma once

#include "Brushes/BrushPickTypes.h"
#include "Brushes/Core/BrushId.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Enums/BrushEnums.h"
#include <optional>
#include <string>
#include <vector>

namespace MapEditor::Domain {
class Item;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Brushes {

class BrushRegistry;
class BuiltinBrushSet;
class GroundBrush;

/**
 * Stateless item/ground/border/door tile-matching primitives shared by
 * BrushTileResolver and BrushRegistry (zero `const_cast`).
 */
namespace TileBrushMatchers {

[[nodiscard]] IBrush *resolveNonRawOwnerMut(const Domain::Item *item,
                                            const BrushRegistry &registry);

[[nodiscard]] std::optional<ResolvedBrushSelection>
makeSelection(IBrush *brush, BrushPickMode mode, std::string displayName = {});

[[nodiscard]] std::optional<ResolvedBrushSelection>
selectBrushById(const BrushRegistry *registry, BrushId brushId,
                BrushPickMode mode);

[[nodiscard]] IBrush *findOwnedItemBrushByType(const Domain::Tile &tile,
                                               const BrushRegistry *registry,
                                               BrushType type,
                                               bool collectionOnly = false);

[[nodiscard]] IBrush *findItemBrushByType(const Domain::Tile &tile,
                                          BrushRegistry *registry,
                                          BrushType type,
                                          bool collectionOnly = false);

[[nodiscard]] std::optional<ResolvedBrushSelection>
selectPreferredBrushByType(BrushRegistry *registry, BrushType type,
                           BrushPickMode mode,
                           const Domain::Item *preferredItem,
                           bool collectionOnly = false);

[[nodiscard]] std::optional<ResolvedBrushSelection>
selectBorderBrush(const BrushRegistry *registry, const Domain::Tile &tile,
                  const Domain::Item *preferredItem);

[[nodiscard]] std::optional<ResolvedBrushSelection>
selectGroundBrush(const BrushRegistry *registry, const Domain::Tile &tile);

[[nodiscard]] std::optional<ResolvedBrushSelection>
selectRawBrush(const Domain::Tile &tile, const Domain::Item *preferredItem);

[[nodiscard]] std::optional<ResolvedBrushSelection>
selectCollectionBrush(BrushRegistry *registry, const Domain::Tile &tile,
                      const Domain::Item *preferredItem);

[[nodiscard]] std::vector<GroundBrush *>
findBorderGroundsForItem(const BrushRegistry &registry,
                         const Domain::Item *item);

[[nodiscard]] std::vector<IBrush *>
resolveGroundBrushesFromTile(const BrushRegistry *registry,
                             const Domain::Tile &tile,
                             const Domain::Item *preferredItem);

[[nodiscard]] IBrush *
resolveRegistryBrushForTile(const BrushRegistry &registry,
                            const Domain::Tile &tile, bool includeHouse);

[[nodiscard]] DoorType getDoorTypeForItem(const Domain::Item &item,
                                          const BrushRegistry *registry);

[[nodiscard]] DoorType getDoorTypeForTile(const Domain::Tile &tile,
                                          const BrushRegistry *registry);

} // namespace TileBrushMatchers

} // namespace MapEditor::Brushes
