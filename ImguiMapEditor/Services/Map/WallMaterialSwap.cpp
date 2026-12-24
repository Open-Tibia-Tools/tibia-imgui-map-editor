#include "WallMaterialSwap.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/Map/Fill/FillRegionUtils.h"
#include "Utils/HashUtils.h"
#include <algorithm>
#include <cstdint>
#include <random>
#include <unordered_set>

namespace MapEditor::Services::Map {

namespace {

constexpr int32_t kWallSwapRadius = 256;

[[nodiscard]] const Brushes::WallBrush *
findSourceWallBrushOnTile(const Domain::Tile *tile,
                          const Brushes::BrushRegistry &registry) {
  if (!tile) {
    return nullptr;
  }
  const auto &items = tile->getItems();
  for (auto it = items.rbegin(); it != items.rend(); ++it) {
    if (!*it) {
      continue;
    }
    if (const auto *wb = Fill::resolveBaseWallBrush(**it, registry)) {
      return wb;
    }
  }
  return nullptr;
}

[[nodiscard]] bool
tileContainsWallOfBrush(const Domain::Tile *tile,
                        const Brushes::WallBrush &sourceBrush,
                        const Brushes::BrushRegistry &registry) {
  if (!tile) {
    return false;
  }
  for (const auto &item : tile->getItems()) {
    if (!item) {
      continue;
    }
    const auto *wb = Fill::resolveBaseWallBrush(*item, registry);
    if (!wb) {
      continue;
    }
    if (wb == &sourceBrush || sourceBrush.ownsItem(item.get())) {
      return true;
    }
  }
  return false;
}

[[nodiscard]] std::vector<uint16_t>
collectArchwayIds(const Brushes::WallBrush &root, Brushes::WallAlign align) {
  std::vector<uint16_t> ids;
  const size_t alignIdx = static_cast<size_t>(align);
  if (alignIdx >= Brushes::WallBrush::kWallAlignCount) {
    return ids;
  }
  std::vector<const Brushes::WallBrush *> pending{&root};
  std::unordered_set<const Brushes::WallBrush *> visited;
  while (!pending.empty()) {
    const auto *brush = pending.back();
    pending.pop_back();
    if (!brush || !visited.insert(brush).second) {
      continue;
    }
    for (const auto &node : brush->getDoorNodes()[alignIdx]) {
      if (node.type != Brushes::DoorType::Archway) {
        continue;
      }
      for (const uint32_t itemId : node.items) {
        if (itemId > 0 && itemId <= 0xFFFFu) {
          ids.push_back(static_cast<uint16_t>(itemId));
        }
      }
    }
    for (const auto *redirect : brush->getRedirectBrushes()) {
      if (redirect && !visited.contains(redirect)) {
        pending.push_back(redirect);
      }
    }
  }
  return ids;
}

[[nodiscard]] uint16_t mapDoorItem(const Brushes::WallBrush &sourceBrush,
                                   const Brushes::WallBrush &targetBrush,
                                   Brushes::WallAlign align,
                                   const Brushes::DoorNode &origDoor,
                                   uint16_t origId) {
  if (origDoor.type == Brushes::DoorType::Archway) {
    const auto srcArchs = collectArchwayIds(sourceBrush, align);
    const auto dstArchs = collectArchwayIds(targetBrush, align);
    if (dstArchs.empty()) {
      return 0;
    }
    size_t archIdx = 0;
    for (size_t i = 0; i < srcArchs.size(); ++i) {
      if (srcArchs[i] == origId) {
        archIdx = i;
        break;
      }
    }
    return dstArchs[std::min(archIdx, dstArchs.size() - 1)];
  }

  auto tryType = [&](Brushes::DoorType t) -> uint16_t {
    if (const auto d = targetBrush.getDoorItemForAlign(
            align, t, origDoor.isOpen, origDoor.isLocked);
        d && d->getItem() != 0) {
      return static_cast<uint16_t>(d->getItem());
    }
    return 0;
  };

  if (const uint16_t mapped = tryType(origDoor.type); mapped != 0) {
    return mapped;
  }
  if (origDoor.type == Brushes::DoorType::NormalAlt) {
    return tryType(Brushes::DoorType::Normal);
  }
  return 0;
}

} // namespace

WallComponentResult collectConnectedWallComponent(
    const Domain::ChunkedMap &map, const Brushes::BrushRegistry &registry,
    const Domain::Position &startPos, const Brushes::WallBrush &targetBrush,
    size_t maxTiles) {
  WallComponentResult result;
  if (maxTiles == 0 ||
      !Fill::withinMapBounds(map, startPos.x, startPos.y, startPos.z)) {
    return result;
  }

  const Domain::Tile *startTile = map.getTile(startPos);
  const auto *sourceBrush = findSourceWallBrushOnTile(startTile, registry);
  if (!sourceBrush || sourceBrush == &targetBrush) {
    return result;
  }
  result.sourceBrush = sourceBrush;
  result.positions = Fill::collectBoundedCardinalRegion(
      map, startPos, maxTiles, kWallSwapRadius,
      [&](const Domain::Tile *t) {
        return tileContainsWallOfBrush(t, *sourceBrush, registry);
      },
      &result.capped);
  return result;
}

[[nodiscard]] WallSwapPlan buildWallSwapPlan(
    const Domain::ChunkedMap &map, const Brushes::BrushRegistry &registry,
    std::vector<Domain::Position> componentPositions,
    const Brushes::WallBrush *sourceBrushFilter,
    const Brushes::WallBrush &targetBrush, bool capped, uint32_t seed,
    bool autoBorder) {
  WallSwapPlan plan;
  plan.targetBrush = &targetBrush;
  plan.sourceBrush = sourceBrushFilter;
  plan.capped = capped;
  if (componentPositions.empty()) {
    return plan;
  }
  plan.componentPositions = std::move(componentPositions);

  std::unordered_set<Domain::Position, Fill::FillPosHash> componentSet(
      plan.componentPositions.begin(), plan.componentPositions.end());

  // Clone a 2-tile Chebyshev halo so border rebuilds see true outer neighbors.
  const auto clonePositions =
      Fill::gatherChebyshevHalo(map, plan.componentPositions, 2);
  Domain::ChunkedMap scratchMap;
  for (const auto &p : clonePositions) {
    if (const auto *existing = map.getTile(p)) {
      scratchMap.setTile(p, existing->clone());
    }
  }

  const auto targetBrushId = registry.getBrushId(&targetBrush);
  uint32_t baseSeed = seed != 0u ? seed : Utils::kFnvOffsetBasis;
  Utils::mixSeed(baseSeed, targetBrush.getName());
  if (sourceBrushFilter) {
    Utils::mixSeed(baseSeed, sourceBrushFilter->getName());
  }

  for (const auto &pos : plan.componentPositions) {
    auto *tile = scratchMap.getTile(pos);
    if (!tile) {
      continue;
    }
    uint32_t tileSeed = baseSeed;
    Utils::mixSeed(tileSeed, static_cast<uint32_t>(pos.x));
    Utils::mixSeed(tileSeed, static_cast<uint32_t>(pos.y));
    Utils::mixSeed(tileSeed, static_cast<uint32_t>(pos.z));
    std::mt19937 tileRng(tileSeed);

    bool tileChanged = false;
    std::vector<Domain::Item *> tileItems;
    tileItems.reserve(tile->getItemCount());
    for (const auto &item : tile->getItems()) {
      if (item) {
        tileItems.push_back(item.get());
      }
    }
    for (Domain::Item *item : tileItems) {
      const auto *itemBrush = Fill::resolveBaseWallBrush(*item, registry);
      if (!itemBrush || itemBrush == &targetBrush) {
        continue;
      }
      if (sourceBrushFilter && itemBrush != sourceBrushFilter &&
          !sourceBrushFilter->ownsItem(item)) {
        continue;
      }
      const uint16_t sid = static_cast<uint16_t>(item->getServerId());
      if (const auto origDoor = itemBrush->findDoorForItem(sid)) {
        const auto align =
            itemBrush->getAlignmentForItem(sid).value_or(origDoor->alignment);
        const uint16_t newId =
            mapDoorItem(*itemBrush, targetBrush, align, *origDoor, sid);
        if (newId != 0) {
          if (newId != sid || item->getOwnerBrushId() != targetBrushId) {
            Brushes::WallBrush::updateWallItemVisualsKeepingOrder(
                *tile, item, registry, newId, targetBrushId);
            tileChanged = true;
            ++plan.swappedDoors;
          }
        } else {
          ++plan.preservedUnmappedDoors;
        }
      } else {
        const auto align =
            itemBrush->getAlignmentForItem(sid).value_or(Brushes::WallAlign::Pole);
        uint16_t newId = targetBrush.getWallItemForAlign(align, &tileRng);
        if (newId == 0) {
          newId = targetBrush.getPreviewItemId();
        }
        if (newId != 0) {
          if (newId != sid || item->getOwnerBrushId() != targetBrushId) {
            Brushes::WallBrush::updateWallItemVisualsKeepingOrder(
                *tile, item, registry, newId, targetBrushId);
            tileChanged = true;
            ++plan.swappedWalls;
          }
        }
      }
    }
    if (tileChanged) {
      tile->markDirty();
    }
  }

  const auto rebuildPositions =
      Fill::gatherChebyshevHalo(map, plan.componentPositions, 1);

  if (autoBorder) {
    std::mt19937 rng(baseSeed);
    targetBrush.rebuildTiles(scratchMap, rebuildPositions, &rng);
    for (const auto &np : rebuildPositions) {
      if (componentSet.contains(np)) {
        continue;
      }
      const auto *nbTile = scratchMap.getTile(np);
      if (!nbTile) {
        continue;
      }
      std::vector<const Brushes::WallBrush *> nbBrushes;
      for (const auto &item : nbTile->getItems()) {
        if (!item) {
          continue;
        }
        const auto *wb = Fill::resolveBaseWallBrush(*item, registry);
        if (!wb || wb == &targetBrush) {
          continue;
        }
        if (std::find(nbBrushes.begin(), nbBrushes.end(), wb) ==
            nbBrushes.end()) {
          nbBrushes.push_back(wb);
        }
      }
      for (const auto *wb : nbBrushes) {
        wb->rebuildTile(scratchMap, np, &rng);
      }
    }
  }

  for (const auto &pos : rebuildPositions) {
    const auto *before = map.getTile(pos);
    const auto *after = scratchMap.getTile(pos);
    const bool differs =
        (before == nullptr) != (after == nullptr) ||
        (before && after && !before->hasSameState(after));
    if (differs) {
      plan.diffs.push_back(
          {.position = pos, .after = after ? after->clone() : nullptr});
    }
  }

  plan.valid = !plan.diffs.empty();
  return plan;
}

WallSwapPlan planWallMaterialSwap(const Domain::ChunkedMap &map,
                                  const Brushes::BrushRegistry &registry,
                                  const Domain::Position &startPos,
                                  const Brushes::WallBrush &targetBrush,
                                  uint32_t seed, bool autoBorder,
                                  size_t maxTiles) {
  auto component =
      collectConnectedWallComponent(map, registry, startPos, targetBrush, maxTiles);
  if (!component.sourceBrush || component.positions.empty()) {
    WallSwapPlan empty;
    empty.targetBrush = &targetBrush;
    return empty;
  }
  return buildWallSwapPlan(map, registry, std::move(component.positions),
                           component.sourceBrush, targetBrush, component.capped,
                           seed, autoBorder);
}

WallSwapPlan planWallMaterialSwapForPositions(
    const Domain::ChunkedMap &map, const Brushes::BrushRegistry &registry,
    std::span<const Domain::Position> positions,
    const Brushes::WallBrush &targetBrush, uint32_t seed, bool autoBorder,
    size_t maxTiles) {
  std::vector<Domain::Position> eligible;
  eligible.reserve(std::min<size_t>(positions.size(), maxTiles));
  bool capped = false;
  for (const auto &p : positions) {
    if (!Fill::withinMapBounds(map, p.x, p.y, p.z)) {
      continue;
    }
    const auto *tile = map.getTile(p);
    if (!tile) {
      continue;
    }
    bool hasSwappable = false;
    for (const auto &item : tile->getItems()) {
      if (item) {
        if (const auto *wb = Fill::resolveBaseWallBrush(*item, registry);
            wb && wb != &targetBrush) {
          hasSwappable = true;
          break;
        }
      }
    }
    if (!hasSwappable) {
      continue;
    }
    if (eligible.size() >= maxTiles) {
      capped = true;
      break;
    }
    eligible.push_back(p);
  }
  std::sort(eligible.begin(), eligible.end());
  eligible.erase(std::unique(eligible.begin(), eligible.end()), eligible.end());
  return buildWallSwapPlan(map, registry, std::move(eligible), nullptr,
                           targetBrush, capped, seed, autoBorder);
}

WallSwapApplyResult applyWallMaterialSwap(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const WallSwapPlan &plan) {
  WallSwapApplyResult result;
  if (!plan.valid || !plan.targetBrush || plan.diffs.empty()) {
    return result;
  }

  history.beginOperation("Wall Swap: " + plan.targetBrush->getName(),
                         Domain::History::ActionType::Draw, nullptr);
  result.changedPositions.reserve(plan.diffs.size());
  for (const auto &diff : plan.diffs) {
    history.recordTileBefore(diff.position, map.getTile(diff.position));
    if (diff.after) {
      map.setTile(diff.position, diff.after->clone());
    } else {
      map.removeTile(diff.position);
    }
    result.changedPositions.push_back(diff.position);
  }
  map.markChanged();
  history.endOperation(&map, nullptr);

  result.applied = true;
  result.capped = plan.capped;
  result.swappedTiles = plan.componentPositions.size();
  result.swappedDoors = plan.swappedDoors;
  return result;
}

} // namespace MapEditor::Services::Map
