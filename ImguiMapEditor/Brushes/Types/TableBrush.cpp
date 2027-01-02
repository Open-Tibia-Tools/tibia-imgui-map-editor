#include "TableBrush.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Helpers/AlignedBrushHelpers.h"
#include "Brushes/Helpers/BorderOwnershipHelpers.h"
#include "Brushes/Types/BrushUtils.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Brushes/Core/IBrushSettings.h"
#include "Services/Brushes/TableLookupService.h"
#include <utility>
#include <vector>

namespace MapEditor::Brushes {

TableBrush::TableBrush(std::string name, uint32_t lookId,
                       BrushRegistry &registry)
    : BrushBase(std::move(name), lookId, true), registry_(registry) {}

TableBrush::~TableBrush() {
  registry_.onBrushDestroying(this);
}

bool TableBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                      const DrawContext &ctx) {
  if (!tile) {
    return false;
  }

  std::vector<const TableBrush *> swappedOthers;
  if ((ctx.modifiers & Modifiers::Alt) != 0) {
    Helpers::collectAlignedBrushesOnTile<TableBrush>(
        *tile, registry_, BrushType::Table, this, swappedOthers);
  }

  if (!placeAloneTile(*tile, ctx)) {
    return false;
  }

  if (!ctx.brushSettings || ctx.brushSettings->getAutoBorder()) {
    const Domain::Position center = tile->getPosition();
    rebuildAround(map, center, ctx.rng, &ctx);
    for (const auto *other : swappedOthers) {
      other->rebuildAround(map, center, ctx.rng, &ctx);
    }
  }
  map.markChanged();
  return true;
}

bool TableBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  return undraw(map, tile, true);
}

bool TableBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
                        const DrawContext &ctx) {
  if (!tile || !eraseFromTile(*tile)) {
    return false;
  }
  if (!ctx.brushSettings || ctx.brushSettings->getAutoBorder()) {
    rebuildAround(map, tile->getPosition(), ctx.rng, &ctx);
  }
  map.markChanged();
  return true;
}

bool TableBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
                        bool autoBorder) {
  if (!tile || !eraseFromTile(*tile)) {
    return false;
  }
  if (autoBorder) {
    rebuildAround(map, tile->getPosition());
  }
  map.markChanged();
  return true;
}

bool TableBrush::ownsItem(const Domain::Item *item) const {
  const uint16_t sid = Helpers::tryGetServerId16(item);
  return sid != 0 && ownedItemIds_.contains(sid) &&
         Helpers::isItemOwnedByExactBrush(item, *this, registry_);
}

void TableBrush::collectOwnedItemIds(std::vector<uint16_t> &out) const {
  std::unordered_set<uint16_t> seen;
  out.reserve(out.size() + ownedItemIds_.size());
  for (const auto &items : itemsByAlign_) {
    for (const auto &[itemId, _] : items) {
      if (itemId != 0 && seen.insert(itemId).second) {
        out.push_back(itemId);
      }
    }
  }
}

void TableBrush::addAlignedItem(TableAlign align, uint16_t itemId,
                                uint32_t chance) {
  const auto idx = static_cast<size_t>(align);
  if (idx >= kTableAlignCount || itemId == 0) {
    return;
  }
  itemsByAlign_[idx].emplace_back(itemId, chance);
  ownedItemIds_.insert(itemId);
  registry_.registerItemBinding(itemId, this);
  if (lookId_ == 0) {
    lookId_ = itemId;
  }
}

uint16_t TableBrush::getPreviewItemId() const {
  const auto &horiz = itemsByAlign_[static_cast<size_t>(TableAlign::Horizontal)];
  if (const uint16_t id = Helpers::selectFirstPositiveItem(horiz); id != 0) {
    return id;
  }
  if (lookId_ != 0 && lookId_ <= 0xFFFFu) {
    return static_cast<uint16_t>(lookId_);
  }
  for (size_t i = 0; i < kTableAlignCount; ++i) {
    if (const uint16_t id = Helpers::selectFirstPositiveItem(itemsByAlign_[i]);
        id != 0) {
      return id;
    }
  }
  if (!horiz.empty() && horiz.front().first != 0) {
    return horiz.front().first;
  }
  for (size_t i = 0; i < kTableAlignCount; ++i) {
    for (const auto &[id, _] : itemsByAlign_[i]) {
      if (id != 0) {
        return id;
      }
    }
  }
  return 0;
}

std::optional<TableAlign>
TableBrush::findAlignForItem(uint16_t itemId) const noexcept {
  if (itemId == 0) {
    return std::nullopt;
  }
  std::optional<TableAlign> zeroChanceMatch;
  for (size_t i = 0; i < kTableAlignCount; ++i) {
    for (const auto &[id, w] : itemsByAlign_[i]) {
      if (id == itemId) {
        if (w > 0) {
          return static_cast<TableAlign>(i);
        }
        if (!zeroChanceMatch.has_value()) {
          zeroChanceMatch = static_cast<TableAlign>(i);
        }
      }
    }
  }
  return zeroChanceMatch;
}

bool TableBrush::placeAloneTile(Domain::Tile &tile,
                                const DrawContext &ctx) const {
  const BrushId myOwnerId =
      ctx.ownerBrushId != InvalidBrushId ? ctx.ownerBrushId
                                         : registry_.getBrushId(this);

  // Alt-Replace Material Swap: convert foreign tables in place without
  // painting empty tiles or touching already-matching tables.
  if ((ctx.modifiers & Modifiers::Alt) != 0) {
    std::vector<std::pair<Domain::Item *, TableAlign>> targets;
    for (const auto &item : tile.getItems()) {
      const uint16_t sid = Helpers::tryGetServerId16(item.get());
      if (sid == 0) {
        continue;
      }
      const auto *resolved = Helpers::resolveAlignedBrushForItem(
          item.get(), registry_, BrushType::Table);
      const auto *other = asBrush<TableBrush>(resolved);
      if (!other || other == this) {
        continue;
      }
      const TableAlign matchedAlign =
          other->findAlignForItem(sid).value_or(TableAlign::Alone);
      targets.emplace_back(item.get(), matchedAlign);
    }
    bool swappedAny = false;
    for (auto &[itemPtr, matchedAlign] : targets) {
      const uint16_t replacementId =
          selectItemWithFallback(matchedAlign, ctx.rng);
      if (replacementId == 0) {
        continue;
      }
      Helpers::updateItemVisualsKeepingOrder(
          tile, itemPtr, registry_, replacementId, myOwnerId,
          Helpers::AlignedInsertLayer::Table);
      swappedAny = true;
    }
    return swappedAny;
  }

  // Verify a replacement ID exists before modifying any existing table.
  const uint16_t itemId = selectItemWithFallback(TableAlign::Alone, ctx.rng);
  if (itemId == 0) {
    return false;
  }

  // Unconditionally keep non-bottom tables underneath tabletop props by
  // updating existing matching tables in-place or sliding new ones under props.
  auto ownedItems = Helpers::collectOwnedItems(tile, *this);
  if (!ownedItems.empty()) {
    bool mutated = false;
    for (Domain::Item *owned : ownedItems) {
      if (owned->getServerId() == itemId &&
          owned->getOwnerBrushId() == myOwnerId) {
        continue;
      }
      Helpers::updateItemVisualsKeepingOrder(
          tile, owned, registry_, itemId, myOwnerId,
          Helpers::AlignedInsertLayer::Table);
      mutated = true;
    }
    return mutated;
  }
  const DrawContext localCtx =
      Helpers::resolveAlignedDrawContext(registry_, this, ctx);
  Helpers::insertItemRespectingProps(
      tile, Types::createTypedItem(localCtx, itemId),
      Helpers::AlignedInsertLayer::Table, localCtx.brushRegistry);
  return true;
}

bool TableBrush::eraseFromTile(Domain::Tile &tile) const {
  return tile.removeItemsIf([this](const Domain::Item *item) {
           return ownsItem(item);
         }) > 0;
}

void TableBrush::rebuildAround(Domain::ChunkedMap &map,
                               Domain::Position center,
                               std::mt19937 *rng,
                               const DrawContext *ctx) const {
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      rebuildTile(map, {center.x + dx, center.y + dy, center.z}, rng, ctx);
    }
  }
}

uint16_t TableBrush::selectItem(TableAlign align, std::mt19937 *rng) const {
  const auto idx = static_cast<size_t>(align);
  if (idx >= kTableAlignCount) {
    return 0;
  }
  return Helpers::selectWeightedItem(itemsByAlign_[idx],
                                     rng ? *rng : registry_.getRng());
}

uint16_t TableBrush::selectItemWithFallback(TableAlign align,
                                            std::mt19937 *rng) const {
  if (const uint16_t id = selectItem(align, rng); id != 0) {
    return id;
  }
  if (align != TableAlign::Alone) {
    if (const uint16_t id = selectItem(TableAlign::Alone, rng); id != 0) {
      return id;
    }
  }
  if (align != TableAlign::North) {
    if (const uint16_t id = selectItem(TableAlign::North, rng); id != 0) {
      return id;
    }
  }
  for (size_t i = 0; i < kTableAlignCount; ++i) {
    const auto candidate = static_cast<TableAlign>(i);
    if (candidate == align || candidate == TableAlign::Alone ||
        candidate == TableAlign::North) {
      continue;
    }
    if (const uint16_t id = selectItem(candidate, rng); id != 0) {
      return id;
    }
  }
  return 0;
}

void TableBrush::rebuildTile(Domain::ChunkedMap &map,
                             const Domain::Position &pos, std::mt19937 *rng,
                             const DrawContext *ctx) const {
  auto *tile = map.getTile(pos);
  if (!tile || !tileHasBrush(tile)) {
    return;
  }

  std::mt19937 *activeRng = rng ? rng : (ctx ? ctx->rng : nullptr);

  const auto neighborMask =
      Helpers::computeOwnedNeighborMask(map, *this, pos);
  const Services::Brushes::TableLookupService tableLookupService;
  const auto align = tableLookupService.getTableType(neighborMask);
  const auto alignIdx = static_cast<size_t>(align);
  if (alignIdx >= kTableAlignCount) {
    return;
  }

  // RME parity: if the target alignment bucket has no positive-chance items,
  // preserve existing items untouched instead of falling back.
  if (Helpers::selectFirstPositiveItem(itemsByAlign_[alignIdx]) == 0) {
    return;
  }

  const auto ownerBrushId = registry_.getBrushId(this);
  auto ownedItems = Helpers::collectOwnedItems(*tile, *this);
  // Update all matching stacked items in place so attributes and container
  // contents are preserved.
  for (Domain::Item *owned : ownedItems) {
    const uint16_t currentSid = Helpers::tryGetServerId16(owned);
    const uint16_t itemId = selectItem(align, activeRng);
    if (itemId == 0 || itemId == currentSid) {
      continue;
    }
    Helpers::updateItemVisualsKeepingOrder(
        *tile, owned, registry_, itemId, ownerBrushId,
        Helpers::AlignedInsertLayer::Table);
  }
}

bool TableBrush::tileHasBrush(const Domain::Tile *tile) const {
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
