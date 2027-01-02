#pragma once

#include "Core/BrushId.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Domain/Position.h"
#include <cstdint>
#include <functional>
#include <optional>
#include <random>
#include <span>

namespace MapEditor::Domain {
class ChunkedMap;
class Item;
struct Position;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Brushes {

class BrushRegistry;
class WallBrush;

/**
 * Recalculates wall neighbor connectivity, alignment selection, stack-tier
 * preservation, and consecutive wall decoration syncing.
 */
class WallConnectivityRebuilder {
public:
  explicit WallConnectivityRebuilder(BrushRegistry &registry) noexcept;

  void rebuildAround(const WallBrush &brush, Domain::ChunkedMap &map,
                     Domain::Position center) const;
  void rebuildTiles(const WallBrush &brush, Domain::ChunkedMap &map,
                    std::span<const Domain::Position> positions,
                    std::mt19937 *rng = nullptr) const;
  void rebuildTile(const WallBrush &brush, Domain::ChunkedMap &map,
                   const Domain::Position &pos,
                   std::mt19937 *rng = nullptr) const;

  [[nodiscard]] bool isWallGroupItem(const WallBrush &brush,
                                     uint16_t itemId) const;
  [[nodiscard]] bool isHateItemForGroup(const WallBrush &brush,
                                        uint16_t itemId) const;
  [[nodiscard]] bool tileHasWallGroup(const WallBrush &brush,
                                      const Domain::Tile *tile) const;

  static void updateWallItemVisualsKeepingOrder(Domain::Tile &tile,
                                                Domain::Item *wallItem,
                                                const BrushRegistry &registry,
                                                uint16_t newId,
                                                BrushId ownerBrushId);
  static bool updateConsecutiveDecorations(
      const BrushRegistry &registry, Domain::Tile &tile, Domain::Item *baseItem,
      const std::function<std::optional<uint16_t>(const WallBrush &,
                                                  const Domain::Item &)>
          &resolveItemId);

private:
  BrushRegistry &registry_;
};

} // namespace MapEditor::Brushes
