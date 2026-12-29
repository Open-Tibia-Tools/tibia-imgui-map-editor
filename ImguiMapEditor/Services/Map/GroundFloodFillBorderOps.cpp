#include "GroundFloodFillTarget.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Types/GroundBrush.h"
#include "Core/BrushId.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Domain/IClientDataProvider.h"
#include "Services/Map/Fill/FillRegionUtils.h"
#include "Utils/HashUtils.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <queue>
#include <random>
#include <unordered_set>

namespace MapEditor::Services::Map {

namespace {

bool blockHasItemId(const Brushes::BorderBlock &block, uint16_t itemId,
                    Brushes::EdgeType *outEdge = nullptr) {
  for (size_t i = 0; i < Brushes::BorderBlock::kEdgeTypeCount; ++i) {
    const auto edge = static_cast<Brushes::EdgeType>(i);
    if (!block.hasItemsFor(edge)) continue;
    for (const auto &[id, _] : block.getItems(edge)) {
      if (id == itemId) {
        if (outEdge) *outEdge = edge;
        return true;
      }
    }
  }
  return false;
}

Brushes::EdgeType resolveBorderItemEdge(const Brushes::BrushRegistry &registry,
                                        const Brushes::GroundBrush *sourceBrush,
                                        uint16_t itemId) {
  if (const auto *meta = registry.getBorderItemMetadata(itemId);
      meta && meta->alignment != Brushes::EdgeType::None) {
    return meta->alignment;
  }
  Brushes::EdgeType edge = Brushes::EdgeType::None;
  if (sourceBrush) {
    for (const auto &rule : sourceBrush->getBorderRules()) {
      if (blockHasItemId(rule.block, itemId, &edge) &&
          edge != Brushes::EdgeType::None) {
        return edge;
      }
    }
    if (sourceBrush->getOptionalBorder() &&
        blockHasItemId(*sourceBrush->getOptionalBorder(), itemId, &edge)) {
      return edge;
    }
  }
  return edge;
}

const std::vector<std::pair<uint32_t, uint32_t>> *
findTargetBorderItemsForEdge(const Brushes::GroundBrush &targetBrush,
                             Brushes::EdgeType edge) {
  if (edge == Brushes::EdgeType::None) return nullptr;
  const auto &rules = targetBrush.getBorderRules();
  for (const auto &rule : rules) {
    if (rule.outer && !rule.targetNone && rule.block.hasItemsFor(edge)) {
      return &rule.block.getItems(edge);
    }
  }
  for (const auto &rule : rules) {
    if (rule.outer && rule.block.hasItemsFor(edge)) {
      return &rule.block.getItems(edge);
    }
  }
  for (const auto &rule : rules) {
    if (rule.block.hasItemsFor(edge)) {
      return &rule.block.getItems(edge);
    }
  }
  if (targetBrush.getOptionalBorder() &&
      targetBrush.getOptionalBorder()->hasItemsFor(edge)) {
    return &targetBrush.getOptionalBorder()->getItems(edge);
  }
  return nullptr;
}

uint16_t pickWeightedBorderItem(
    const std::vector<std::pair<uint32_t, uint32_t>> &items,
    std::mt19937 &rng) {
  uint64_t totalWeight = 0;
  uint16_t firstValid = 0;
  for (const auto &[id, chance] : items) {
    if (id == 0 || id > std::numeric_limits<uint16_t>::max()) continue;
    if (firstValid == 0) firstValid = static_cast<uint16_t>(id);
    if (chance > 0) totalWeight += static_cast<uint64_t>(chance);
  }
  if (firstValid == 0) return 0;
  if (totalWeight == 0) return firstValid;
  std::uniform_int_distribution<uint64_t> dist(0, totalWeight - 1);
  const uint64_t roll = dist(rng);
  uint64_t cumulative = 0;
  for (const auto &[id, chance] : items) {
    if (id == 0 || id > std::numeric_limits<uint16_t>::max() || chance == 0) {
      continue;
    }
    cumulative += static_cast<uint64_t>(chance);
    if (roll < cumulative) return static_cast<uint16_t>(id);
  }
  return firstValid;
}

std::vector<Domain::Position> collectBorderOnlyFillPositions(
    const Domain::ChunkedMap &map, const Brushes::BrushRegistry &registry,
    const Domain::IClientDataProvider *clientData, const GroundFillSeed &seed,
    const GroundPatchMatcher &matcher, int32_t maxRadius, bool constrainToRoom,
    size_t maxTiles, bool &cappedOut) {
  std::vector<Domain::Position> positions;
  std::unordered_set<Domain::Position> visited;
  std::queue<Domain::Position> queue;

  visited.insert(seed.seedPos);
  queue.push(seed.seedPos);
  while (!queue.empty()) {
    const Domain::Position pos = queue.front();
    queue.pop();
    positions.push_back(pos);

    for (int32_t dy = -1; dy <= 1; ++dy) {
      for (int32_t dx = -1; dx <= 1; ++dx) {
        if (dx == 0 && dy == 0) continue;
        const int64_t nx64 = static_cast<int64_t>(pos.x) + dx;
        const int64_t ny64 = static_cast<int64_t>(pos.y) + dy;
        if (nx64 < std::numeric_limits<int32_t>::min() ||
            nx64 > std::numeric_limits<int32_t>::max() ||
            ny64 < std::numeric_limits<int32_t>::min() ||
            ny64 > std::numeric_limits<int32_t>::max()) continue;
        const Domain::Position next{static_cast<int32_t>(nx64),
                                    static_cast<int32_t>(ny64), pos.z};
        if (!Fill::withinMapBounds(map, next.x, next.y, next.z) ||
            visited.contains(next)) continue;
        if (constrainToRoom && dx != 0 && dy != 0) {
          const Domain::Tile *o1 = map.getTile(next.x, pos.y, pos.z);
          const Domain::Tile *o2 = map.getTile(pos.x, next.y, pos.z);
          if ((o1 && Fill::isWallOrDoorTile(*o1, &registry, clientData)) ||
              (o2 && Fill::isWallOrDoorTile(*o2, &registry, clientData))) {
            continue;
          }
        }
        const Domain::Tile *nt = map.getTile(next);
        if (!nt || !matcher.tileHasTargetBorder(*nt)) continue;
        if (constrainToRoom &&
            Fill::isWallOrDoorTile(*nt, &registry, clientData)) continue;
        if (std::abs(nx64 - static_cast<int64_t>(seed.seedPos.x)) > maxRadius ||
            std::abs(ny64 - static_cast<int64_t>(seed.seedPos.y)) > maxRadius) {
          cappedOut = true;
          continue;
        }
        if (positions.size() + queue.size() >= maxTiles) {
          cappedOut = true;
          continue;
        }
        visited.insert(next);
        queue.push(next);
      }
    }
  }

  std::sort(positions.begin(), positions.end());
  return positions;
}

bool swapBorderItemsOnTile(Domain::Tile &after,
                           const Brushes::BrushRegistry &registry,
                           const Domain::IClientDataProvider *clientData,
                           const Brushes::GroundBrush *sourceBrush,
                           const Brushes::GroundBrush &activeBrush,
                           const GroundPatchMatcher &matcher,
                           Core::BrushId ownerBrushId, std::mt19937 &rng) {
  bool tileSwapped = false;
  std::vector<size_t> resortRemoveIndices;
  std::vector<std::unique_ptr<Domain::Item>> resortReplacements;
  const size_t itemCount = after.getItemCount();
  for (size_t i = 0; i < itemCount; ++i) {
    Domain::Item *it = after.getItem(i);
    if (!it || !matcher.itemBelongsToTargetBorder(*it)) continue;
    const uint16_t oldId = static_cast<uint16_t>(it->getServerId());
    const auto edge = resolveBorderItemEdge(registry, sourceBrush, oldId);
    const auto *candidates = findTargetBorderItemsForEdge(activeBrush, edge);
    if (!candidates) continue;
    const uint16_t newId = pickWeightedBorderItem(*candidates, rng);
    if (newId == 0 || newId == oldId) continue;
    auto replacement = registry.createItem(newId);
    if (!replacement) replacement = std::make_unique<Domain::Item>(newId);
    const Domain::ItemType *repType =
        replacement->getType()
            ? replacement->getType()
            : (clientData ? clientData->getItemTypeByServerId(newId) : nullptr);
    if (repType && repType->isGround()) continue;
    replacement->setOwnerBrushId(ownerBrushId);
    if (Domain::getItemStackTier(it->getType()) ==
        Domain::getItemStackTier(repType)) {
      after.removeItem(i);
      after.insertItem(i, std::move(replacement));
    } else {
      resortRemoveIndices.push_back(i);
      resortReplacements.push_back(std::move(replacement));
    }
    tileSwapped = true;
  }
  for (size_t k = resortRemoveIndices.size(); k-- > 0;) {
    after.removeItem(resortRemoveIndices[k]);
  }
  for (auto &rep : resortReplacements) {
    after.addStackedItem(std::move(rep));
  }
  return tileSwapped;
}

} // namespace

GroundFloodFillPlan planBorderOnlyFill(const Domain::ChunkedMap &map,
                                       const Brushes::BrushRegistry &registry,
                                       const Domain::IClientDataProvider *clientData,
                                       const GroundFillSeed &seed,
                                       const Brushes::GroundBrush &activeBrush,
                                       const Brushes::DrawContext &drawCtx,
                                       const GroundFloodFillOptions *options,
                                       size_t max_tiles) {
  GroundFloodFillPlan out;
  if (seed.kind != GroundFillSeed::Kind::BorderOnly || !seed.sourceBrush ||
      max_tiles == 0) {
    return out;
  }

  const int32_t maxRadius =
      options
          ? std::clamp<int32_t>(options->max_radius, 1,
                                Fill::kDefaultMaxFloodRadius)
          : Fill::kDefaultMaxFloodRadius;
  const bool constrainToRoom = options ? options->constrain_to_room : false;

  const GroundPatchMatcher matcher(registry, clientData, seed.sourceBrush, 0,
                                   false);
  const auto positions = collectBorderOnlyFillPositions(
      map, registry, clientData, seed, matcher, maxRadius, constrainToRoom,
      max_tiles, out.capped);

  uint32_t baseSeed = drawCtx.rng ? (*drawCtx.rng)() : Utils::kFnvOffsetBasis;
  Utils::mixSeed(baseSeed, activeBrush.getName());
  Utils::mixSeed(baseSeed, seed.sourceBrush->getName());
  Utils::mixSeed(baseSeed, static_cast<uint32_t>(positions.size()));
  std::mt19937 rng(baseSeed);

  const Core::BrushId ownerBrushId =
      drawCtx.ownerBrushId != Core::InvalidBrushId
          ? drawCtx.ownerBrushId
          : registry.getBrushId(&activeBrush);

  bool anyChanged = false;
  bool anySwapped = false;
  bool anyCleared = false;

  for (const auto &pos : positions) {
    const Domain::Tile *before = map.getTile(pos);
    if (!before) continue;
    const bool sameUnderlyingGround =
        before->hasGround() &&
        resolveGroundBrushForGroundItem(map, registry, clientData, *before) ==
            &activeBrush;
    auto after = before->clone();
    bool tileChanged = false;
    if (sameUnderlyingGround) {
      const size_t removed = after->removeItemsIf([&](const Domain::Item *it) {
        return it && matcher.itemBelongsToTargetBorder(*it);
      });
      if (removed > 0) {
        tileChanged = true;
        anyCleared = true;
      }
    } else if (swapBorderItemsOnTile(*after, registry, clientData,
                                     seed.sourceBrush, activeBrush, matcher,
                                     ownerBrushId, rng)) {
      tileChanged = true;
      anySwapped = true;
    }
    if (tileChanged && !before->hasSameState(after.get())) {
      after->markDirty();
      out.diffs.push_back({.position = pos, .after = std::move(after)});
      out.affected_positions.push_back(pos);
      anyChanged = true;
    }
  }

  out.border_only_swap = anyChanged;
  out.border_only_clear = anyChanged && anyCleared && !anySwapped;
  out.valid = anyChanged;
  return out;
}

} // namespace MapEditor::Services::Map
