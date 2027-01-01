#include "Brushes/TileBrushCandidateCollector.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/BuiltinBrushSet.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Helpers/BorderOwnershipHelpers.h"
#include "Brushes/TileBrushMatchers.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/DoorBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Domain/IClientDataProvider.h"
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

[[nodiscard]] size_t appendUniqueCandidate(std::vector<ResolvedBrushSelection> &out,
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
resolveCandidateItemType(const Domain::Item *item,
                const Domain::IClientDataProvider *clientData) noexcept {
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
    const auto *type = resolveCandidateItemType(item, clientData);
    if (item && type && type->isOnTop()) {
      ordered.push_back(item);
    }
  }
  // Bucket 2 (visual middle): Common items, reverse order
  for (auto it = items.rbegin(); it != items.rend(); ++it) {
    const auto *item = it->get();
    const auto *type = resolveCandidateItemType(item, clientData);
    if (item && (!type || (!type->isOnTop() && !type->isOnBottom()))) {
      ordered.push_back(item);
    }
  }
  // Bucket 1 (visual bottom above ground): OnBottom (non-OnTop), reverse order
  for (auto it = items.rbegin(); it != items.rend(); ++it) {
    const auto *item = it->get();
    const auto *type = resolveCandidateItemType(item, clientData);
    if (item && type && type->isOnBottom() && !type->isOnTop()) {
      ordered.push_back(item);
    }
  }
  return ordered;
}

[[nodiscard]] std::optional<ResolvedBrushSelection>
makeItemMatchedSelection(const IBrush *brush, BrushPickMode mode,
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

[[nodiscard]] std::optional<BrushType>
pickModeToTypedItemBrush(BrushPickMode mode) noexcept {
  switch (mode) {
  case BrushPickMode::Wall: return BrushType::Wall;
  case BrushPickMode::WallDecoration: return BrushType::WallDecoration;
  case BrushPickMode::Doodad: return BrushType::Doodad;
  case BrushPickMode::Carpet: return BrushType::Carpet;
  case BrushPickMode::Table: return BrushType::Table;
  default: return std::nullopt;
  }
}

template <typename EmitFn>
void emitGroundItemCandidates(const BrushRegistry &registry,
                              const Domain::Tile &tile,
                              const Domain::Item &item, bool isGround,
                              BrushPickMode mode, bool collectionOnly,
                              EmitFn &&emit) {
  if (isGround) {
    if (auto sel = selectGroundBrush(&registry, tile);
        sel && matchesCollectionFilter(sel->brush, collectionOnly)) {
      sel->mode = mode;
      emit(std::move(sel));
    }
    return;
  }
  for (const GroundBrush *gb : findBorderGroundsForItem(registry, &item)) {
    if (matchesCollectionFilter(gb, collectionOnly)) {
      emit(makeSelection(gb, mode));
    }
  }
}

template <typename EmitFn>
void emitBorderItemCandidates(const BrushRegistry &registry,
                              const Domain::Item &item, bool isGround,
                              EmitFn &&emit) {
  if (isGround) {
    return;
  }
  if (const IBrush *owner = Helpers::resolveNonRawOwner(&item, registry)) {
    if (owner->getType() == BrushType::Border) {
      emit(makeItemMatchedSelection(owner, BrushPickMode::Border, &item));
      return;
    }
    if (owner->getType() != BrushType::Ground &&
        owner->getType() != BrushType::OptionalBorder) {
      return;
    }
  }
  const uint16_t sid = Helpers::tryGetServerId16(&item);
  if (sid == 0u) {
    return;
  }
  if (const auto *md = registry.getBorderItemMetadata(sid);
      md && md->primaryTemplateId != 0u) {
    if (const auto *bb = registry.getBorderBrush(md->primaryTemplateId)) {
      emit(makeItemMatchedSelection(bb, BrushPickMode::Border, &item));
    }
  }
  for (const IBrush *brush : registry.getRegisteredBrushesForItem(sid)) {
    if (brush && brush->getType() == BrushType::Border) {
      emit(makeItemMatchedSelection(brush, BrushPickMode::Border, &item));
    }
  }
}

template <typename EmitFn>
void emitTypedItemCandidates(const BrushRegistry &registry,
                             const Domain::Item &item, bool isGround,
                             BrushType type, BrushPickMode mode,
                             bool collectionOnly, EmitFn &&emit) {
  if (isGround && type != BrushType::Doodad && type != BrushType::Raw) {
    if (const BrushId ownerId = item.getOwnerBrushId();
        ownerId != InvalidBrushId) {
      if (const IBrush *owner = registry.getBrushById(ownerId);
          owner && owner->getType() == type &&
          matchesCollectionFilter(owner, collectionOnly)) {
        emit(makeItemMatchedSelection(owner, mode, &item));
      }
    }
    return;
  }

  if (type == BrushType::Carpet || type == BrushType::Table) {
    if (const IBrush *owner = Helpers::resolveNonRawOwner(&item, registry)) {
      if (owner->getType() == type &&
          matchesCollectionFilter(owner, collectionOnly)) {
        emit(makeItemMatchedSelection(owner, mode, &item));
      }
      return;
    }
    const uint16_t sid = Helpers::tryGetServerId16(&item);
    if (sid == 0u ||
        (type == BrushType::Carpet && registry.isRegisteredBorderItem(sid))) {
      return;
    }
    for (const IBrush *brush : registry.getRegisteredBrushesForItem(sid)) {
      if (brush && brush->getType() == type &&
          matchesCollectionFilter(brush, collectionOnly)) {
        emit(makeItemMatchedSelection(brush, mode, &item));
      }
    }
    return;
  }

  if (const BrushId ownerId = item.getOwnerBrushId();
      ownerId != InvalidBrushId) {
    const IBrush *owner = registry.getBrushById(ownerId);
    if (owner && owner->getType() == type) {
      if (matchesCollectionFilter(owner, collectionOnly)) {
        emit(makeItemMatchedSelection(owner, mode, &item));
      }
      return;
    }
    if (type != BrushType::Raw && Helpers::resolveNonRawOwner(&item, registry)) {
      return;
    }
  }

  const uint16_t sid = Helpers::tryGetServerId16(&item);
  if (sid == 0u) {
    return;
  }
  for (const IBrush *brush : registry.getBrushesForItem(sid)) {
    if (brush && brush->getType() == type &&
        matchesCollectionFilter(brush, collectionOnly)) {
      emit(makeItemMatchedSelection(brush, mode, &item));
    }
  }
}

template <typename EmitFn>
void emitDoorItemCandidates(const ItemBrushCandidateContext &ctx,
                            const Domain::Item &item, bool isGround,
                            EmitFn &&emit) {
  if (isGround) {
    return;
  }
  const uint16_t sid = Helpers::tryGetServerId16(&item);

  // Explicit DoorBrush owner has priority over inferred WallBrush door type
  // (matching BrushTileResolver::selectDoorBrush).
  if (ctx.registry && item.getOwnerBrushId() != InvalidBrushId) {
    if (auto sel = selectBrushById(ctx.registry, item.getOwnerBrushId(),
                                   BrushPickMode::Door);
        sel && sel->brush && sel->brush->getType() == BrushType::Door) {
      if (sid != 0u) {
        sel->previewItemId = sid;
      }
      emit(std::move(sel));
    }
  }

  const DoorType doorType = getDoorTypeForItem(item, ctx.registry);
  if (doorType == DoorType::Undefined) {
    return;
  }
  if (ctx.builtins) {
    if (const auto *doorBrush = ctx.builtins->getDoorBrushForType(doorType)) {
      auto sel = makeSelection(doorBrush, BrushPickMode::Door);
      if (sel && sid != 0u) {
        sel->previewItemId = sid;
      }
      emit(std::move(sel));
      return;
    }
  }
  if (ctx.allowRegistryDoorFallback && ctx.registry) {
    for (const IBrush *brush : ctx.registry->getAllBrushes()) {
      if (const auto *door = asBrush<DoorBrush>(brush);
          door && door->getDoorType() == doorType) {
        auto sel = makeSelection(brush, BrushPickMode::Door);
        if (sel && sid != 0u) {
          sel->previewItemId = sid;
        }
        emit(std::move(sel));
        return;
      }
    }
  }
}

[[nodiscard]] auto makeTileCandidateEmitter(BrushCandidateList &result,
                                            std::optional<size_t> &primaryIdx,
                                            bool isPreferred) {
  return [&result, &primaryIdx,
          isPreferred](std::optional<ResolvedBrushSelection> sel) {
    const size_t idx = appendUniqueCandidate(result.candidates, sel);
    recordPreferredPrimary(result, primaryIdx, idx, isPreferred, sel);
  };
}

void collectRawCandidates(const BrushRegistry *registry,
                          const Domain::Tile &tile,
                          const Domain::Item *preferredItem,
                          BrushCandidateList &result) {
  std::optional<size_t> primaryIdx;
  auto appendItem = [&](const Domain::Item *item) {
    if (!item) {
      return;
    }
    auto sel = makeRawItemBrushSelection(*item);
    const size_t idx = appendUniqueCandidate(result.candidates, sel);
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
    if (!item || item == tileGround) {
      continue;
    }
    emitGroundItemCandidates(
        *registry, tile, *item, false, BrushPickMode::Ground, false,
        makeTileCandidateEmitter(result, preferredPrimaryIdx,
                                 item == preferredItem));
  }
  if (auto tileGroundSel = selectGroundBrush(registry, tile)) {
    const size_t idx = appendUniqueCandidate(result.candidates, tileGroundSel);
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
  for (const Domain::Item *item :
       buildVisualStackedItemsTopToBottom(tile, registry)) {
    if (!item) {
      continue;
    }
    emitBorderItemCandidates(
        *registry, *item, false,
        makeTileCandidateEmitter(result, primaryIdx, item == preferredItem));
  }
  result.primaryIndex = primaryIdx.value_or(0u);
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
    if (!item) {
      continue;
    }
    emitTypedItemCandidates(
        *registry, *item, false, type, mode, false,
        makeTileCandidateEmitter(result, primaryIdx, item == preferredItem));
  }
  if (tile.hasGround()) {
    if (const Domain::Item *ground = tile.getGround()) {
      emitTypedItemCandidates(
          *registry, *ground, true, type, mode, false,
          makeTileCandidateEmitter(result, primaryIdx,
                                   ground == preferredItem));
    }
  }
  result.primaryIndex = primaryIdx.value_or(0u);
}

void collectDoorCandidates(const BrushTileResolver::Context &ctx,
                           const Domain::Tile &tile,
                           const Domain::Item *preferredItem,
                           BrushCandidateList &result) {
  std::optional<size_t> primaryIdx;
  const ItemBrushCandidateContext itemCtx{
      .registry = ctx.registry,
      .builtins = ctx.builtins,
      .allowRegistryDoorFallback = false,
  };
  for (const Domain::Item *item :
       buildVisualStackedItemsTopToBottom(tile, ctx.registry)) {
    if (!item) {
      continue;
    }
    emitDoorItemCandidates(
        itemCtx, *item, false,
        makeTileCandidateEmitter(result, primaryIdx, item == preferredItem));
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
    if (!item) {
      continue;
    }
    auto emit =
        makeTileCandidateEmitter(result, primaryIdx, item == preferredItem);
    for (const BrushType type : kNonRawCollectionTypes) {
      emitTypedItemCandidates(*registry, *item, false, type,
                              BrushPickMode::Collection, true, emit);
    }
    if (item != tileGround) {
      emitGroundItemCandidates(*registry, tile, *item, false,
                               BrushPickMode::Collection, true, emit);
    }
    emitTypedItemCandidates(*registry, *item, false, BrushType::Raw,
                            BrushPickMode::Collection, true, emit);
  }

  // Tile ground and ground-owned collection brushes LAST (lowest visual layer).
  if (tile.hasGround() && tileGround) {
    auto emit = makeTileCandidateEmitter(result, primaryIdx,
                                         tileGround == preferredItem);
    emitGroundItemCandidates(*registry, tile, *tileGround, true,
                             BrushPickMode::Collection, true, emit);
    for (const BrushType type : {BrushType::Doodad, BrushType::Raw}) {
      emitTypedItemCandidates(*registry, *tileGround, true, type,
                              BrushPickMode::Collection, true, emit);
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

  const IBrush *exitBrush = nullptr;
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
    (void)appendUniqueCandidate(result.candidates,
                       ResolvedBrushSelection{
                           .brush = exitBrush,
                           .mode = BrushPickMode::HouseExit,
                           .displayName = formatHouseLabel(ctx.map, houseId),
                           .houseExitHouseId = houseId});
  }
  result.primaryIndex = 0u;
}

} // namespace

std::optional<ResolvedBrushSelection>
makeRawItemBrushSelection(const Domain::Item &item) {
  if (item.isInvalidOtbmItem()) {
    return std::nullopt;
  }
  const uint16_t sid = Helpers::tryGetServerId16(&item);
  if (sid == 0u) {
    return std::nullopt;
  }
  return ResolvedBrushSelection{.mode = BrushPickMode::Raw,
                                .displayName = "RAW Item",
                                .rawItemId = sid,
                                .previewItemId = sid};
}

void collectItemBrushCandidates(const ItemBrushCandidateContext &ctx,
                                const Domain::Tile &tile,
                                const Domain::Item &item, bool isGround,
                                BrushPickMode mode,
                                std::vector<ResolvedBrushSelection> &out) {
  auto emit = [&out](std::optional<ResolvedBrushSelection> sel) {
    (void)appendUniqueCandidate(out, std::move(sel));
  };

  if (mode == BrushPickMode::Raw) {
    emit(makeRawItemBrushSelection(item));
    return;
  }
  if (const auto brushType = pickModeToTypedItemBrush(mode)) {
    if (ctx.registry) {
      emitTypedItemCandidates(*ctx.registry, item, isGround, *brushType, mode,
                              ctx.collectionOnly, emit);
    }
    return;
  }
  switch (mode) {
  case BrushPickMode::Ground:
    if (ctx.registry) {
      emitGroundItemCandidates(*ctx.registry, tile, item, isGround, mode,
                               ctx.collectionOnly, emit);
    }
    break;
  case BrushPickMode::Border:
    if (ctx.registry) {
      emitBorderItemCandidates(*ctx.registry, item, isGround, emit);
    }
    break;
  case BrushPickMode::Door:
    emitDoorItemCandidates(ctx, item, isGround, emit);
    break;
  default:
    break;
  }
}

BrushCandidateList
collectBrushCandidatesFromTile(const BrushTileResolver::Context &ctx,
                               const Domain::Tile &tile, BrushPickMode mode,
                               const Domain::Item *preferredItem) {
  BrushCandidateList result;
  if (!ctx.map) {
    return result;
  }
  if (const auto brushType = pickModeToTypedItemBrush(mode)) {
    collectItemBrushModeCandidates(ctx.registry, tile, *brushType, mode,
                                   preferredItem, result);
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
      (void)appendUniqueCandidate(result.candidates, std::move(sel));
    }
    return result;
  default:
    if (auto sel = BrushTileResolver::resolveBrushFromTile(ctx, tile, mode,
                                                           preferredItem)) {
      (void)appendUniqueCandidate(result.candidates, std::move(sel));
    }
    return result;
  }
}

} // namespace MapEditor::Brushes
