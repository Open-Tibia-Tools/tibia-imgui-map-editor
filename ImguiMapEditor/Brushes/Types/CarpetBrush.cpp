#include "CarpetBrush.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Helpers/AlignedBrushHelpers.h"
#include "Brushes/Helpers/BorderOwnershipHelpers.h"
#include "Brushes/Types/BrushUtils.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include <utility>

namespace MapEditor::Brushes {

CarpetBrush::CarpetBrush(std::string name, uint32_t lookId,
                         BrushRegistry &registry)
    : BrushBase(std::move(name), lookId, true), registry_(registry) {}

bool CarpetBrush::isEffectiveStackMode(const DrawContext &ctx) noexcept {
  const bool base =
      ctx.brushSettings && ctx.brushSettings->getCarpetStackMode();
  return ((ctx.modifiers & Modifiers::Alt) != 0u) ? !base : base;
}

bool CarpetBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                       const DrawContext &ctx) {
  if (!tile) {
    return false;
  }

  if (isEffectiveStackMode(ctx)) {
    if (!placeStackedTile(*tile, ctx)) {
      return false;
    }
    map.markChanged();
    return true;
  }

  if (!placeCenterTile(*tile, ctx)) {
    return false;
  }
  if (!ctx.brushSettings || ctx.brushSettings->getAutoBorder()) {
    rebuildAround(map, tile->getPosition(), &ctx);
  }
  map.markChanged();
  return true;
}

bool CarpetBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  return undraw(map, tile, true);
}

bool CarpetBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
                         const DrawContext &ctx) {
  if (!tile || !eraseForContext(*tile, ctx)) {
    return false;
  }
  const bool stackMode =
      ctx.brushSettings && ctx.brushSettings->getCarpetStackMode();
  const bool autoBorder =
      !ctx.brushSettings || ctx.brushSettings->getAutoBorder();
  if (!stackMode && autoBorder) {
    DrawContext rebuildCtx = ctx;
    rebuildCtx.modifiers &= ~Modifiers::Alt;
    rebuildAround(map, tile->getPosition(), &rebuildCtx);
  }
  map.markChanged();
  return true;
}

bool CarpetBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
                         bool autoBorder) {
  if (!tile || !eraseAnyCarpetFromTile(*tile)) {
    return false;
  }
  if (autoBorder) {
    rebuildAround(map, tile->getPosition());
  }
  map.markChanged();
  return true;
}

bool CarpetBrush::ownsItem(const Domain::Item *item) const {
  const uint16_t sid = Helpers::tryGetServerId16(item);
  return sid != 0 && ownedItemIds_.contains(sid) &&
         Helpers::isItemOwnedByExactBrush(item, *this, registry_);
}

void CarpetBrush::collectOwnedItemIds(std::vector<uint16_t> &out) const {
  std::unordered_set<uint16_t> seen;
  out.reserve(out.size() + ownedItemIds_.size());
  for (const auto &items : itemsByEdge_) {
    for (const auto &[itemId, _] : items) {
      if (itemId != 0 && seen.insert(itemId).second) {
        out.push_back(itemId);
      }
    }
  }
}

std::optional<EdgeType>
CarpetBrush::findEdgeForItem(uint16_t itemId) const noexcept {
  if (itemId == 0 || !ownedItemIds_.contains(itemId)) {
    return std::nullopt;
  }
  for (size_t i = 1; i < kEdgeTypeCount; ++i) {
    for (const auto &[candidateId, _] : itemsByEdge_[i]) {
      if (candidateId == itemId) {
        return static_cast<EdgeType>(i);
      }
    }
  }
  return std::nullopt;
}

void CarpetBrush::addAlignedItem(EdgeType align, uint16_t itemId,
                                 uint32_t chance) {
  if (align == EdgeType::None ||
      static_cast<size_t>(align) >= kEdgeTypeCount || itemId == 0) {
    return;
  }
  itemsByEdge_[static_cast<size_t>(align)].emplace_back(itemId, chance);
  ownedItemIds_.insert(itemId);
  registry_.registerItemBinding(itemId, this);
  if (lookId_ == 0) {
    lookId_ = itemId;
  }
}

uint16_t CarpetBrush::getPreviewItemId() const {
  const auto &centerItems = itemsByEdge_[static_cast<size_t>(EdgeType::Center)];
  if (const uint16_t id = Helpers::selectFirstPositiveItem(centerItems);
      id != 0) {
    return id;
  }
  if (lookId_ != 0 && lookId_ <= 0xFFFFu) {
    return static_cast<uint16_t>(lookId_);
  }
  for (size_t i = 1; i < kEdgeTypeCount; ++i) {
    if (const uint16_t id = Helpers::selectFirstPositiveItem(itemsByEdge_[i]);
        id != 0) {
      return id;
    }
  }
  if (!centerItems.empty() && centerItems.front().first != 0) {
    return centerItems.front().first;
  }
  for (size_t i = 1; i < kEdgeTypeCount; ++i) {
    for (const auto &[id, _] : itemsByEdge_[i]) {
      if (id != 0) {
        return id;
      }
    }
  }
  return 0;
}

bool CarpetBrush::isAnyCarpetItem(const Domain::Item *item) const {
  return Helpers::isItemAnyCarpet(item, registry_, this);
}

bool CarpetBrush::eraseAnyCarpetFromTile(Domain::Tile &tile) const {
  return tile.removeItemsIf([this](const Domain::Item *item) {
           return isAnyCarpetItem(item);
         }) > 0;
}

bool CarpetBrush::eraseFromTile(Domain::Tile &tile) const {
  return tile.removeItemsIf([this](const Domain::Item *item) {
           return ownsItem(item);
         }) > 0;
}

bool CarpetBrush::eraseTopmostFromTile(Domain::Tile &tile,
                                       bool matchOwnOnly) const {
  const auto &items = tile.getItems();
  for (size_t i = items.size(); i > 0; --i) {
    const Domain::Item *item = items[i - 1].get();
    if (!item) {
      continue;
    }
    const bool matches =
        matchOwnOnly ? ownsItem(item) : isAnyCarpetItem(item);
    if (matches) {
      tile.removeItem(i - 1);
      return true;
    }
  }
  return false;
}

bool CarpetBrush::eraseForContext(Domain::Tile &tile,
                                  const DrawContext &ctx) const {
  const bool eraseLike =
      ctx.brushSettings && ctx.brushSettings->getCarpetBrushEraseLike();
  if (ctx.brushSettings && ctx.brushSettings->getCarpetStackMode()) {
    return eraseTopmostFromTile(tile, eraseLike);
  }
  return eraseLike ? eraseFromTile(tile) : eraseAnyCarpetFromTile(tile);
}

bool CarpetBrush::placeStackedTile(Domain::Tile &tile,
                                   const DrawContext &ctx) const {
  const uint16_t centerId = selectItemWithFallback(EdgeType::Center, ctx.rng);
  if (centerId == 0) {
    return false;
  }
  const DrawContext localCtx =
      Helpers::resolveAlignedDrawContext(registry_, this, ctx);
  Helpers::insertItemRespectingProps(
      tile, Types::createTypedItem(localCtx, centerId),
      Helpers::AlignedInsertLayer::Carpet, localCtx.brushRegistry);
  return true;
}

bool CarpetBrush::placeCenterTile(Domain::Tile &tile,
                                  const DrawContext &ctx) const {
  if (isEffectiveStackMode(ctx)) {
    return placeStackedTile(tile, ctx);
  }

  const BrushId myOwnerId =
      ctx.ownerBrushId != InvalidBrushId ? ctx.ownerBrushId
                                         : registry_.getBrushId(this);

  // Verify a replacement ID exists before modifying any existing carpet.
  const uint16_t centerId = selectItemWithFallback(EdgeType::Center, ctx.rng);
  if (centerId == 0) {
    return false;
  }

  // Unconditionally keep carpets underneath non-bottom furniture/props by
  // updating any existing carpet in-place or sliding new carpets under props.
  Domain::Item *firstCarpet = nullptr;
  for (const auto &item : tile.getItems()) {
    if (item && isAnyCarpetItem(item.get())) {
      firstCarpet = item.get();
      break;
    }
  }
  if (firstCarpet) {
    tile.removeItemsIf([this, firstCarpet](const Domain::Item *item) {
      return item != firstCarpet && isAnyCarpetItem(item);
    });
    if (firstCarpet->getServerId() != centerId ||
        firstCarpet->getOwnerBrushId() != myOwnerId ||
        !ownsItem(firstCarpet)) {
      Helpers::updateItemVisualsKeepingOrder(
          tile, firstCarpet, registry_, centerId, myOwnerId,
          Helpers::AlignedInsertLayer::Carpet);
    }
    return true;
  }

  const DrawContext localCtx =
      Helpers::resolveAlignedDrawContext(registry_, this, ctx);
  Helpers::insertItemRespectingProps(
      tile, Types::createTypedItem(localCtx, centerId),
      Helpers::AlignedInsertLayer::Carpet, localCtx.brushRegistry);
  return true;
}

uint16_t CarpetBrush::selectItem(EdgeType align, std::mt19937 *rng) const {
  const auto idx = static_cast<size_t>(align);
  if (idx >= kEdgeTypeCount) {
    return 0;
  }
  return Helpers::selectWeightedItem(itemsByEdge_[idx],
                                     rng ? *rng : registry_.getRng());
}

uint16_t CarpetBrush::selectItemWithFallback(EdgeType align,
                                             std::mt19937 *rng) const {
  if (const auto id = selectItem(align, rng); id != 0) {
    return id;
  }
  if (align != EdgeType::Center) {
    if (const auto id = selectItem(EdgeType::Center, rng); id != 0) {
      return id;
    }
  }
  for (size_t i = 1; i < kEdgeTypeCount; ++i) {
    if (const auto id = selectItem(static_cast<EdgeType>(i), rng); id != 0) {
      return id;
    }
  }
  return 0;
}

bool CarpetBrush::tileHasBrush(const Domain::Tile *tile) const {
  if (!tile) {
    return false;
  }
  for (const auto &item : tile->getItems()) {
    if (item && ownsItem(item.get())) {
      return true;
    }
  }
  return false;
}

} // namespace MapEditor::Brushes
