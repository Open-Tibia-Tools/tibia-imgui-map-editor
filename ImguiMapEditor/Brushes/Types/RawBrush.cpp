#include "RawBrush.h"
#include "BrushUtils.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"

namespace MapEditor::Brushes {

RawBrush::RawBrush(uint16_t itemId, const Domain::ItemType *type)
    : BrushBase("RAW:" + std::to_string(itemId), itemId, true),
      itemId_(itemId), cachedType_(type) {}

void RawBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                    const DrawContext &ctx) {
  if (!tile) {
    return;
  }

  auto item = Types::createTypedItem(ctx, static_cast<uint16_t>(itemId_));
  if (!item) {
    item = std::make_unique<Domain::Item>(static_cast<uint16_t>(itemId_));
  }
  if (!item->getType() && cachedType_) {
    item->setType(cachedType_);
    item->setClientId(cachedType_->client_id);
  }

  const Domain::ItemType *type = item->getType();
  if (!type && ctx.clientData) {
    type = ctx.clientData->getItemTypeByServerId(itemId_);
    if (type) {
      item->setType(type);
      item->setClientId(type->client_id);
    }
  }
  if (!type && ctx.clientData) {
    return;
  }

  const bool rawLikeSimone =
      ctx.brushSettings ? ctx.brushSettings->getRawLikeSimone() : true;
  const bool altPressed = (ctx.modifiers & Modifiers::Alt) != 0;

  if (rawLikeSimone && !altPressed && type && type->isOnBottom() &&
      type->alwaysOnTopOrder() == 2) {
    tile->removeItemsIf([&ctx](const Domain::Item *existingItem) {
      if (!existingItem) {
        return false;
      }
      const Domain::ItemType *existingType = existingItem->getType();
      if (!existingType && ctx.clientData) {
        existingType = ctx.clientData->getItemTypeByServerId(
            static_cast<uint16_t>(existingItem->getServerId()));
      }
      return existingType && existingType->isOnBottom() &&
             existingType->alwaysOnTopOrder() == 2;
    });
  }

  // Add to tile (sorting is handled by Tile::addItem; RawBrush is not a GroundBrush)
  const bool isGroundItem = type && type->isGround();
  if (isGroundItem &&
      Types::shouldSkipAltGroundPlacement(ctx.brushRegistry, *tile, ctx)) {
    return;
  }
  tile->addItem(std::move(item));
  if (isGroundItem) {
    tile->setGroundBrushId(InvalidBrushId);
  }
  map.markChanged();
}

void RawBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  if (!tile) {
    return;
  }

  bool removed = false;
  if (tile->getGround() && ownsItem(tile->getGround())) {
    tile->removeGround();
    removed = true;
  }

  if (tile->removeItemsIf([this](const Domain::Item *item) {
        return ownsItem(item);
      }) > 0) {
    removed = true;
  }

  if (removed) {
    map.markChanged();
  }
}

bool RawBrush::ownsItem(const Domain::Item *item) const {
  return item && item->getServerId() == itemId_;
}

void RawBrush::collectOwnedItemIds(std::vector<uint16_t> &out) const {
  if (itemId_ != 0) {
    out.push_back(itemId_);
  }
}

} // namespace MapEditor::Brushes
