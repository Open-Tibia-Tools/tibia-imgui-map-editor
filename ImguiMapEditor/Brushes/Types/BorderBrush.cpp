#include "BorderBrush.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Helpers/AlignedBrushHelpers.h"
#include "Brushes/Helpers/AlignedRunHelpers.h"
#include "Brushes/Helpers/BorderOwnershipHelpers.h"
#include "Brushes/Types/BrushUtils.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Brushes/Core/IBrushSettings.h"
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace MapEditor::Brushes {

void expandBorderStraightRunsForTiles(
    const Domain::ChunkedMap &map, const BrushRegistry *registry,
    std::span<const Domain::Position> seedPositions,
    const BorderBrush *primaryBrush, bool includeForeignOnSeeds,
    std::vector<Domain::Position> &affected) {
  Helpers::expandStraightRunsForAlignedBrushes<BorderBrush>(
      map, registry, BrushType::Border, seedPositions, primaryBrush,
      includeForeignOnSeeds, affected);
}

BorderBrush::BorderBrush(uint32_t borderId, BrushRegistry &registry)
    : BrushBase(std::to_string(borderId), 0, true), borderId_(borderId),
      registry_(registry) {}

BorderBrush::~BorderBrush() {
  registry_.onBrushDestroying(this);
}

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

void BorderBrush::expandStraightRunAffected(
    const Domain::ChunkedMap &map,
    std::vector<Domain::Position> &affected) const {
  Helpers::expandStraightRunPositions(
      affected,
      [this, &map](const Domain::Position &p) {
        return tileHasBrush(map.getTile(p));
      },
      [this, &map](const Domain::Position &p) {
        return Helpers::computeOwnedNeighborMask(map, *this, p);
      });
}

bool BorderBrush::isHollowInteriorMask(TileNeighbor neighborMask) noexcept {
  constexpr uint8_t kCardinals =
      static_cast<uint8_t>(TileNeighbor::North) |
      static_cast<uint8_t>(TileNeighbor::East) |
      static_cast<uint8_t>(TileNeighbor::South) |
      static_cast<uint8_t>(TileNeighbor::West);
  const uint8_t bits = static_cast<uint8_t>(neighborMask);
  if ((bits & kCardinals) != kCardinals) {
    return false;
  }
  const int missingDiag =
      ((bits & static_cast<uint8_t>(TileNeighbor::Northwest)) == 0u ? 1 : 0) +
      ((bits & static_cast<uint8_t>(TileNeighbor::Northeast)) == 0u ? 1 : 0) +
      ((bits & static_cast<uint8_t>(TileNeighbor::Southwest)) == 0u ? 1 : 0) +
      ((bits & static_cast<uint8_t>(TileNeighbor::Southeast)) == 0u ? 1 : 0);
  return missingDiag != 1;
}

bool BorderBrush::hasPresenceAt(
    const Domain::ChunkedMap &map, const Domain::Position &pos,
    std::span<const Domain::Position> sortedVirtualPresence) const {
  return tileHasBrush(map.getTile(pos)) ||
         (!sortedVirtualPresence.empty() &&
          std::binary_search(sortedVirtualPresence.begin(),
                             sortedVirtualPresence.end(), pos));
}

TileNeighbor BorderBrush::computeNeighborMask(
    const Domain::ChunkedMap &map, const Domain::Position &pos,
    std::span<const Domain::Position> sortedVirtualPresence) const {
  uint8_t mask = 0u;
  for (const auto &[dx, dy, bit] : Helpers::kAlignedNeighborOffsets) {
    if (hasPresenceAt(map, Domain::Position{pos.x + dx, pos.y + dy, pos.z},
                      sortedVirtualPresence)) {
      mask |= static_cast<uint8_t>(bit);
    }
  }
  return static_cast<TileNeighbor>(mask);
}

bool BorderBrush::isHollowAt(
    const Domain::ChunkedMap &map, const Domain::Position &pos,
    std::span<const Domain::Position> sortedVirtualPresence) const {
  assert(std::is_sorted(sortedVirtualPresence.begin(),
                        sortedVirtualPresence.end()));
  return isHollowInteriorMask(
      computeNeighborMask(map, pos, sortedVirtualPresence));
}

void BorderBrush::rebuildAround(Domain::ChunkedMap &map,
                                const Domain::Position &center,
                                const DrawContext *ctx) const {
  std::mt19937 *rng = ctx ? ctx->rng : nullptr;
  const bool includeForeign = (ctx != nullptr && isReplaceMode(*ctx));

  std::vector<Domain::Position> baseSeeds;
  baseSeeds.reserve(9);
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      baseSeeds.emplace_back(center.x + dx, center.y + dy, center.z);
    }
  }

  std::vector<Domain::Position> affected = baseSeeds;
  expandBorderStraightRunsForTiles(map, &registry_, baseSeeds, this,
                                   includeForeign, affected);

  std::vector<const BorderBrush *> borders;
  borders.push_back(this);
  if (includeForeign) {
    for (const auto &pos : affected) {
      if (const auto *tile = map.getTile(pos)) {
        Helpers::collectAlignedBrushesOnTile<BorderBrush>(
            *tile, registry_, BrushType::Border, this, borders);
      }
    }
  }
  for (const auto *bb : borders) {
    bb->rebuildTilesSimultaneous(map, affected, rng, ctx);
  }
}

std::vector<BorderBrush::PlannedItem> BorderBrush::planTile(
    const Domain::ChunkedMap &map, const Domain::Position &pos,
    std::mt19937 *rng, const DrawContext *ctx,
    std::span<const Domain::Position> sortedVirtualPresence) const {
  const auto *tile = map.getTile(pos);
  if (!tile || !tileHasBrush(tile)) {
    return {};
  }

  std::mt19937 *activeRng = rng ? rng : (ctx ? ctx->rng : nullptr);
  const auto neighborMask =
      computeNeighborMask(map, pos, sortedVirtualPresence);
  if (isHollowInteriorMask(neighborMask)) {
    return {};
  }

  const auto types = Helpers::resolveAlignedEdgeTypes(
      neighborMask, pos,
      [this, &map, sortedVirtualPresence](
          const Domain::Position &p) -> std::optional<uint8_t> {
        if (!hasPresenceAt(map, p, sortedVirtualPresence)) {
          return std::nullopt;
        }
        return static_cast<uint8_t>(
            computeNeighborMask(map, p, sortedVirtualPresence));
      });

  const bool invert = (ctx != nullptr) && isInvertEdgesActive(*ctx);
  std::vector<PlannedItem> plan;
  plan.reserve(types.size());
  for (const auto rawEdge : types) {
    const EdgeType lookupEdge = invert ? invertEdge(rawEdge) : rawEdge;
    const uint16_t id = selectItem(lookupEdge, activeRng);
    if (id == 0) {
      continue;
    }
    plan.push_back(PlannedItem{.itemId = id, .alignment = lookupEdge});
  }

  if (plan.empty()) {
    const uint16_t fallbackId = selectSeedItem(ctx, activeRng);
    if (fallbackId != 0) {
      const EdgeType fallbackEdge =
          invert ? invertEdge(EdgeType::S) : EdgeType::S;
      plan.push_back(
          PlannedItem{.itemId = fallbackId, .alignment = fallbackEdge});
    }
  }

  return plan;
}

void BorderBrush::applyTilePlan(Domain::Tile &tile,
                                const std::vector<PlannedItem> &plan) const {
  Helpers::applyAlignedTilePlan(tile, *this, registry_, plan,
                                Helpers::AlignedInsertLayer::Border,
                                /*eraseWhenEmpty=*/true,
                                /*requireOwnerMatch=*/true);
}

void BorderBrush::rebuildTile(Domain::ChunkedMap &map,
                              const Domain::Position &pos, std::mt19937 *rng,
                              const DrawContext *ctx) const {
  auto *tile = map.getTile(pos);
  if (!tile || !tileHasBrush(tile)) {
    return;
  }

  applyTilePlan(*tile, planTile(map, pos, rng, ctx));
}

void BorderBrush::rebuildTilesSimultaneous(
    Domain::ChunkedMap &map, std::span<const Domain::Position> positions,
    std::mt19937 *rng, const DrawContext *ctx,
    std::span<const Domain::Position> sortedVirtualPresence,
    WorldTileSeedFn tileSeedFn, uint32_t worldSeedBase) const {
  assert(std::is_sorted(sortedVirtualPresence.begin(),
                        sortedVirtualPresence.end()));
  std::vector<std::pair<Domain::Position, std::vector<PlannedItem>>> planned;
  planned.reserve(positions.size());
  for (const auto &pos : positions) {
    const auto *tile = map.getTile(pos);
    if (!tile || !tileHasBrush(tile)) {
      continue;
    }
    if (tileSeedFn) {
      std::mt19937 tileRng(tileSeedFn(worldSeedBase, pos));
      planned.emplace_back(
          pos, planTile(map, pos, &tileRng, ctx, sortedVirtualPresence));
    } else {
      planned.emplace_back(
          pos, planTile(map, pos, rng, ctx, sortedVirtualPresence));
    }
  }
  for (const auto &[pos, plan] : planned) {
    if (auto *tile = map.getTile(pos)) {
      applyTilePlan(*tile, plan);
    }
  }
}

} // namespace MapEditor::Brushes
