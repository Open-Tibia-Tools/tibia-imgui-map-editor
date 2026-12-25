#pragma once
#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include <type_traits>

namespace MapEditor::Brushes {

struct ResolvedDoorTarget {
  WallBrush *wallBrush = nullptr;
  Domain::Item *item = nullptr;
};

struct ResolvedConstDoorTarget {
  const WallBrush *wallBrush = nullptr;
  const Domain::Item *item = nullptr;
};

namespace detail {

template <typename TileT>
inline auto resolveTileItemImpl(TileT *tile, const Domain::Item *preferredItem)
    -> std::conditional_t<std::is_const_v<TileT>, const Domain::Item *,
                          Domain::Item *> {
  if (!tile) {
    return nullptr;
  }

  if (preferredItem) {
    for (const auto &item : tile->getItems()) {
      if (item.get() == preferredItem) {
        return item.get();
      }
    }
  }

  for (auto it = tile->getItems().rbegin(); it != tile->getItems().rend();
       ++it) {
    if (*it) {
      return it->get();
    }
  }

  return nullptr;
}

template <typename ResultT, typename TileT, typename RegistryT>
inline ResultT resolveDoorTargetImpl(TileT *tile, RegistryT *registry,
                                     const Domain::Item *preferredItem) {
  if (!tile || !registry) {
    return {};
  }

  using WallPtr = decltype(ResultT{}.wallBrush);
  const auto resolveItem = [registry](const Domain::Item *item) -> WallPtr {
    if (!item) {
      return nullptr;
    }

    if (item->getOwnerBrushId() != InvalidBrushId) {
      if (auto *ownerWall =
              asBrush<WallBrush>(registry->getBrushById(item->getOwnerBrushId()));
          ownerWall && ownerWall->getType() != BrushType::WallDecoration &&
          ownerWall->findDoorForItem(item->getServerId()).has_value()) {
        return ownerWall;
      }
    }

    for (auto *brush : registry->getBrushesForItem(item->getServerId())) {
      auto *wallBrush = asBrush<WallBrush>(brush);
      if (wallBrush && wallBrush->getType() != BrushType::WallDecoration &&
          wallBrush->findDoorForItem(item->getServerId()).has_value()) {
        return wallBrush;
      }
    }

    return nullptr;
  };

  if (preferredItem) {
    for (const auto &item : tile->getItems()) {
      if (item.get() != preferredItem) {
        continue;
      }

      if (auto *wallBrush = resolveItem(item.get())) {
        return {.wallBrush = wallBrush, .item = item.get()};
      }
      return {};
    }
    return {};
  }

  for (auto it = tile->getItems().rbegin(); it != tile->getItems().rend();
       ++it) {
    if (!*it) {
      continue;
    }

    if (auto *wallBrush = resolveItem(it->get())) {
      return {.wallBrush = wallBrush, .item = it->get()};
    }
  }

  return {};
}

} // namespace detail

inline const Domain::Item *resolveTileItem(const Domain::Tile *tile,
                                           const Domain::Item *preferredItem) {
  return detail::resolveTileItemImpl(tile, preferredItem);
}

inline Domain::Item *resolveMutableTileItem(Domain::Tile *tile,
                                            const Domain::Item *preferredItem) {
  return detail::resolveTileItemImpl(tile, preferredItem);
}

inline ResolvedConstDoorTarget
resolveDoorTarget(const Domain::Tile *tile, const BrushRegistry *registry,
                  const Domain::Item *preferredItem) {
  return detail::resolveDoorTargetImpl<ResolvedConstDoorTarget>(tile, registry,
                                                                preferredItem);
}

inline ResolvedDoorTarget resolveDoorTarget(Domain::Tile *tile,
                                            BrushRegistry *registry,
                                            const Domain::Item *preferredItem) {
  return detail::resolveDoorTargetImpl<ResolvedDoorTarget>(tile, registry,
                                                           preferredItem);
}

} // namespace MapEditor::Brushes
