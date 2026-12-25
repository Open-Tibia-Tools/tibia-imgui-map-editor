#include "Brushes/TileBrushCandidateCollector.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/BuiltinBrushSet.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Helpers/BorderOwnershipHelpers.h"
#include "Brushes/TileBrushMatchers.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Utils/AsciiStringUtils.h"
#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <utility>
#include <vector>

namespace MapEditor::Brushes {

namespace {

using namespace TileBrushMatchers;

[[nodiscard]] bool matchesCollectionFilter(const IBrush *brush,
                                           bool collectionOnly) noexcept {
  return !collectionOnly ||
         (brush && brush->visibleInPalette() && brush->hasCollection());
}

[[nodiscard]] bool isSameCandidate(const ResolvedBrushSelection &a,
                                   const ResolvedBrushSelection &b) noexcept {
  if (a.rawItemId.has_value() || b.rawItemId.has_value()) {
    return a.rawItemId == b.rawItemId && a.brush == b.brush;
  }
  if (a.brush != b.brush) {
    return false;
  }
  if (a.houseExitHouseId.has_value() || b.houseExitHouseId.has_value()) {
    return a.houseExitHouseId == b.houseExitHouseId;
  }
  if (a.houseId.has_value() || b.houseId.has_value()) {
    return a.houseId == b.houseId;
  }
  if (a.waypointName.has_value() || b.waypointName.has_value()) {
    return a.waypointName == b.waypointName;
  }
  if (a.zoneId.has_value() || b.zoneId.has_value()) {
    return a.zoneId == b.zoneId;
  }
  return true;
}

[[nodiscard]] size_t appendUnique(std::vector<ResolvedBrushSelection> &out,
                                  std::optional<ResolvedBrushSelection> candidate) {
  if (!candidate.has_value() || !candidate->isValid()) {
    return out.size();
  }
  const auto existing = std::ranges::find_if(
      out, [&](const ResolvedBrushSelection &entry) {
        return isSameCandidate(entry, *candidate);
      });
  if (existing != out.end()) {
    if (!existing->previewItemId.has_value() &&
        candidate->previewItemId.has_value()) {
      existing->previewItemId = candidate->previewItemId;
    }
    return static_cast<size_t>(existing - out.begin());
  }
  out.push_back(std::move(*candidate));
  return out.size() - 1;
}

[[nodiscard]] const Domain::ItemType *
resolveItemType(const Domain::Item *item,
                const Services::ClientDataService *clientData) noexcept {
  if (!item) {
    return nullptr;
  }
  if (const auto *type = item->getType()) {
    return type;
  }
  return clientData ? clientData->getItemTypeByServerId(item->getServerId())
                    : nullptr;
}

/**
 * Returns stacked tile items in exact visual top-to-bottom render order
 * (mirroring TileRenderer + ItemRenderer::queueAll):
 *   1. OnTop items (reverse stack order)
 *   2. Common items (reverse stack order)
 *   3. OnBottom (non-OnTop) items (reverse stack order)
 */
[[nodiscard]] std::vector<const Domain::Item *>
buildVisualStackedItemsTopToBottom(const Domain::Tile &tile,
                                   const BrushRegistry *registry) {
  const auto &items = tile.getItems();
  std::vector<const Domain::Item *> ordered;
  if (items.empty()) {
    return ordered;
  }
  ordered.reserve(items.size());

  const auto *clientData = registry ? registry->getClientDataService() : nullptr;

  // Bucket 3 (visual topmost): OnTop items, reverse order
  for (auto it = items.rbegin(); it != items.rend(); ++it) {
    const auto *item = it->get();
    const auto *type = resolveItemType(item, clientData);
    if (item && type && type->isOnTop()) {
      ordered.push_back(item);
    }
  }
  // Bucket 2 (visual middle): Common items, reverse order
  for (auto it = items.rbegin(); it != items.rend(); ++it) {
    const auto *item = it->get();
    const auto *type = resolveItemType(item, clientData);
    if (item && (!type || (!type->isOnTop() && !type->isOnBottom()))) {
      ordered.push_back(item);
    }
  }
  // Bucket 1 (visual bottom above ground): OnBottom (non-OnTop), reverse order
  for (auto it = items.rbegin(); it != items.rend(); ++it) {
    const auto *item = it->get();
    const auto *type = resolveItemType(item, clientData);
    if (item && type && type->isOnBottom() && !type->isOnTop()) {
      ordered.push_back(item);
    }
  }
  return ordered;
}

[[nodiscard]] std::optional<ResolvedBrushSelection>
makeItemMatchedSelection(IBrush *brush, BrushPickMode mode,
                         const Domain::Item *item) {
  auto sel = makeSelection(brush, mode);
  if (!sel) {
    return std::nullopt;
  }
  if (const uint16_t sid = Helpers::tryGetServerId16(item); sid != 0) {
    sel->previewItemId = sid;
    if (const auto *doodad = asBrush<DoodadBrush>(brush)) {
      if (const auto varIdx = doodad->findVariantIndexForItem(sid)) {
        sel->variation = static_cast<int>(*varIdx);
      }
    }
  }
  return sel;
}

void recordPreferredPrimary(BrushCandidateList &result,
                            std::optional<size_t> &primaryIdx,
                            size_t insertedIdx, bool isPreferred,
                            const std::optional<ResolvedBrushSelection> &match) {
  if (!isPreferred || primaryIdx.has_value() ||
      insertedIdx >= result.candidates.size()) {
    return;
  }
  primaryIdx = insertedIdx;
  if (match.has_value()) {
    // Preserve preferred item's exact variation and preview sprite when a
    // brush was already introduced by a higher item on the tile.
    if (match->brush && match->brush->getType() == BrushType::Doodad) {
      result.candidates[insertedIdx].variation = match->variation;
    }
    if (match->previewItemId.has_value()) {
      result.candidates[insertedIdx].previewItemId = match->previewItemId;
    }
  }
}

void collectRawCandidates(const BrushRegistry *registry,
                          const Domain::Tile &tile,
                          const Domain::Item *preferredItem,
                          BrushCandidateList &result) {
  std::optional<size_t> primaryIdx;
  auto appendItem = [&](const Domain::Item *item) {
    if (!item || item->isInvalidOtbmItem()) {
      return;
    }
    const uint16_t sid = Helpers::tryGetServerId16(item);
    if (sid == 0) {
      return;
    }
    auto sel = std::optional<ResolvedBrushSelection>(
        ResolvedBrushSelection{.mode = BrushPickMode::Raw,
                               .displayName = "RAW Item",
                               .rawItemId = sid,
                               .previewItemId = sid});
    const size_t idx = appendUnique(result.candidates, sel);
    recordPreferredPrimary(result, primaryIdx, idx, item == preferredItem, sel);
  };

  for (const Domain::Item *item :
       buildVisualStackedItemsTopToBottom(tile, registry)) {
    appendItem(item);
  }
  if (tile.hasGround()) {
    appendItem(tile.getGround());
  }
  result.primaryIndex = primaryIdx.value_or(0u);
}

[[nodiscard]] std::vector<GroundBrush *>
findBorderGroundsForItem(const BrushRegistry &registry,
                         const Domain::Item *item,
                         const Domain::Item *tileGround) {
  std::vector<GroundBrush *> matches;
  if (!item || item == tileGround) {
    return matches;
  }

  auto appendByServerId = [&](uint16_t sid) {
    if (sid == 0) {
      return;
    }
    const auto *md = registry.getBorderItemMetadata(sid);
    const uint32_t tid = md ? md->primaryTemplateId : 0u;
    auto found = registry.getGroundBrushesUsingBorder(tid, sid);
    matches.insert(matches.end(), found.begin(), found.end());
  };

  if (IBrush *owner = resolveNonRawOwnerMut(item, registry)) {
    if (owner->getType() == BrushType::Border) {
      const auto *bb = static_cast<const BorderBrush *>(owner);
      auto found = registry.getGroundBrushesUsingBorder(bb->getBorderId());
      matches.insert(matches.end(), found.begin(), found.end());
    } else if (owner->getType() == BrushType::Ground) {
      matches.push_back(static_cast<GroundBrush *>(owner));
      appendByServerId(Helpers::tryGetServerId16(item));
    } else if (owner->getType() == BrushType::OptionalBorder) {
      appendByServerId(Helpers::tryGetServerId16(item));
    }
  } else if (const uint16_t sid = Helpers::tryGetServerId16(item);
             sid != 0 && registry.isRegisteredBorderItem(sid)) {
    appendByServerId(sid);
  }

  std::sort(matches.begin(), matches.end(),
            [](const GroundBrush *a, const GroundBrush *b) {
              const int cmp =
                  Utils::compareIgnoreCaseAscii(a->getName(), b->getName());
              if (cmp != 0) {
                return cmp < 0;
              }
              return a->getName() != b->getName() ? a->getName() < b->getName()
                                                  : a < b;
            });
  matches.erase(std::unique(matches.begin(), matches.end()), matches.end());
  return matches;
}

void collectGroundCandidates(const BrushRegistry *registry,
                             const Domain::Tile &tile,
                             const Domain::Item *preferredItem,
                             BrushCandidateList &result) {
  if (!registry) {
    return;
  }
  const Domain::Item *tileGround = tile.getGround();
  std::optional<size_t> preferredPrimaryIdx;
  std::optional<size_t> tileGroundPrimaryIdx;

  // Visual top-to-bottom: borders above ground first, tile ground LAST.
  for (const Domain::Item *item :
       buildVisualStackedItemsTopToBottom(tile, registry)) {
    const bool isPreferred = (item == preferredItem);
    for (GroundBrush *gb :
         findBorderGroundsForItem(*registry, item, tileGround)) {
      auto sel = makeSelection(gb, BrushPickMode::Ground);
      const size_t idx = appendUnique(result.candidates, sel);
      recordPreferredPrimary(result, preferredPrimaryIdx, idx, isPreferred, sel);
    }
  }
  if (auto tileGroundSel = selectGroundBrush(registry, tile)) {
    const size_t idx = appendUnique(result.candidates, tileGroundSel);
    tileGroundPrimaryIdx = idx;
    if (preferredItem == tileGround) {
      preferredPrimaryIdx = idx;
    }
  }

  // Prefer explicitly selected border's ground; otherwise tile's own ground;
  // otherwise topmost border's ground (void tile).
  if (preferredPrimaryIdx.has_value()) {
    result.primaryIndex = *preferredPrimaryIdx;
  } else if (tileGroundPrimaryIdx.has_value()) {
    result.primaryIndex = *tileGroundPrimaryIdx;
  } else {
    result.primaryIndex = 0u;
  }
}

void collectBorderCandidates(const BrushRegistry *registry,
                             const Domain::Tile &tile,
                             const Domain::Item *preferredItem,
                             BrushCandidateList &result) {
  if (!registry) {
    return;
  }
  std::optional<size_t> primaryIdx;

  auto appendBorderForItem = [&](const Domain::Item *item) {
    if (!item) {
      return;
    }
    const bool isPreferred = (item == preferredItem);
    const uint16_t sid = Helpers::tryGetServerId16(item);
    if (IBrush *owner = resolveNonRawOwnerMut(item, *registry)) {
      if (owner->getType() == BrushType::Border) {
        auto sel = makeItemMatchedSelection(owner, BrushPickMode::Border, item);
        const size_t idx = appendUnique(result.candidates, sel);
        recordPreferredPrimary(result, primaryIdx, idx, isPreferred, sel);
        return;
      }
      if (owner->getType() != BrushType::Ground &&
          owner->getType() != BrushType::OptionalBorder) {
        return;
      }
    }

    if (sid == 0) {
      return;
    }
    if (const auto *md = registry->getBorderItemMetadata(sid);
        md && md->primaryTemplateId != 0) {
      if (auto *bb = registry->getBorderBrush(md->primaryTemplateId)) {
        auto sel = makeItemMatchedSelection(bb, BrushPickMode::Border, item);
        const size_t idx = appendUnique(result.candidates, sel);
        recordPreferredPrimary(result, primaryIdx, idx, isPreferred, sel);
      }
    }
    for (IBrush *brush : registry->getRegisteredBrushesForItem(sid)) {
      if (brush && brush->getType() == BrushType::Border) {
        auto sel = makeItemMatchedSelection(brush, BrushPickMode::Border, item);
        const size_t idx = appendUnique(result.candidates, sel);
        recordPreferredPrimary(result, primaryIdx, idx, isPreferred, sel);
      }
    }
  };

  for (const Domain::Item *item :
       buildVisualStackedItemsTopToBottom(tile, registry)) {
    appendBorderForItem(item);
  }
  result.primaryIndex = primaryIdx.value_or(0u);
}

void collectAlignedItemCandidates(const BrushRegistry *registry,
                                  const Domain::Item *item, BrushType type,
                                  BrushPickMode mode, bool collectionOnly,
                                  bool isPreferred, BrushCandidateList &result,
                                  std::optional<size_t> &primaryIdx) {
  if (!registry || !item) {
    return;
  }
  if (IBrush *owner = resolveNonRawOwnerMut(item, *registry)) {
    if (owner->getType() == type &&
        matchesCollectionFilter(owner, collectionOnly)) {
      auto sel = makeItemMatchedSelection(owner, mode, item);
      const size_t idx = appendUnique(result.candidates, sel);
      recordPreferredPrimary(result, primaryIdx, idx, isPreferred, sel);
    }
    return;
  }

  const uint16_t sid = Helpers::tryGetServerId16(item);
  if (sid == 0) {
    return;
  }
  if (type == BrushType::Carpet && registry->isRegisteredBorderItem(sid)) {
    return;
  }
  for (IBrush *brush : registry->getRegisteredBrushesForItem(sid)) {
    if (brush && brush->getType() == type &&
        matchesCollectionFilter(brush, collectionOnly)) {
      auto sel = makeItemMatchedSelection(brush, mode, item);
      const size_t idx = appendUnique(result.candidates, sel);
      recordPreferredPrimary(result, primaryIdx, idx, isPreferred, sel);
    }
  }
}

void collectGenericItemCandidates(const BrushRegistry *registry,
                                  const Domain::Item *item, BrushType type,
                                  BrushPickMode mode, bool collectionOnly,
                                  bool isPreferred, BrushCandidateList &result,
                                  std::optional<size_t> &primaryIdx) {
  if (!registry || !item) {
    return;
  }
  if (type == BrushType::Carpet || type == BrushType::Table) {
    collectAlignedItemCandidates(registry, item, type, mode, collectionOnly,
                                 isPreferred, result, primaryIdx);
    return;
  }

  if (const BrushId ownerId = item->getOwnerBrushId();
      ownerId != InvalidBrushId) {
    IBrush *owner = registry->getBrushById(ownerId);
    if (owner && owner->getType() == type) {
      if (matchesCollectionFilter(owner, collectionOnly)) {
        auto sel = makeItemMatchedSelection(owner, mode, item);
        const size_t idx = appendUnique(result.candidates, sel);
        recordPreferredPrimary(result, primaryIdx, idx, isPreferred, sel);
      }
      return;
    }
    if (type != BrushType::Raw && resolveNonRawOwnerMut(item, *registry)) {
      return;
    }
  }

  const uint16_t sid = Helpers::tryGetServerId16(item);
  if (sid == 0) {
    return;
  }
  for (IBrush *brush : registry->getBrushesForItem(sid)) {
    if (brush && brush->getType() == type &&
        matchesCollectionFilter(brush, collectionOnly)) {
      auto sel = makeItemMatchedSelection(brush, mode, item);
      const size_t idx = appendUnique(result.candidates, sel);
      recordPreferredPrimary(result, primaryIdx, idx, isPreferred, sel);
    }
  }
}

void collectItemBrushModeCandidates(const BrushRegistry *registry,
                                    const Domain::Tile &tile, BrushType type,
                                    BrushPickMode mode,
                                    const Domain::Item *preferredItem,
                                    BrushCandidateList &result) {
  if (!registry) {
    return;
  }
  std::optional<size_t> primaryIdx;

  // Visual top-to-bottom stack items first, ground LAST.
  for (const Domain::Item *item :
       buildVisualStackedItemsTopToBottom(tile, registry)) {
    collectGenericItemCandidates(registry, item, type, mode, false,
                                 item == preferredItem, result, primaryIdx);
  }
  if (tile.hasGround()) {
    const Domain::Item *ground = tile.getGround();
    if (type == BrushType::Doodad) {
      collectGenericItemCandidates(registry, ground, type, mode, false,
                                   ground == preferredItem, result, primaryIdx);
    } else if (ground && ground->getOwnerBrushId() != InvalidBrushId) {
      if (IBrush *owner = registry->getBrushById(ground->getOwnerBrushId());
          owner && owner->getType() == type) {
        auto sel = makeItemMatchedSelection(owner, mode, ground);
        const size_t idx = appendUnique(result.candidates, sel);
        recordPreferredPrimary(result, primaryIdx, idx, ground == preferredItem,
                               sel);
      }
    }
  }
  result.primaryIndex = primaryIdx.value_or(0u);
}

void collectDoorCandidates(const BrushTileResolver::Context &ctx,
                           const Domain::Tile &tile,
                           const Domain::Item *preferredItem,
                           BrushCandidateList &result) {
  std::optional<size_t> primaryIdx;

  auto appendDoorForItem = [&](const Domain::Item *item) {
    if (!item) {
      return;
    }
    const bool isPreferred = (item == preferredItem);
    const uint16_t sid = Helpers::tryGetServerId16(item);

    // Explicit DoorBrush owner has priority over inferred WallBrush door type
    // (matching BrushTileResolver::selectDoorBrush).
    if (item->getOwnerBrushId() != InvalidBrushId) {
      if (auto sel = selectBrushById(ctx.registry, item->getOwnerBrushId(),
                                     BrushPickMode::Door);
          sel && sel->brush && sel->brush->getType() == BrushType::Door) {
        if (sid != 0) {
          sel->previewItemId = sid;
        }
        const size_t idx = appendUnique(result.candidates, sel);
        recordPreferredPrimary(result, primaryIdx, idx, isPreferred, sel);
      }
    }
    if (ctx.builtins) {
      if (auto *doorBrush = ctx.builtins->getDoorBrushForType(
              getDoorTypeForItem(*item, ctx.registry))) {
        auto sel = makeSelection(doorBrush, BrushPickMode::Door);
        if (sel && sid != 0) {
          sel->previewItemId = sid;
        }
        const size_t idx = appendUnique(result.candidates, sel);
        recordPreferredPrimary(result, primaryIdx, idx, isPreferred, sel);
      }
    }
  };

  for (const Domain::Item *item :
       buildVisualStackedItemsTopToBottom(tile, ctx.registry)) {
    appendDoorForItem(item);
  }
  result.primaryIndex = primaryIdx.value_or(0u);
}

void collectCollectionCandidates(const BrushRegistry *registry,
                                 const Domain::Tile &tile,
                                 const Domain::Item *preferredItem,
                                 BrushCandidateList &result) {
  if (!registry) {
    return;
  }
  static constexpr std::array<BrushType, 4> kNonRawCollectionTypes{
      BrushType::Wall, BrushType::Table, BrushType::Carpet, BrushType::Doodad};
  const Domain::Item *tileGround = tile.getGround();
  std::optional<size_t> primaryIdx;

  // Visual top-to-bottom stack items: check non-RAW brush types, then inline
  // border-associated GroundBrushes at the border item's exact visual slot,
  // then existing RawBrush collection entries.
  for (const Domain::Item *item :
       buildVisualStackedItemsTopToBottom(tile, registry)) {
    const bool isPreferred = (item == preferredItem);
    for (const BrushType type : kNonRawCollectionTypes) {
      collectGenericItemCandidates(registry, item, type,
                                   BrushPickMode::Collection, true, isPreferred,
                                   result, primaryIdx);
    }
    for (GroundBrush *gb :
         findBorderGroundsForItem(*registry, item, tileGround)) {
      if (matchesCollectionFilter(gb, true)) {
        auto sel = makeSelection(gb, BrushPickMode::Collection);
        const size_t idx = appendUnique(result.candidates, sel);
        recordPreferredPrimary(result, primaryIdx, idx, isPreferred, sel);
      }
    }
    collectGenericItemCandidates(registry, item, BrushType::Raw,
                                 BrushPickMode::Collection, true, isPreferred,
                                 result, primaryIdx);
  }

  // Tile ground and ground-owned collection brushes LAST (lowest visual layer).
  if (tile.hasGround()) {
    const bool isPreferred = (tileGround == preferredItem);
    if (auto tileGroundSel = selectGroundBrush(registry, tile);
        tileGroundSel && matchesCollectionFilter(tileGroundSel->brush, true)) {
      tileGroundSel->mode = BrushPickMode::Collection;
      const size_t idx = appendUnique(result.candidates, tileGroundSel);
      recordPreferredPrimary(result, primaryIdx, idx, isPreferred,
                             tileGroundSel);
    }
    for (const BrushType type : {BrushType::Doodad, BrushType::Raw}) {
      collectGenericItemCandidates(registry, tileGround, type,
                                   BrushPickMode::Collection, true, isPreferred,
                                   result, primaryIdx);
    }
  }

  result.primaryIndex = primaryIdx.value_or(0u);
}

[[nodiscard]] std::string formatHouseLabel(const Domain::ChunkedMap *map,
                                           uint32_t houseId) {
  if (map) {
    if (const auto *house = map->getHouse(houseId);
        house && !house->name.empty()) {
      return std::format("{} (#{})", house->name, houseId);
    }
  }
  return std::format("House #{}", houseId);
}

void collectHouseExitCandidates(const BrushTileResolver::Context &ctx,
                                const Domain::Tile &tile,
                                BrushCandidateList &result) {
  std::vector<uint32_t> houseIds = tile.getHouseExitIds();
  if (ctx.map) {
    std::vector<uint32_t> discoveredIds;
    for (const auto &[houseId, house] : ctx.map->getHouses()) {
      if (house && house->entry_position == tile.getPosition() &&
          std::ranges::find(houseIds, houseId) == houseIds.end()) {
        discoveredIds.push_back(houseId);
      }
    }
    std::ranges::sort(discoveredIds);
    houseIds.insert(houseIds.end(), discoveredIds.begin(), discoveredIds.end());
  }
  if (houseIds.empty()) {
    return;
  }

  IBrush *exitBrush = nullptr;
  if (tile.getHouseExitBrushId() != InvalidBrushId && ctx.registry) {
    exitBrush = ctx.registry->getBrushById(tile.getHouseExitBrushId());
  }
  if (!exitBrush && ctx.builtins) {
    exitBrush = ctx.builtins->houseExit();
  }
  if (!exitBrush) {
    return;
  }

  for (const uint32_t houseId : houseIds) {
    if (houseId == 0) {
      continue;
    }
    (void)appendUnique(result.candidates,
                       ResolvedBrushSelection{
                           .brush = exitBrush,
                           .mode = BrushPickMode::HouseExit,
                           .displayName = formatHouseLabel(ctx.map, houseId),
                           .houseExitHouseId = houseId});
  }
  result.primaryIndex = 0u;
}

} // namespace

BrushCandidateList
collectBrushCandidatesFromTile(const BrushTileResolver::Context &ctx,
                               const Domain::Tile &tile, BrushPickMode mode,
                               const Domain::Item *preferredItem) {
  BrushCandidateList result;
  if (!ctx.map) {
    return result;
  }

  switch (mode) {
  case BrushPickMode::Raw:
    collectRawCandidates(ctx.registry, tile, preferredItem, result);
    return result;
  case BrushPickMode::Ground:
    collectGroundCandidates(ctx.registry, tile, preferredItem, result);
    return result;
  case BrushPickMode::Border:
    collectBorderCandidates(ctx.registry, tile, preferredItem, result);
    return result;
  case BrushPickMode::Wall:
    collectItemBrushModeCandidates(ctx.registry, tile, BrushType::Wall, mode,
                                   preferredItem, result);
    return result;
  case BrushPickMode::WallDecoration:
    collectItemBrushModeCandidates(ctx.registry, tile,
                                   BrushType::WallDecoration, mode,
                                   preferredItem, result);
    return result;
  case BrushPickMode::Doodad:
    collectItemBrushModeCandidates(ctx.registry, tile, BrushType::Doodad, mode,
                                   preferredItem, result);
    return result;
  case BrushPickMode::Carpet:
    collectItemBrushModeCandidates(ctx.registry, tile, BrushType::Carpet, mode,
                                   preferredItem, result);
    return result;
  case BrushPickMode::Table:
    collectItemBrushModeCandidates(ctx.registry, tile, BrushType::Table, mode,
                                   preferredItem, result);
    return result;
  case BrushPickMode::Door:
    collectDoorCandidates(ctx, tile, preferredItem, result);
    return result;
  case BrushPickMode::Collection:
    collectCollectionCandidates(ctx.registry, tile, preferredItem, result);
    return result;
  case BrushPickMode::HouseExit:
    collectHouseExitCandidates(ctx, tile, result);
    return result;
  case BrushPickMode::House:
    if (auto sel = BrushTileResolver::resolveBrushFromTile(ctx, tile, mode,
                                                           preferredItem)) {
      if (sel->houseId.has_value() && *sel->houseId != 0) {
        sel->displayName = formatHouseLabel(ctx.map, *sel->houseId);
      }
      (void)appendUnique(result.candidates, std::move(sel));
    }
    return result;
  case BrushPickMode::Smart:
  case BrushPickMode::Creature:
  case BrushPickMode::Spawn:
  case BrushPickMode::Waypoint:
  case BrushPickMode::OptionalBorder:
  case BrushPickMode::ProtectionZone:
  case BrushPickMode::NoPvp:
  case BrushPickMode::NoLogout:
  case BrushPickMode::PvpZone:
    if (auto sel = BrushTileResolver::resolveBrushFromTile(ctx, tile, mode,
                                                           preferredItem)) {
      (void)appendUnique(result.candidates, std::move(sel));
    }
    return result;
  }

  return result;
}

} // namespace MapEditor::Brushes
