#include "BrushUtils.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Domain/IClientDataProvider.h"
#include "Domain/ItemFactory.h"

namespace MapEditor::Brushes::Types {

std::unique_ptr<Domain::Item> createTypedItem(const DrawContext &ctx,
                                              uint16_t itemId,
                                              std::optional<uint16_t> subtype) {
  auto applyOwnership = [&ctx](std::unique_ptr<Domain::Item> item) {
    if (item && ctx.ownerBrushId != InvalidBrushId) {
      item->setOwnerBrushId(ctx.ownerBrushId);
    }
    return item;
  };

  if (ctx.brushRegistry) {
    return applyOwnership(ctx.brushRegistry->createItem(itemId, subtype));
  }

  const auto *type =
      ctx.clientData ? ctx.clientData->getItemTypeByServerId(itemId) : nullptr;
  return applyOwnership(Domain::ItemFactory::create(
      itemId, type, Domain::ItemInitParams{.subtype = subtype}));
}

void updateItemVisuals(Domain::Item &item,
                       const Domain::IClientDataProvider *clientData,
                       uint16_t itemId, BrushId ownerBrushId) {
  item.setServerId(itemId);
  item.setOwnerBrushId(ownerBrushId);

  if (clientData) {
    if (const auto *itemType = clientData->getItemTypeByServerId(itemId)) {
      item.setType(itemType);
      item.setClientId(itemType->client_id);
      return;
    }
  }

  item.setType(nullptr);
  item.setClientId(0);
}

void updateItemVisuals(Domain::Item &item, const BrushRegistry &registry,
                       uint16_t itemId, BrushId ownerBrushId) {
  updateItemVisuals(item, registry.getClientDataService(), itemId, ownerBrushId);
}

bool itemBlocksPlacement(const Domain::Item *item) {
  if (!item) {
    return false;
  }
  const auto *type = item->getType();
  return type != nullptr && type->isBlocking();
}

DrawContext::AltGroundReplaceState
captureAltGroundReplaceState(const BrushRegistry *registry,
                             const Domain::Tile *anchorTile) {
  const bool hasSolidGround =
      anchorTile &&
      (registry ? GroundBrush::hasEffectiveGround(*registry, *anchorTile)
                : anchorTile->hasGround());
  if (!hasSolidGround) {
    return {.active = true, .emptyOnly = true};
  }
  const GroundBrush *gb =
      registry ? GroundBrush::resolveGroundBrush(*registry, *anchorTile)
               : nullptr;
  if (gb != nullptr) {
    return {
        .active = true,
        .emptyOnly = false,
        .replaceBrush = gb,
        .replaceRawGroundId = 0,
    };
  }
  return {
      .active = true,
      .emptyOnly = false,
      .replaceBrush = nullptr,
      .replaceRawGroundId =
          static_cast<uint16_t>(anchorTile->getGround()->getServerId()),
  };
}

bool shouldSkipAltGroundPlacement(const BrushRegistry *registry,
                                  const Domain::Tile &tile,
                                  const DrawContext &ctx) {
  if ((ctx.modifiers & Modifiers::Alt) == 0) {
    if (ctx.altReplace) {
      *ctx.altReplace = {};
    }
    return false;
  }

  if (!ctx.altReplace) {
    return false;
  }

  if (!ctx.altReplace->active) {
    *ctx.altReplace = captureAltGroundReplaceState(registry, &tile);
  }

  if (ctx.altReplace->emptyOnly) {
    return registry ? GroundBrush::hasEffectiveGround(*registry, tile)
                    : tile.hasGround();
  }

  if (ctx.altReplace->replaceBrush != nullptr) {
    const auto *currentBrush =
        registry ? GroundBrush::resolveGroundBrush(*registry, tile) : nullptr;
    return currentBrush != ctx.altReplace->replaceBrush;
  }

  if (ctx.altReplace->replaceRawGroundId != 0) {
    const bool hasSolidGround =
        registry ? GroundBrush::hasEffectiveGround(*registry, tile)
                 : tile.hasGround();
    if (!hasSolidGround) {
      return true;
    }
    if (registry && GroundBrush::resolveGroundBrush(*registry, tile) != nullptr) {
      return true;
    }
    return static_cast<uint16_t>(tile.getGround()->getServerId()) !=
           ctx.altReplace->replaceRawGroundId;
  }

  return true;
}

bool tileHasBlockingContents(const Domain::Tile *tile) {
  if (!tile) {
    return false;
  }

  if (itemBlocksPlacement(tile->getGround())) {
    return true;
  }

  for (const auto &item : tile->getItems()) {
    if (itemBlocksPlacement(item.get())) {
      return true;
    }
  }

  return false;
}

bool isGroundOrRawGroundBrush(const IBrush *brush,
                              const Domain::IClientDataProvider *clientData) {
  if (!brush) {
    return false;
  }
  if (brush->getType() == BrushType::Ground) {
    return true;
  }
  if (brush->getType() == BrushType::Raw) {
    const auto *rawBrush = asBrush<RawBrush>(brush);
    if (!rawBrush) {
      return false;
    }
    const Domain::ItemType *type = rawBrush->getCachedType();
    if (!type && clientData) {
      type = clientData->getItemTypeByServerId(rawBrush->getItemId());
    }
    return type && type->isGround();
  }
  return false;
}

} // namespace MapEditor::Brushes::Types
