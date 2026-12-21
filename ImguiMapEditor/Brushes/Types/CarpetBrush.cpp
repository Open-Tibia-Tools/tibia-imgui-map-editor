#include "CarpetBrush.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Helpers/AlignedBrushHelpers.h"
#include "Brushes/Types/BrushUtils.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include "Services/Brushes/CarpetLookupService.h"
#include <algorithm>
#include <array>

namespace MapEditor::Brushes {

namespace {

DrawContext makeBorderContext(BrushRegistry &registry, const IBrush *owner) {
  DrawContext ctx;
  ctx.clientData = registry.getClientDataService();
  ctx.brushRegistry = &registry;
  ctx.ownerBrushId = registry.getBrushId(owner);
  return ctx;
}

} // namespace

CarpetBrush::CarpetBrush(std::string name, uint32_t lookId,
                         BrushRegistry &registry)
    : BrushBase(std::move(name), lookId, true), registry_(registry) {}

void CarpetBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                       const DrawContext &ctx) {
  if (!tile) {
    return;
  }

  placeCenterTile(*tile, ctx);
  if (!ctx.brushSettings || ctx.brushSettings->getAutoBorder()) {
    rebuildAround(map, tile->getPosition());
  }
  map.markChanged();
}

void CarpetBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  undraw(map, tile, true);
}

void CarpetBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
                         const DrawContext &ctx) {
  undraw(map, tile, !ctx.brushSettings || ctx.brushSettings->getAutoBorder());
}

void CarpetBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
                         bool autoBorder) {
  if (!tile) {
    return;
  }
  eraseFromTile(*tile);
  if (autoBorder) {
    rebuildAround(map, tile->getPosition());
  }
  map.markChanged();
}

bool CarpetBrush::ownsItem(const Domain::Item *item) const {
  return item && ownedItemIds_.contains(item->getServerId());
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

void CarpetBrush::addAlignedItem(EdgeType align, uint16_t itemId,
                                 uint32_t chance) {
  itemsByEdge_[static_cast<size_t>(align)].emplace_back(itemId, chance);
  ownedItemIds_.insert(itemId);
  registry_.registerItemBinding(itemId, this);
  if (lookId_ == 0) {
    lookId_ = itemId;
  }
}

uint16_t CarpetBrush::getPreviewItemId() const {
  const auto &centerItems = itemsByEdge_[static_cast<size_t>(EdgeType::Center)];
  if (!centerItems.empty() && centerItems.front().first != 0) {
    return centerItems.front().first;
  }
  if (lookId_ != 0) {
    return static_cast<uint16_t>(lookId_);
  }
  for (size_t i = 1; i < kEdgeTypeCount; ++i) {
    if (!itemsByEdge_[i].empty() && itemsByEdge_[i].front().first != 0) {
      return itemsByEdge_[i].front().first;
    }
  }
  return 0;
}

bool CarpetBrush::isAnyCarpetItem(const Domain::Item *item) const {
  if (!item) {
    return false;
  }
  if (ownsItem(item)) {
    return true;
  }
  for (auto *brush :
       registry_.getBrushesForItem(static_cast<uint16_t>(item->getServerId()))) {
    if (brush && brush->getType() == BrushType::Carpet) {
      return true;
    }
  }
  return false;
}

void CarpetBrush::eraseAnyCarpetFromTile(Domain::Tile &tile) const {
  tile.removeItemsIf(
      [this](const Domain::Item *item) { return isAnyCarpetItem(item); });
}

void CarpetBrush::placeCenterTile(Domain::Tile &tile,
                                  const DrawContext &ctx) const {
  eraseAnyCarpetFromTile(tile);
  const auto centerId = selectItemWithFallback(EdgeType::Center, ctx.rng);
  if (centerId != 0) {
    tile.addItem(Types::createTypedItem(ctx, centerId));
  }
}

void CarpetBrush::eraseFromTile(Domain::Tile &tile) const {
  tile.removeItemsIf([this](const Domain::Item *item) { return ownsItem(item); });
}

void CarpetBrush::rebuildAround(Domain::ChunkedMap &map,
                                const Domain::Position &center) const {
  std::vector<const CarpetBrush *> carpets;
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      const Domain::Position pos{center.x + dx, center.y + dy, center.z};
      const auto *tile = map.getTile(pos);
      if (!tile) {
        continue;
      }
      carpets.clear();
      carpets.push_back(this);
      for (const auto &item : tile->getItems()) {
        if (!item) {
          continue;
        }
        for (auto *b : registry_.getBrushesForItem(
                 static_cast<uint16_t>(item->getServerId()))) {
          if (const auto *cb = dynamic_cast<const CarpetBrush *>(b);
              cb && std::find(carpets.begin(), carpets.end(), cb) ==
                        carpets.end()) {
            carpets.push_back(cb);
          }
        }
      }
      for (const auto *cb : carpets) {
        cb->rebuildTile(map, pos);
      }
    }
  }
}

uint16_t CarpetBrush::selectItem(EdgeType align, std::mt19937 *rng) const {
  return Helpers::selectWeightedItem(
      itemsByEdge_[static_cast<size_t>(align)],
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

std::vector<CarpetBrush::PlannedItem>
CarpetBrush::planTile(const Domain::ChunkedMap &map,
                      const Domain::Position &pos, std::mt19937 *rng) const {
  const auto *tile = map.getTile(pos);
  if (!tile || !tileHasBrush(tile)) {
    return {};
  }

  const auto neighborMask =
      Helpers::computeOwnedNeighborMask(map, *this, pos);
  static const Services::Brushes::CarpetLookupService carpetLookupService;
  const auto packed = carpetLookupService.getCarpetTypes(neighborMask);
  auto types = Services::Brushes::CarpetLookupService::unpack(packed);
  if (types.empty()) {
    types.push_back(EdgeType::Center);
  }

  std::vector<PlannedItem> plan;
  plan.reserve(types.size());
  for (const auto edge : types) {
    const auto id = selectItem(edge, rng);
    if (id == 0) {
      continue;
    }
    plan.push_back(PlannedItem{.itemId = id, .alignment = edge});
  }

  // RME's fallback: if the lookup produced nothing useful, default to a
  // center item (or first non-empty slot) so the tile is never wiped.
  if (plan.empty()) {
    if (const auto id = selectItemWithFallback(EdgeType::Center, rng);
        id != 0) {
      plan.push_back(PlannedItem{.itemId = id, .alignment = EdgeType::Center});
    }
  }

  return plan;
}

void CarpetBrush::applyTilePlan(Domain::Tile &tile,
                                const std::vector<PlannedItem> &plan) const {
  if (plan.empty()) {
    return;
  }
  auto ownedItems = Helpers::collectOwnedItems(tile, *this);
  const auto ownerBrushId = registry_.getBrushId(this);

  for (size_t i = 0; i < plan.size(); ++i) {
    if (i < ownedItems.size()) {
      Types::updateItemVisuals(*ownedItems[i], registry_, plan[i].itemId,
                               ownerBrushId);
    } else {
      tile.addItem(Types::createTypedItem(makeBorderContext(registry_, this),
                                         plan[i].itemId));
    }
  }

  if (plan.size() < ownedItems.size()) {
    const auto keep = plan.size();
    tile.removeItemsIf([this, &ownedItems, keep](const Domain::Item *item) {
      if (!ownsItem(item)) {
        return false;
      }
      // remove any owned item that wasn't kept in plan
      auto it = std::find(ownedItems.begin(), ownedItems.end(), item);
      if (it == ownedItems.end()) {
        return true;
      }
      const auto index = static_cast<size_t>(std::distance(ownedItems.begin(), it));
      return index >= keep;
    });
  }
}

void CarpetBrush::rebuildTile(Domain::ChunkedMap &map,
                              const Domain::Position &pos,
                              std::mt19937 *rng) const {
  auto *tile = map.getTile(pos);
  if (!tile || !tileHasBrush(tile)) {
    return;
  }

  applyTilePlan(*tile, planTile(map, pos, rng));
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
