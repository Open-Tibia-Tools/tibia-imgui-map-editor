#include "GroundBrush.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/BrushUtils.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include <algorithm>
#include <unordered_set>

namespace MapEditor::Brushes {

void GroundBrush::applySpecificCases(
    Domain::Tile &tile,
    const std::vector<SpecificCaseWorkItem> &specificCases) const {
  const auto resolveTypeById =
      [this](uint16_t itemId) -> const Domain::ItemType * {
    const auto *cd = registry_.getClientDataService();
    return cd ? cd->getItemTypeByServerId(itemId) : nullptr;
  };
  const auto resolveItemType =
      [&](const Domain::Item *item) -> const Domain::ItemType * {
    if (!item) return nullptr;
    if (const auto *t = item->getType()) return t;
    return resolveTypeById(static_cast<uint16_t>(item->getServerId()));
  };
  const auto getBorderBaseGroundId = [&](const Domain::Item *item) -> uint16_t {
    const auto *t = resolveItemType(item);
    return (t && t->isGround()) ? t->border_base_ground_id : uint16_t{0};
  };
  const auto setItemIdPreservingOwner = [&](Domain::Item *item, uint16_t itemId) {
    if (!item || itemId == 0) return;
    item->setServerId(itemId);
    if (const auto *t = resolveTypeById(itemId)) {
      item->setType(t);
      item->setClientId(t->client_id);
    }
  };
  const auto makeBorderCtx = [&](const GroundBrush *ownerBrush) {
    DrawContext borderCtx;
    borderCtx.clientData = registry_.getClientDataService();
    borderCtx.brushRegistry = &registry_;
    borderCtx.ownerBrushId = registry_.getBrushId(ownerBrush);
    return borderCtx;
  };
  const auto updateItemType = [&](Domain::Item *item, uint16_t itemId,
                                  const GroundBrush *ownerBrush) {
    if (!item) return;
    setItemIdPreservingOwner(item, itemId);
    item->setOwnerBrushId(registry_.getBrushId(ownerBrush));
  };
  const auto isBorderLikeItem = [this](const Domain::Item *item) {
    if (!item) return false;
    const uint16_t sid = static_cast<uint16_t>(item->getServerId());
    if (registry_.getBorderItemMetadata(sid) != nullptr) return true;
    for (auto *b : registry_.getBrushesForItem(sid)) {
      if (auto *gb = dynamic_cast<const GroundBrush *>(b);
          gb && gb->isBorderItem(sid)) {
        return true;
      }
    }
    return false;
  };
  const auto matchesSpecific = [&](const Domain::Item *item,
                                   const SpecificCaseBlock &sc) {
    if (!item) return false;
    const uint16_t sid = static_cast<uint16_t>(item->getServerId());
    if (sc.getMatchGroup() != 0) {
      if (const auto *md = registry_.getBorderItemMetadata(sid);
          md && md->group == sc.getMatchGroup() &&
          md->alignment == sc.getGroupMatchAlignment()) {
        return true;
      }
    }
    const auto &itemsToMatch = sc.getItemsToMatch();
    return std::ranges::find(itemsToMatch, sid) != itemsToMatch.end();
  };
  const auto matchesActionTarget = [&](const Domain::Item *item,
                                       const SpecificCaseBlock &sc) {
    if (!item) return false;
    const auto &itemsToMatch = sc.getItemsToMatch();
    if (!itemsToMatch.empty()) {
      const uint16_t sid = static_cast<uint16_t>(item->getServerId());
      return std::ranges::find(itemsToMatch, sid) != itemsToMatch.end();
    }
    return matchesSpecific(item, sc);
  };

  for (const auto &workItem : specificCases) {
    const auto *sc = workItem.specificCase;
    if (!sc || sc->getRequiredMatchCount() == 0) {
      continue;
    }

    std::unordered_set<const Domain::Item *> matchedPtrs;
    size_t matches = 0;
    if (const auto *ground = tile.getGround();
        ground && !ground->isInvalidOtbmItem() && isBorderLikeItem(ground) &&
        matchesSpecific(ground, *sc) && matchedPtrs.insert(ground).second) {
      ++matches;
    }
    for (size_t index = 0; index < tile.getItemCount(); ++index) {
      const auto *item = tile.getItem(index);
      if (isBorderLikeItem(item) && matchesSpecific(item, *sc) &&
          matchedPtrs.insert(item).second) {
        ++matches;
      }
    }
    if (matches < sc->getRequiredMatchCount()) {
      continue;
    }

    bool replaced = sc->isDeleteAll();
    uint16_t pendingOverlayBorder = 0;
    if (auto *ground = tile.getGround();
        ground && !ground->isInvalidOtbmItem() && isBorderLikeItem(ground) &&
        matchesActionTarget(ground, *sc)) {
      const uint16_t groundBaseId = getBorderBaseGroundId(ground);
      if (!replaced && sc->getToReplaceId() != 0 &&
          ground->getServerId() == sc->getToReplaceId() &&
          sc->getWithId() != 0) {
        const auto withId = static_cast<uint16_t>(sc->getWithId());
        const auto *withType = resolveTypeById(withId);
        if (withType && withType->isGround()) {
          setItemIdPreservingOwner(ground, withId);
        } else {
          if (groundBaseId != 0) {
            setItemIdPreservingOwner(ground, groundBaseId);
          }
          pendingOverlayBorder = withId;
        }
        replaced = true;
      } else if ((sc->isDeleteAll() || !sc->keepBorder()) && groundBaseId != 0) {
        setItemIdPreservingOwner(ground, groundBaseId);
      }
    }

    size_t index = 0;
    while (index < tile.getItemCount()) {
      auto *item = tile.getItem(index);
      if (!isBorderLikeItem(item) || !matchesActionTarget(item, *sc)) {
        ++index;
        continue;
      }
      if (!replaced && sc->getToReplaceId() != 0 &&
          item->getServerId() == sc->getToReplaceId() && sc->getWithId() != 0) {
        updateItemType(item, static_cast<uint16_t>(sc->getWithId()),
                       workItem.ownerBrush);
        replaced = true;
        ++index;
        continue;
      }
      if (sc->isDeleteAll() || !sc->keepBorder()) {
        tile.removeItem(index);
        continue;
      }
      ++index;
    }

    if (pendingOverlayBorder != 0) {
      bool exists = false;
      for (size_t i = 0; i < tile.getItemCount(); ++i) {
        if (const auto *existing = tile.getItem(i);
            existing && existing->getServerId() == pendingOverlayBorder) {
          exists = true;
          break;
        }
      }
      if (!exists) {
        tile.insertItem(0, Types::createTypedItem(
                               makeBorderCtx(workItem.ownerBrush),
                               pendingOverlayBorder));
      }
    }
  }
}

} // namespace MapEditor::Brushes
