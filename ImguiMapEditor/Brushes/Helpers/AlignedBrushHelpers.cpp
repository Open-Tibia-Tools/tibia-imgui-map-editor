#include "AlignedBrushHelpers.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Helpers/BorderOwnershipHelpers.h"
#include "Brushes/Types/BrushUtils.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor::Brushes::Helpers {

DrawContext resolveAlignedDrawContext(const BrushRegistry &registry,
                                      const IBrush *brush,
                                      const DrawContext &ctx) noexcept {
  DrawContext localCtx = ctx;
  if (!localCtx.brushRegistry) {
    localCtx.brushRegistry = &registry;
  }
  if (!localCtx.clientData) {
    localCtx.clientData = registry.getClientDataService();
  }
  if (localCtx.ownerBrushId == InvalidBrushId && brush) {
    localCtx.ownerBrushId = registry.getBrushId(brush);
  }
  return localCtx;
}

void insertItemRespectingProps(Domain::Tile &tile,
                               std::unique_ptr<Domain::Item> item,
                               bool isCarpet, const BrushRegistry *registry) {
  if (!item) {
    return;
  }
  const Domain::ItemType *type = item->getType();
  if (type && (type->isGround() || type->isOnBottom())) {
    tile.addItem(std::move(item));
    return;
  }

  const auto &items = tile.getItems();
  size_t idx = 0;
  while (idx < items.size()) {
    const auto *existing = items[idx].get();
    const auto *existingType = existing ? existing->getType() : nullptr;
    if (!existingType || !existingType->isOnBottom()) {
      break;
    }
    ++idx;
  }

  while (idx < items.size()) {
    const auto *existing = items[idx].get();
    if (!existing) {
      ++idx;
      continue;
    }
    if (!registry) {
      break;
    }
    const bool existingIsCarpet = isItemAnyCarpet(existing, *registry);
    if (isCarpet) {
      if (existingIsCarpet) {
        ++idx;
        continue;
      }
      break;
    }
    const bool existingIsTable =
        resolveAlignedBrushForItem(existing, *registry, BrushType::Table) !=
        nullptr;
    if (existingIsCarpet || existingIsTable) {
      ++idx;
      continue;
    }
    break;
  }

  tile.insertItem(idx, std::move(item));
}

void updateItemVisualsKeepingOrder(Domain::Tile &tile,
                                   Domain::Item *targetItem,
                                   const BrushRegistry &registry,
                                   uint16_t newId, BrushId ownerBrushId,
                                   bool isCarpet) {
  if (!targetItem) {
    return;
  }

  const auto *clientData = registry.getClientDataService();
  const auto *candidateType =
      clientData ? clientData->getItemTypeByServerId(newId) : nullptr;
  if (candidateType && candidateType->isGround()) {
    if (targetItem == tile.getGround()) {
      Types::updateItemVisuals(*targetItem, registry, newId, ownerBrushId);
      tile.markDirty();
    } else {
      spdlog::warn("[AlignedBrushHelpers] Refusing to morph stacked item {} "
                   "into ground-typed item {}",
                   targetItem->getServerId(), newId);
    }
    return;
  }

  const auto *oldType = targetItem->getType();
  const bool oldOnBottom = oldType && oldType->isOnBottom();
  const int8_t oldOrder = oldOnBottom ? oldType->alwaysOnTopOrder() : 0;

  Types::updateItemVisuals(*targetItem, registry, newId, ownerBrushId);

  const auto *newType = targetItem->getType();
  const bool newOnBottom = newType && newType->isOnBottom();
  const int8_t newOrder = newOnBottom ? newType->alwaysOnTopOrder() : 0;

  if (oldOnBottom != newOnBottom || (newOnBottom && oldOrder != newOrder)) {
    const auto &items = tile.getItems();
    for (size_t i = 0; i < items.size(); ++i) {
      if (items[i].get() == targetItem) {
        auto extracted = tile.removeItem(i);
        if (extracted) {
          if (newOnBottom) {
            tile.addItem(std::move(extracted));
          } else {
            insertItemRespectingProps(tile, std::move(extracted), isCarpet,
                                      &registry);
          }
        }
        return;
      }
    }
  }

  tile.markDirty();
}

} // namespace MapEditor::Brushes::Helpers
