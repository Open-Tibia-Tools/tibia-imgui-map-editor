#pragma once

#include "Brushes/BrushPickTypes.h"
#include "Brushes/Enums/BrushEnums.h"
#include <optional>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
class Item;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Brushes {

class BrushRegistry;
class BuiltinBrushSet;
class IBrush;

/**
 * Stateless tile-to-brush resolver unifying Smart/specific pick modes,
 * ground-brush border discovery, door-type inference, and registry-level tile
 * brush lookup (zero `const_cast`).
 */
class BrushTileResolver {
public:
  struct Context {
    const Domain::ChunkedMap *map = nullptr;
    BrushRegistry *registry = nullptr;
    BuiltinBrushSet *builtins = nullptr;
  };

  [[nodiscard]] static std::optional<ResolvedBrushSelection>
  resolveBrushFromTile(const Context &ctx, const Domain::Tile &tile,
                       BrushPickMode mode = BrushPickMode::Smart,
                       const Domain::Item *preferredItem = nullptr);

  [[nodiscard]] static BrushCandidateList
  resolveBrushesFromTile(const Context &ctx, const Domain::Tile &tile,
                         BrushPickMode mode,
                         const Domain::Item *preferredItem = nullptr);

  [[nodiscard]] static std::vector<const IBrush *>
  resolveGroundBrushesFromTile(const BrushRegistry *registry,
                               const Domain::Tile &tile,
                               const Domain::Item *preferredItem = nullptr);

  [[nodiscard]] static const IBrush *
  resolveRegistryBrushForTile(const BrushRegistry &registry,
                              const Domain::Tile &tile,
                              bool includeHouse = true);

  [[nodiscard]] static DoorType
  getDoorTypeForItem(const Domain::Item &item, const BrushRegistry *registry);

  [[nodiscard]] static DoorType
  getDoorTypeForTile(const Domain::Tile &tile, const BrushRegistry *registry);
};

} // namespace MapEditor::Brushes
