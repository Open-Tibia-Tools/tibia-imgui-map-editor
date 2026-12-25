#include "BorderBrush.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Helpers/AlignedBrushHelpers.h"
#include "Brushes/Helpers/BorderOwnershipHelpers.h"
#include "Brushes/Types/BrushUtils.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include <string>
#include <unordered_set>

namespace MapEditor::Brushes {

BorderBrush::BorderBrush(uint32_t borderId, BrushRegistry &registry)
    : BrushBase(std::to_string(borderId), 0, true), borderId_(borderId),
      registry_(registry) {}

EdgeType BorderBrush::invertEdge(EdgeType edge) noexcept {
  switch (edge) {
  case EdgeType::N:
    return EdgeType::S;
  case EdgeType::S:
    return EdgeType::N;
  case EdgeType::E:
    return EdgeType::W;
  case EdgeType::W:
    return EdgeType::E;
  case EdgeType::CNW:
    return EdgeType::DSE;
  case EdgeType::CNE:
    return EdgeType::DSW;
  case EdgeType::CSW:
    return EdgeType::DNE;
  case EdgeType::CSE:
    return EdgeType::DNW;
  case EdgeType::DNW:
    return EdgeType::CSE;
  case EdgeType::DNE:
    return EdgeType::CSW;
  case EdgeType::DSW:
    return EdgeType::CNE;
  case EdgeType::DSE:
    return EdgeType::CNW;
  default:
    return edge;
  }
}

bool BorderBrush::isInvertEdgesActive(const DrawContext &ctx) noexcept {
  return ctx.brushSettings && ctx.brushSettings->getBorderBrushInvertEdges();
}

bool BorderBrush::isReplaceMode(const DrawContext &ctx) noexcept {
  return (ctx.modifiers & Modifiers::Alt) != 0u;
}

bool BorderBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                       const DrawContext &ctx) {
  if (!tile) {
    return false;
  }
  const bool autoBorder =
      !ctx.brushSettings || ctx.brushSettings->getAutoBorder();
  if (autoBorder && isHollowAt(map, tile->getPosition())) {
    if (eraseFromTile(*tile)) {
      rebuildAround(map, tile->getPosition(), &ctx);
      map.markChanged();
      return true;
    }
    return false;
  }
  if (!placeTile(*tile, ctx)) {
    return false;
  }
  if (autoBorder) {
    rebuildAround(map, tile->getPosition(), &ctx);
  }
  map.markChanged();
  return true;
}

bool BorderBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  if (!tile || !eraseFromTile(*tile)) {
    return false;
  }
  rebuildAround(map, tile->getPosition(), nullptr);
  map.markChanged();
  return true;
}

bool BorderBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
                         const DrawContext &ctx) {
  if (!tile || !eraseFromTile(*tile)) {
    return false;
  }
  if (!ctx.brushSettings || ctx.brushSettings->getAutoBorder()) {
    DrawContext rebuildCtx = ctx;
    rebuildCtx.modifiers &= ~Modifiers::Alt;
    rebuildAround(map, tile->getPosition(), &rebuildCtx);
  }
  map.markChanged();
  return true;
}

bool BorderBrush::ownsItem(const Domain::Item *item) const {
  const uint16_t sid = Helpers::tryGetServerId16(item);
  if (sid == 0 || !itemToEdge_.contains(sid)) {
    return false;
  }
  const auto *owner = Helpers::resolveNonRawOwner(item, registry_);
  if (!owner || owner == this) {
    return true;
  }
  const BrushType ownerType = owner->getType();
  return ownerType == BrushType::Ground ||
         ownerType == BrushType::OptionalBorder;
}

void BorderBrush::collectOwnedItemIds(std::vector<uint16_t> &out) const {
  std::unordered_set<uint16_t> seen;
  out.reserve(out.size() + itemToEdge_.size());
  for (const auto &items : itemsByEdge_) {
    for (const auto &[itemId, _] : items) {
      if (itemId != 0 && seen.insert(itemId).second) {
        out.push_back(itemId);
      }
    }
  }
}

void BorderBrush::addAlignedItem(EdgeType align, uint16_t itemId,
                                 uint32_t chance) {
  if (align == EdgeType::None ||
      static_cast<size_t>(align) >= kEdgeTypeCount || itemId == 0) {
    return;
  }
  itemsByEdge_[static_cast<size_t>(align)].emplace_back(itemId, chance);
  itemToEdge_.try_emplace(itemId, align);
  if (firstInsertedItemId_ == 0) {
    firstInsertedItemId_ = itemId;
  }
  lookId_ = getPreviewItemId();
}

void BorderBrush::setFirstInsertedItemId(uint16_t itemId) noexcept {
  if (itemId != 0) {
    firstInsertedItemId_ = itemId;
    lookId_ = getPreviewItemId();
  }
}

uint16_t BorderBrush::getPreviewItemId() const {
  const auto &southItems = itemsByEdge_[static_cast<size_t>(EdgeType::S)];
  if (const uint16_t id = Helpers::selectFirstPositiveItem(southItems);
      id != 0) {
    return id;
  }
  for (const auto &[id, _] : southItems) {
    if (id != 0) {
      return id;
    }
  }
  if (firstInsertedItemId_ != 0) {
    return firstInsertedItemId_;
  }
  for (size_t i = 1; i < kEdgeTypeCount; ++i) {
    if (const uint16_t id = Helpers::selectFirstPositiveItem(itemsByEdge_[i]);
        id != 0) {
      return id;
    }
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

std::optional<EdgeType>
BorderBrush::findEdgeForItem(uint16_t itemId) const noexcept {
  const auto it = itemToEdge_.find(itemId);
  return (it != itemToEdge_.end()) ? std::optional(it->second) : std::nullopt;
}

bool BorderBrush::placeTile(Domain::Tile &tile, const DrawContext &ctx) const {
  const uint16_t seedId = selectSeedItem(&ctx, ctx.rng);
  if (seedId == 0) {
    return false;
  }

  const BrushId myOwnerId =
      ctx.ownerBrushId != InvalidBrushId ? ctx.ownerBrushId
                                         : registry_.getBrushId(this);

  if (isReplaceMode(ctx)) {
    tile.removeItemsIf([this](const Domain::Item *item) {
      if (!item || ownsItem(item)) {
        return false;
      }
      return Helpers::isItemBorderBrushOwned(item, registry_) ||
             Helpers::isItemGroundBorder(item, registry_);
    });
  }

  Domain::Item *firstOwned = nullptr;
  for (const auto &item : tile.getItems()) {
    if (item && ownsItem(item.get())) {
      firstOwned = item.get();
      break;
    }
  }
  if (firstOwned) {
    tile.removeItemsIf([this, firstOwned](const Domain::Item *item) {
      return item != firstOwned && ownsItem(item);
    });
    if (firstOwned->getServerId() != seedId ||
        firstOwned->getOwnerBrushId() != myOwnerId) {
      Helpers::updateItemVisualsKeepingOrder(
          tile, firstOwned, registry_, seedId, myOwnerId,
          Helpers::AlignedInsertLayer::Border);
    }
    return true;
  }

  const DrawContext localCtx =
      Helpers::resolveAlignedDrawContext(registry_, this, ctx);
  Helpers::insertItemRespectingProps(
      tile, Types::createTypedItem(localCtx, seedId),
      Helpers::AlignedInsertLayer::Border, localCtx.brushRegistry);
  return true;
}

bool BorderBrush::eraseFromTile(Domain::Tile &tile) const {
  return tile.removeItemsIf([this](const Domain::Item *item) {
           return ownsItem(item);
         }) > 0;
}

uint16_t BorderBrush::selectItem(EdgeType align, std::mt19937 *rng) const {
  const auto idx = static_cast<size_t>(align);
  if (idx >= kEdgeTypeCount) {
    return 0;
  }
  return Helpers::selectWeightedItem(itemsByEdge_[idx],
                                     rng ? *rng : registry_.getRng());
}

uint16_t BorderBrush::selectSeedItem(const DrawContext *ctx,
                                     std::mt19937 *rng) const {
  const bool invert = (ctx != nullptr) && isInvertEdgesActive(*ctx);
  const EdgeType preferred =
      invert ? invertEdge(EdgeType::S) : EdgeType::S;
  if (const uint16_t id = selectItem(preferred, rng); id != 0) {
    return id;
  }
  if (firstInsertedItemId_ != 0) {
    return firstInsertedItemId_;
  }
  for (size_t i = 1; i < kEdgeTypeCount; ++i) {
    if (const uint16_t id = selectItem(static_cast<EdgeType>(i), rng);
        id != 0) {
      return id;
    }
  }
  return 0;
}

bool BorderBrush::tileHasBrush(const Domain::Tile *tile) const {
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
