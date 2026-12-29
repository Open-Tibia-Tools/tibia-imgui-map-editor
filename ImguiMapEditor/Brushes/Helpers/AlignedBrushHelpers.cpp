#include "AlignedBrushHelpers.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Helpers/BorderOwnershipHelpers.h"
#include "Brushes/Types/BrushUtils.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Domain/IClientDataProvider.h"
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
                               AlignedInsertLayer layer,
                               const BrushRegistry *registry) {
  if (!item) {
    return;
  }
  const Domain::ItemType *type = item->getType();
  if (type && (type->isOnBottom() || type->isOnTop())) {
    tile.addStackedItem(std::move(item));
    return;
  }

  const auto &items = tile.getItems();
  size_t idx = 0;
  while (idx < items.size()) {
    const auto *existing = items[idx].get();
    const auto *existingType = existing ? existing->getType() : nullptr;
    if (!existingType || existingType->isOnTop() ||
        !existingType->isOnBottom()) {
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
    const auto *existingType = existing->getType();
    if (existingType && existingType->isOnTop()) {
      break;
    }
    if (!registry) {
      break;
    }
    const bool existingIsBorder =
        isItemBorderBrushOwned(existing, *registry) ||
        isItemGroundBorder(existing, *registry);
    if (layer == AlignedInsertLayer::Border) {
      if (existingIsBorder) {
        ++idx;
        continue;
      }
      break;
    }
    const bool existingIsCarpet = isItemAnyCarpet(existing, *registry);
    if (layer == AlignedInsertLayer::Carpet) {
      if (existingIsBorder || existingIsCarpet) {
        ++idx;
        continue;
      }
      break;
    }
    const bool existingIsTable =
        resolveAlignedBrushForItem(existing, *registry, BrushType::Table) !=
        nullptr;
    if (existingIsBorder || existingIsCarpet || existingIsTable) {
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
                                   AlignedInsertLayer layer) {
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

  const auto oldTier = Domain::getItemStackTier(targetItem->getType());

  Types::updateItemVisuals(*targetItem, registry, newId, ownerBrushId);

  const auto newTier = Domain::getItemStackTier(targetItem->getType());

  if (oldTier != newTier) {
    const auto &items = tile.getItems();
    for (size_t i = 0; i < items.size(); ++i) {
      if (items[i].get() == targetItem) {
        auto extracted = tile.removeItem(i);
        if (extracted) {
          if (newTier.onBottom || newTier.onTop) {
            tile.addStackedItem(std::move(extracted));
          } else {
            insertItemRespectingProps(tile, std::move(extracted), layer,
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
