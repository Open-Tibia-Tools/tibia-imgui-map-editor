#include "GroundBrush.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/BrushUtils.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include <algorithm>
#include <optional>
#include <vector>

namespace MapEditor::Brushes {

namespace {

bool containsId(const std::vector<uint32_t> &ids, uint16_t sid) {
  return std::ranges::find(ids, static_cast<uint32_t>(sid)) != ids.end();
}

} // namespace

void GroundBrush::applySpecificCases(
    Domain::Tile &tile,
    const std::vector<SpecificCaseWorkItem> &specificCases) const {
  const auto resolveTypeById =
      [this](uint16_t itemId) -> const Domain::ItemType * {
    const auto *cd = registry_.getClientDataService();
    return cd ? cd->getItemTypeByServerId(itemId) : nullptr;
  };
  const auto setItemIdPreservingOwner = [&](Domain::Item *item,
                                            uint16_t itemId) {
    if (!item || itemId == 0) {
      return;
    }
    item->setServerId(itemId);
    if (const auto *t = resolveTypeById(itemId)) {
      item->setType(t);
      item->setClientId(t->client_id);
    }
    tile.markDirty();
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
    if (!item) {
      return;
    }
    setItemIdPreservingOwner(item, itemId);
    item->setOwnerBrushId(registry_.getBrushId(ownerBrush));
  };
  const auto isBorderLikeItem = [this](const Domain::Item *item) {
    return item && registry_.isRegisteredBorderItem(
                       static_cast<uint16_t>(item->getServerId()));
  };

  const auto matchesGroupCondition =
      [this](const Domain::Item *item,
             const SpecificCaseBlock::GroupCondition &cond) -> bool {
    if (!item || cond.group == 0 || cond.alignment == EdgeType::None) {
      return false;
    }
    const uint16_t sid = static_cast<uint16_t>(item->getServerId());
    if (item->getOwnerBrushId() != InvalidBrushId) {
      if (const auto *ownerGb = dynamic_cast<const GroundBrush *>(
              registry_.getBrushById(item->getOwnerBrushId()))) {
        if (const auto ownedGroup =
                ownerGb->findBorderGroupForItem(sid, cond.alignment);
            ownedGroup.has_value()) {
          return *ownedGroup == cond.group;
        }
      }
    }
    const auto *md = registry_.getBorderItemMetadata(sid);
    return md && md->group == cond.group && md->alignment == cond.alignment;
  };

  const auto matchesAnyItemCondition =
      [](const Domain::Item *item, const SpecificCaseBlock &sc) -> bool {
    if (!item) {
      return false;
    }
    const uint16_t sid = static_cast<uint16_t>(item->getServerId());
    for (const auto &cond : sc.getItemConditions()) {
      if (containsId(cond.candidateIds, sid)) {
        return true;
      }
    }
    return false;
  };

  const auto matchesAnyGroupCondition =
      [&](const Domain::Item *item, const SpecificCaseBlock &sc) -> bool {
    for (const auto &cond : sc.getGroupConditions()) {
      if (matchesGroupCondition(item, cond)) {
        return true;
      }
    }
    return false;
  };

  // Distinct-slot bipartite matching: every condition slot in `sc` must be
  // satisfied by a distinct border-like item on `tile`.
  const auto matchesAllDistinctConditions =
      [&](const SpecificCaseBlock &sc,
          const std::vector<const Domain::Item *> &candidates) -> bool {
    const auto &itemConds = sc.getItemConditions();
    const auto &groupConds = sc.getGroupConditions();
    const size_t totalSlots = itemConds.size() + groupConds.size();
    if (totalSlots == 0 || candidates.size() < totalSlots) {
      return false;
    }

    std::vector<uint8_t> used(candidates.size(), 0);
    auto backtrack = [&](auto &&self, size_t slotIdx) -> bool {
      if (slotIdx == totalSlots) {
        return true;
      }
      for (size_t c = 0; c < candidates.size(); ++c) {
        if (used[c]) {
          continue;
        }
        bool fits = false;
        if (slotIdx < itemConds.size()) {
          const uint16_t sid =
              static_cast<uint16_t>(candidates[c]->getServerId());
          fits = containsId(itemConds[slotIdx].candidateIds, sid);
        } else {
          fits = matchesGroupCondition(
              candidates[c], groupConds[slotIdx - itemConds.size()]);
        }
        if (!fits) {
          continue;
        }
        used[c] = 1;
        if (self(self, slotIdx + 1)) {
          return true;
        }
        used[c] = 0;
      }
      return false;
    };
    return backtrack(backtrack, 0);
  };

  const auto isActionTarget = [&](const Domain::Item *item,
                                  const SpecificCaseBlock &sc) -> bool {
    if (!item) {
      return false;
    }
    if (sc.isDeleteAll()) {
      return matchesAnyItemCondition(item, sc) ||
             matchesAnyGroupCondition(item, sc);
    }
    const uint16_t sid = static_cast<uint16_t>(item->getServerId());
    for (const auto &action : sc.getReplaceActions()) {
      if (containsId(action.toReplaceIds, sid)) {
        return true;
      }
    }
    // RME parity (ground_border_calculator.cpp:383-397): when item conditions
    // are present, <match_group> gates the rule without deleting the
    // group-matched border (unless <delete_borders/> handled above).
    if (!sc.getItemConditions().empty()) {
      return matchesAnyItemCondition(item, sc);
    }
    return matchesAnyGroupCondition(item, sc);
  };

  std::vector<const Domain::Item *> candidates;
  candidates.reserve(8);

  for (const auto &workItem : specificCases) {
    const auto *sc = workItem.specificCase;
    if (!sc || sc->getRequiredMatchCount() == 0) {
      continue;
    }

    candidates.clear();
    if (const auto *ground = tile.getGround();
        ground && !ground->isInvalidOtbmItem() && isBorderLikeItem(ground)) {
      candidates.push_back(ground);
    }
    for (size_t index = 0; index < tile.getItemCount(); ++index) {
      if (const auto *item = tile.getItem(index); isBorderLikeItem(item)) {
        candidates.push_back(item);
      }
    }
    if (!matchesAllDistinctConditions(*sc, candidates)) {
      continue;
    }

    const auto &replaceActions = sc->getReplaceActions();
    std::vector<uint8_t> actionConsumed(replaceActions.size(), 0);
    auto findUnusedReplaceAction = [&](uint16_t sid) -> std::optional<size_t> {
      if (sc->isDeleteAll()) {
        return std::nullopt;
      }
      for (size_t i = 0; i < replaceActions.size(); ++i) {
        if (!actionConsumed[i] && replaceActions[i].withId != 0 &&
            containsId(replaceActions[i].toReplaceIds, sid)) {
          return i;
        }
      }
      return std::nullopt;
    };

    std::vector<uint16_t> pendingOverlayBorders;

    if (auto *ground = tile.getGround();
        ground && !ground->isInvalidOtbmItem() && isBorderLikeItem(ground) &&
        isActionTarget(ground, *sc)) {
      const uint16_t groundBaseId =
          resolveBorderBaseGroundId(registry_, ground);
      const uint16_t groundSid = static_cast<uint16_t>(ground->getServerId());
      if (const auto actionIdx = findUnusedReplaceAction(groundSid)) {
        const auto withId =
            static_cast<uint16_t>(replaceActions[*actionIdx].withId);
        const auto *withType = resolveTypeById(withId);
        if (withType && withType->isGround()) {
          setItemIdPreservingOwner(ground, withId);
        } else {
          if (groundBaseId != 0) {
            setItemIdPreservingOwner(ground, groundBaseId);
          }
          pendingOverlayBorders.push_back(withId);
        }
        actionConsumed[*actionIdx] = 1;
      } else if ((sc->isDeleteAll() || !sc->keepBorder()) &&
                 groundBaseId != 0) {
        setItemIdPreservingOwner(ground, groundBaseId);
      }
    }

    size_t index = 0;
    while (index < tile.getItemCount()) {
      auto *item = tile.getItem(index);
      if (!isBorderLikeItem(item) || !isActionTarget(item, *sc)) {
        ++index;
        continue;
      }
      const uint16_t sid = static_cast<uint16_t>(item->getServerId());
      if (const auto actionIdx = findUnusedReplaceAction(sid)) {
        updateItemType(item,
                       static_cast<uint16_t>(replaceActions[*actionIdx].withId),
                       workItem.ownerBrush);
        actionConsumed[*actionIdx] = 1;
        ++index;
        continue;
      }
      if (sc->isDeleteAll() || !sc->keepBorder()) {
        tile.removeItem(index);
        continue;
      }
      ++index;
    }

    for (const uint16_t pendingOverlayBorder : pendingOverlayBorders) {
      if (pendingOverlayBorder == 0) {
        continue;
      }
      bool exists = false;
      for (size_t i = 0; i < tile.getItemCount(); ++i) {
        if (const auto *existing = tile.getItem(i);
            existing && existing->getServerId() == pendingOverlayBorder) {
          exists = true;
          break;
        }
      }
      if (!exists) {
        // Insert at the top of the border prefix (above lower borders, below
        // non-border items) rather than burying at index 0.
        size_t insertIdx = 0;
        while (insertIdx < tile.getItemCount() &&
               isBorderLikeItem(tile.getItem(insertIdx))) {
          ++insertIdx;
        }
        tile.insertItem(insertIdx,
                        Types::createTypedItem(
                            makeBorderCtx(workItem.ownerBrush),
                            pendingOverlayBorder));
      }
    }
  }
}

} // namespace MapEditor::Brushes
