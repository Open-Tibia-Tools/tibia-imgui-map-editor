#include "GroundSpecificCaseMatcher.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Types/BrushUtils.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Domain/IClientDataProvider.h"
#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace MapEditor::Brushes {

namespace {

bool containsId(const std::vector<uint32_t> &ids, uint16_t sid) {
  return std::ranges::find(ids, static_cast<uint32_t>(sid)) != ids.end();
}

const Domain::ItemType *resolveTypeById(const BrushRegistry &registry,
                                        uint16_t itemId) {
  const auto *cd = registry.getClientDataService();
  return cd ? cd->getItemTypeByServerId(itemId) : nullptr;
}

void replaceBorderItemIdPreservingOwner(const BrushRegistry &registry, Domain::Tile &tile,
                              Domain::Item *item, uint16_t itemId) {
  if (!item || itemId == 0) {
    return;
  }
  item->setServerId(itemId);
  if (const auto *t = resolveTypeById(registry, itemId)) {
    item->setType(t);
    item->setClientId(t->client_id);
  }
  tile.markDirty();
}

bool isBorderLikeItem(const BrushRegistry &registry, const Domain::Item *item) {
  return item && registry.isRegisteredBorderItem(
                     static_cast<uint16_t>(item->getServerId()));
}

bool matchesGroupCondition(const BrushRegistry &registry,
                           const Domain::Item *item,
                           const SpecificCaseBlock::GroupCondition &cond) {
  if (!item || cond.group == 0 || cond.alignment == EdgeType::None) {
    return false;
  }
  const uint16_t sid = static_cast<uint16_t>(item->getServerId());
  if (item->getOwnerBrushId() != InvalidBrushId) {
    if (const auto *ownerGb = asBrush<GroundBrush>(
            registry.getBrushById(item->getOwnerBrushId()))) {
      if (const auto ownedGroup =
              ownerGb->findBorderGroupForItem(sid, cond.alignment);
          ownedGroup.has_value()) {
        return *ownedGroup == cond.group;
      }
    }
  }
  const auto *md = registry.getBorderItemMetadata(sid);
  return md && md->group == cond.group && md->alignment == cond.alignment;
}

bool matchesAnyItemCondition(const Domain::Item *item,
                             const SpecificCaseBlock &sc) {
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
}

bool matchesAnyGroupCondition(const BrushRegistry &registry,
                              const Domain::Item *item,
                              const SpecificCaseBlock &sc) {
  for (const auto &cond : sc.getGroupConditions()) {
    if (matchesGroupCondition(registry, item, cond)) {
      return true;
    }
  }
  return false;
}

// Distinct-slot bipartite matching: every condition slot in `sc` must be
// satisfied by a distinct border-like item on `tile`.
bool matchesAllDistinctConditions(
    const BrushRegistry &registry, const SpecificCaseBlock &sc,
    const std::vector<const Domain::Item *> &candidates) {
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
        fits = matchesGroupCondition(registry, candidates[c],
                                     groupConds[slotIdx - itemConds.size()]);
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
}

bool isSpecificCaseActionTarget(const BrushRegistry &registry,
                                const Domain::Item *item,
                                const SpecificCaseBlock &sc) {
  if (!item) {
    return false;
  }
  if (sc.isDeleteAll()) {
    return matchesAnyItemCondition(item, sc) ||
           matchesAnyGroupCondition(registry, item, sc);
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
  return matchesAnyGroupCondition(registry, item, sc);
}

std::optional<size_t> findUnusedReplaceAction(
    const SpecificCaseBlock &sc, const std::vector<uint8_t> &actionConsumed,
    uint16_t sid) {
  if (sc.isDeleteAll()) {
    return std::nullopt;
  }
  const auto &replaceActions = sc.getReplaceActions();
  for (size_t i = 0; i < replaceActions.size(); ++i) {
    if (!actionConsumed[i] && replaceActions[i].withId != 0 &&
        containsId(replaceActions[i].toReplaceIds, sid)) {
      return i;
    }
  }
  return std::nullopt;
}

void insertPendingOverlayBorders(
    const BrushRegistry &registry, Domain::Tile &tile,
    const GroundBrush *ownerBrush,
    const std::vector<uint16_t> &pendingOverlayBorders) {
  DrawContext borderCtx;
  borderCtx.clientData = registry.getClientDataService();
  borderCtx.brushRegistry = &registry;
  borderCtx.ownerBrushId = registry.getBrushId(ownerBrush);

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
    if (exists) {
      continue;
    }

    auto newItem = Types::createTypedItem(borderCtx, pendingOverlayBorder);
    const auto *newType = newItem ? newItem->getType() : nullptr;
    if (newType && (newType->isOnBottom() || newType->isOnTop())) {
      tile.addStackedItem(std::move(newItem));
      continue;
    }

    // Insert at the top of the border prefix (above lower borders, below
    // non-border items) rather than burying at index 0.
    size_t insertIdx = 0;
    while (insertIdx < tile.getItemCount()) {
      const auto *existing = tile.getItem(insertIdx);
      const auto *existingType = existing ? existing->getType() : nullptr;
      if (!isBorderLikeItem(registry, existing) &&
          !(existingType && existingType->isOnBottom())) {
        break;
      }
      ++insertIdx;
    }
    tile.insertItem(insertIdx, std::move(newItem));
  }
}

void applyMatchedToGround(const BrushRegistry &registry, Domain::Tile &tile,
                          const SpecificCaseBlock &sc,
                          std::vector<uint8_t> &actionConsumed,
                          std::vector<uint16_t> &pendingOverlayBorders) {
  auto *ground = tile.getGround();
  if (!ground || ground->isInvalidOtbmItem() ||
      !isBorderLikeItem(registry, ground) ||
      !isSpecificCaseActionTarget(registry, ground, sc)) {
    return;
  }

  const auto &replaceActions = sc.getReplaceActions();
  const uint16_t groundBaseId =
      GroundBrush::resolveBorderBaseGroundId(registry, ground);
  const uint16_t groundSid = static_cast<uint16_t>(ground->getServerId());

  if (const auto actionIdx =
          findUnusedReplaceAction(sc, actionConsumed, groundSid)) {
    const auto withId =
        static_cast<uint16_t>(replaceActions[*actionIdx].withId);
    const auto *withType = resolveTypeById(registry, withId);
    if (withType && withType->isGround()) {
      replaceBorderItemIdPreservingOwner(registry, tile, ground, withId);
    } else {
      if (groundBaseId != 0) {
        replaceBorderItemIdPreservingOwner(registry, tile, ground, groundBaseId);
      } else if (GroundBrush::isStandaloneGroundBorder(registry, ground)) {
        tile.removeGround();
        tile.setGroundBrushId(InvalidBrushId);
        tile.markDirty();
      }
      pendingOverlayBorders.push_back(withId);
    }
    actionConsumed[*actionIdx] = 1;
    return;
  }

  if (sc.isDeleteAll() || !sc.keepBorder()) {
    if (groundBaseId != 0) {
      replaceBorderItemIdPreservingOwner(registry, tile, ground, groundBaseId);
    } else if (GroundBrush::isStandaloneGroundBorder(registry, ground)) {
      tile.removeGround();
      tile.setGroundBrushId(InvalidBrushId);
      tile.markDirty();
    }
  }
}

void applyMatchedToStackedItems(const BrushRegistry &registry,
                                Domain::Tile &tile,
                                const SpecificCaseBlock &sc,
                                const GroundBrush *ownerBrush,
                                std::vector<uint8_t> &actionConsumed) {
  const auto &replaceActions = sc.getReplaceActions();
  const BrushId ownerBrushId = registry.getBrushId(ownerBrush);
  std::vector<std::unique_ptr<Domain::Item>> deferredResorts;

  size_t index = 0;
  while (index < tile.getItemCount()) {
    auto *item = tile.getItem(index);
    if (!isBorderLikeItem(registry, item) ||
        !isSpecificCaseActionTarget(registry, item, sc)) {
      ++index;
      continue;
    }
    const uint16_t sid = static_cast<uint16_t>(item->getServerId());
    if (const auto actionIdx =
            findUnusedReplaceAction(sc, actionConsumed, sid)) {
      const auto oldTier = Domain::getItemStackTier(item->getType());
      replaceBorderItemIdPreservingOwner(
          registry, tile, item,
          static_cast<uint16_t>(replaceActions[*actionIdx].withId));
      item->setOwnerBrushId(ownerBrushId);
      actionConsumed[*actionIdx] = 1;
      if (Domain::getItemStackTier(item->getType()) != oldTier) {
        if (auto moved = tile.removeItem(index)) {
          deferredResorts.push_back(std::move(moved));
        }
        continue;
      }
      ++index;
      continue;
    }
    if (sc.isDeleteAll() || !sc.keepBorder()) {
      tile.removeItem(index);
      continue;
    }
    ++index;
  }

  for (auto &moved : deferredResorts) {
    tile.addStackedItem(std::move(moved));
  }
}

void applyMatchedSpecificCase(const BrushRegistry &registry, Domain::Tile &tile,
                              const SpecificCaseBlock &sc,
                              const GroundBrush *ownerBrush) {
  std::vector<uint8_t> actionConsumed(sc.getReplaceActions().size(), 0);
  std::vector<uint16_t> pendingOverlayBorders;

  applyMatchedToGround(registry, tile, sc, actionConsumed,
                       pendingOverlayBorders);
  applyMatchedToStackedItems(registry, tile, sc, ownerBrush, actionConsumed);

  if (!pendingOverlayBorders.empty()) {
    insertPendingOverlayBorders(registry, tile, ownerBrush,
                                pendingOverlayBorders);
  }
}

} // namespace

GroundSpecificCaseMatcher::GroundSpecificCaseMatcher(
    const BrushRegistry &registry) noexcept
    : registry_(registry) {}

void GroundSpecificCaseMatcher::apply(
    Domain::Tile &tile, std::span<const WorkItem> specificCases) const {
  std::vector<const Domain::Item *> candidates;
  candidates.reserve(8);

  for (const auto &workItem : specificCases) {
    const auto *sc = workItem.specificCase;
    if (!sc || sc->getRequiredMatchCount() == 0) {
      continue;
    }

    candidates.clear();
    if (const auto *ground = tile.getGround();
        ground && !ground->isInvalidOtbmItem() &&
        isBorderLikeItem(registry_, ground)) {
      candidates.push_back(ground);
    }
    for (size_t index = 0; index < tile.getItemCount(); ++index) {
      if (const auto *item = tile.getItem(index);
          isBorderLikeItem(registry_, item)) {
        candidates.push_back(item);
      }
    }
    if (!matchesAllDistinctConditions(registry_, *sc, candidates)) {
      continue;
    }

    applyMatchedSpecificCase(registry_, tile, *sc, workItem.ownerBrush);
  }
}

} // namespace MapEditor::Brushes
