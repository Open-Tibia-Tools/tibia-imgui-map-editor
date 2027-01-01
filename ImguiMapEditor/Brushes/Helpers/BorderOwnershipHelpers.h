#pragma once

/**
 * @file BorderOwnershipHelpers.h
 * @brief Ownership-aware disambiguation helpers for ground borders and aligned
 *        brushes (carpet, table, wall).
 *
 * Resolves `(tiny)` CarpetBrush <-> `borders.xml` ID collisions and shared
 * DoodadBrush <-> TableBrush IDs using `Item::getOwnerBrushId()`.
 * Unowned legacy OTBM items (`InvalidBrushId`), stale/missing owner IDs, and
 * `Raw`-owned items fall through consistently to registered server ID bindings
 * while treating colliding border IDs conservatively as ground borders.
 */

#include "Brushes/BrushRegistry.h"
#include "Core/BrushId.h"
#include "Brushes/Core/IBrush.h"
#include "Domain/Item.h"
#include <cstdint>
#include <type_traits>

namespace MapEditor::Brushes::Helpers {

/**
 * Return `item`'s server ID as `uint16_t`, or `0` if `item` is null or its
 * server ID exceeds the 16-bit OTBM server ID range (`0xFFFF`).
 */
[[nodiscard]] inline uint16_t
tryGetServerId16(const Domain::Item *item) noexcept {
  if (!item) {
    return 0;
  }
  const uint32_t sid = item->getServerId();
  return sid <= 0xFFFFu ? static_cast<uint16_t>(sid) : 0u;
}

namespace Detail {

template <typename RegistryT>
[[nodiscard]] inline auto
resolveNonRawOwnerMutable(const Domain::Item *item,
                          RegistryT &registry) noexcept
    -> std::conditional_t<std::is_const_v<RegistryT>, const IBrush *,
                          IBrush *> {
  if (!item) {
    return nullptr;
  }
  const BrushId ownerId = item->getOwnerBrushId();
  if (ownerId == InvalidBrushId) {
    return nullptr;
  }
  auto *owner = registry.getBrushById(ownerId);
  if (!owner || owner->getType() == BrushType::Raw) {
    return nullptr;
  }
  return owner;
}

template <typename RegistryT>
[[nodiscard]] inline auto
resolveAlignedBrushForItemImpl(const Domain::Item *item, RegistryT &registry,
                               BrushType expectedType) noexcept
    -> std::conditional_t<std::is_const_v<RegistryT>, const IBrush *,
                          IBrush *> {
  const uint16_t sid = tryGetServerId16(item);
  if (sid == 0) {
    return nullptr;
  }
  if (auto *owner = resolveNonRawOwnerMutable(item, registry)) {
    return owner->getType() == expectedType ? owner : nullptr;
  }
  if (expectedType == BrushType::Carpet &&
      registry.isRegisteredBorderItem(sid)) {
    return nullptr;
  }
  for (auto *brush : registry.getRegisteredBrushesForItem(sid)) {
    if (brush && brush->getType() == expectedType) {
      return brush;
    }
  }
  return nullptr;
}

} // namespace Detail

/**
 * Resolve `item`'s explicit non-Raw owner brush, or `nullptr` if unowned,
 * stale/missing in `registry`, or owned by a `Raw` brush.
 */
[[nodiscard]] inline const IBrush *
resolveNonRawOwner(const Domain::Item *item,
                   const BrushRegistry &registry) noexcept {
  return Detail::resolveNonRawOwnerMutable(item, registry);
}

/**
 * Resolve `item`'s explicit `BorderBrush` owner, or `nullptr` if not explicitly
 * owned by a `BorderBrush`.
 */
[[nodiscard]] inline const IBrush *
resolveBorderBrushOwner(const Domain::Item *item,
                        const BrushRegistry &registry) noexcept {
  const auto *owner = resolveNonRawOwner(item, registry);
  return (owner && owner->getType() == BrushType::Border) ? owner : nullptr;
}

/**
 * Return true iff `item` is explicitly owned by a `BorderBrush`.
 */
[[nodiscard]] inline bool
isItemBorderBrushOwned(const Domain::Item *item,
                       const BrushRegistry &registry) noexcept {
  return resolveBorderBrushOwner(item, registry) != nullptr;
}

/**
 * Return true iff `item` should be treated as a ground/optional border item.
 *
 * - Explicit non-Raw owner: true ONLY when the owner is `Ground` or
 *   `OptionalBorder` (so `CarpetBrush`-owned `(tiny)` items are never treated
 *   as ground borders).
 * - Unowned, stale, or `Raw`-owned: conservative fallback to
 *   `registry.isRegisteredBorderItem(serverId)`.
 */
[[nodiscard]] inline bool isItemGroundBorder(const Domain::Item *item,
                                             const BrushRegistry &registry) {
  const uint16_t sid = tryGetServerId16(item);
  if (sid == 0) {
    return false;
  }
  if (const auto *owner = resolveNonRawOwner(item, registry)) {
    return owner->getType() == BrushType::Ground ||
           owner->getType() == BrushType::OptionalBorder;
  }
  return registry.isRegisteredBorderItem(sid);
}

/**
 * Return true iff `item` belongs to any `CarpetBrush`, without misclassifying
 * ground borders that happen to share server IDs with `(tiny)` carpets.
 *
 * - Explicit non-Raw owner: true iff owner has `BrushType::Carpet`.
 * - Unowned/stale/Raw colliding border ID: true ONLY if `activeCarpetBrush`
 *   is provided and `activeCarpetBrush->ownsItem(item)` (so unrelated carpets
 *   never wipe unowned shoreline borders while active `(tiny)` carpets still
 *   recognize their own unowned items).
 * - Unowned/stale/Raw non-border ID: true iff any registered brush for that
 *   server ID has `BrushType::Carpet`.
 */
[[nodiscard]] inline bool
isItemAnyCarpet(const Domain::Item *item, const BrushRegistry &registry,
                const IBrush *activeCarpetBrush = nullptr) {
  const uint16_t sid = tryGetServerId16(item);
  if (sid == 0) {
    return false;
  }
  if (const auto *owner = resolveNonRawOwner(item, registry)) {
    return owner->getType() == BrushType::Carpet;
  }
  if (registry.isRegisteredBorderItem(sid)) {
    return activeCarpetBrush != nullptr && activeCarpetBrush->ownsItem(item);
  }
  for (auto *brush : registry.getRegisteredBrushesForItem(sid)) {
    if (brush && brush->getType() == BrushType::Carpet) {
      return true;
    }
  }
  return false;
}

/**
 * Ownership gate for `IBrush::ownsItem` on aligned brushes (Carpet/Table).
 *
 * Rejects items explicitly owned by another non-Raw brush (protecting
 * `GroundBrush` borders and `DoodadBrush` shared IDs). Callers still check
 * their own `ownedItemIds_` set.
 */
[[nodiscard]] inline bool
isItemOwnedByExactBrush(const Domain::Item *item, const IBrush &brush,
                        const BrushRegistry &registry) {
  if (!item) {
    return false;
  }
  const auto *owner = resolveNonRawOwner(item, registry);
  return owner == nullptr || owner == &brush;
}

/**
 * Resolve the aligned brush of `expectedType` responsible for `item`.
 *
 * - Explicit non-Raw owner: returns `owner` if its type matches
 *   `expectedType`, otherwise `nullptr`.
 * - Unowned, stale, or Raw-owned: when `expectedType == BrushType::Carpet` and
 *   the item's server ID is a registered ground border, returns `nullptr`
 *   (never hijacks unowned ground borders on Move/Paste/Rebuild). Otherwise
 *   returns the first registered brush matching `expectedType`.
 */
[[nodiscard]] inline const IBrush *
resolveAlignedBrushForItem(const Domain::Item *item,
                           const BrushRegistry &registry,
                           BrushType expectedType) noexcept {
  return Detail::resolveAlignedBrushForItemImpl(item, registry, expectedType);
}

[[nodiscard]] inline IBrush *
resolveAlignedBrushForItem(const Domain::Item *item, BrushRegistry &registry,
                           BrushType expectedType) noexcept {
  return Detail::resolveAlignedBrushForItemImpl(item, registry, expectedType);
}

/**
 * Return true iff `item` belongs to an aligned structure brush (`Wall`,
 * `Carpet`, `Table`, or explicit `BorderBrush` ownership) whose neighbors
 * require alignment rebuild after selection move/paste/delete.
 */
[[nodiscard]] inline bool
isItemAlignedStructure(const Domain::Item *item,
                       const BrushRegistry &registry) noexcept {
  return resolveAlignedBrushForItem(item, registry, BrushType::Wall) !=
             nullptr ||
         resolveAlignedBrushForItem(item, registry, BrushType::Carpet) !=
             nullptr ||
         resolveAlignedBrushForItem(item, registry, BrushType::Table) !=
             nullptr ||
         isItemBorderBrushOwned(item, registry);
}

} // namespace MapEditor::Brushes::Helpers
