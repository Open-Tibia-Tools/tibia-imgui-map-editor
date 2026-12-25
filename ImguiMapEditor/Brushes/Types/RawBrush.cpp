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

bool RawBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                    const DrawContext &ctx) {
  if (!tile || itemId_ == 0) {
    return false;
  }

  // RAW items are literal/unowned (do not stamp RawBrush ownerBrushId onto
  // tiles or items, avoiding TileExtraData allocations and Doodad/Ground
  // ownership conflicts).
  DrawContext rawCtx = ctx;
  rawCtx.ownerBrushId = InvalidBrushId;
  auto item = Types::createTypedItem(rawCtx, static_cast<uint16_t>(itemId_));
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
    return false;
  }

  const bool rawLikeSimone =
      ctx.brushSettings ? ctx.brushSettings->getRawLikeSimone() : true;
  const bool altPressed = (ctx.modifiers & Modifiers::Alt) != 0;

  if (rawLikeSimone && !altPressed && isSimoneReplaceable(type)) {
    tile->removeItemsIf([&ctx](const Domain::Item *existingItem) {
      if (!existingItem) {
        return false;
      }
      const Domain::ItemType *existingType = existingItem->getType();
      if (!existingType && ctx.clientData) {
        existingType = ctx.clientData->getItemTypeByServerId(
            static_cast<uint16_t>(existingItem->getServerId()));
      }
      return isSimoneReplaceable(existingType);
    });
  }

  // Add to tile (sorting is handled by Tile::addItem; RawBrush is not a GroundBrush)
  const bool isGroundItem = type && type->isGround();
  if (isGroundItem &&
      Types::shouldSkipAltGroundPlacement(ctx.brushRegistry, *tile, ctx)) {
    return false;
  }
  tile->addItem(std::move(item));
  if (isGroundItem) {
    tile->setGroundBrushId(InvalidBrushId);
  }
  map.markChanged();
  return true;
}

bool RawBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  if (!tile) {
    return false;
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
  return removed;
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
