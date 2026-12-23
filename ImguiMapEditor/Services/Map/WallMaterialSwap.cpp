#include "WallMaterialSwap.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/BrushUtils.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Utils/HashUtils.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <queue>
#include <random>
#include <unordered_set>

namespace MapEditor::Services::Map {

namespace {

constexpr int32_t kWallSwapRadius = 256;
constexpr std::array<std::pair<int32_t, int32_t>, 4> kCardinalDirs{{
    {0, -1},
    {-1, 0},
    {1, 0},
    {0, 1},
}};

struct PosHash {
  size_t operator()(const Domain::Position &p) const noexcept {
    uint32_t h = Utils::kFnvOffsetBasis;
    Utils::mixSeed(h, static_cast<uint32_t>(p.x));
    Utils::mixSeed(h, static_cast<uint32_t>(p.y));
    Utils::mixSeed(h, static_cast<uint32_t>(p.z));
    return static_cast<size_t>(h);
  }
};

[[nodiscard]] bool withinMapBounds(const Domain::ChunkedMap &map, int32_t x,
                                   int32_t y, int16_t z) noexcept {
  if (z < Domain::ChunkedMap::FLOOR_MIN || z > Domain::ChunkedMap::FLOOR_MAX) {
    return false;
  }
  if (x < 0 || y < 0) {
    return false;
  }
  if (map.getWidth() > 0 && x >= static_cast<int32_t>(map.getWidth())) {
    return false;
  }
  if (map.getHeight() > 0 && y >= static_cast<int32_t>(map.getHeight())) {
    return false;
  }
  return true;
}

[[nodiscard]] const Brushes::WallBrush *
resolveBaseWallBrush(const Domain::Item &item,
                     Brushes::BrushRegistry &registry) {
  const auto *wb = Brushes::WallBrush::resolveWallBrushForItem(item, registry);
  if (!wb || wb->getType() == Brushes::BrushType::WallDecoration) {
    return nullptr;
  }
  return wb;
}

[[nodiscard]] const Brushes::WallBrush *
findSourceWallBrushOnTile(const Domain::Tile *tile,
                          Brushes::BrushRegistry &registry) {
  if (!tile) {
    return nullptr;
  }
  const auto &items = tile->getItems();
  for (auto it = items.rbegin(); it != items.rend(); ++it) {
    if (!*it) {
      continue;
    }
    if (const auto *wb = resolveBaseWallBrush(**it, registry)) {
      return wb;
    }
  }
  return nullptr;
}

[[nodiscard]] bool
tileContainsWallOfBrush(const Domain::Tile *tile,
                        const Brushes::WallBrush &sourceBrush,
                        Brushes::BrushRegistry &registry) {
  if (!tile) {
    return false;
  }
  for (const auto &item : tile->getItems()) {
    if (!item) {
      continue;
    }
    const auto *wb = resolveBaseWallBrush(*item, registry);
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
    const Domain::ChunkedMap &map, Brushes::BrushRegistry &registry,
    const Domain::Position &startPos, const Brushes::WallBrush &targetBrush,
    size_t maxTiles) {
  WallComponentResult result;
  if (maxTiles == 0 ||
      !withinMapBounds(map, startPos.x, startPos.y, startPos.z)) {
    return result;
  }

  const Domain::Tile *startTile = map.getTile(startPos);
  const auto *sourceBrush = findSourceWallBrushOnTile(startTile, registry);
  if (!sourceBrush || sourceBrush == &targetBrush) {
    return result;
  }
  result.sourceBrush = sourceBrush;

  std::unordered_set<Domain::Position, PosHash> visited;
  visited.reserve(std::min<size_t>(maxTiles, 1024));
  std::queue<Domain::Position> queue;
  visited.insert(startPos);
  queue.push(startPos);

  while (!queue.empty()) {
    if (result.positions.size() >= maxTiles) {
      result.capped = true;
      break;
    }
    const Domain::Position pos = queue.front();
    queue.pop();
    result.positions.push_back(pos);

    for (const auto &[dx, dy] : kCardinalDirs) {
      const int64_t nx64 = static_cast<int64_t>(pos.x) + dx;
      const int64_t ny64 = static_cast<int64_t>(pos.y) + dy;
      if (nx64 < std::numeric_limits<int32_t>::min() ||
          nx64 > std::numeric_limits<int32_t>::max() ||
          ny64 < std::numeric_limits<int32_t>::min() ||
          ny64 > std::numeric_limits<int32_t>::max()) {
        continue;
      }
      const int32_t nx = static_cast<int32_t>(nx64);
      const int32_t ny = static_cast<int32_t>(ny64);
      if (!withinMapBounds(map, nx, ny, startPos.z)) {
        continue;
      }
      const Domain::Position next{nx, ny, startPos.z};
      if (visited.contains(next)) {
        continue;
      }
      if (!tileContainsWallOfBrush(map.getTile(next), *sourceBrush, registry)) {
        continue;
      }
      if (std::abs(nx64 - static_cast<int64_t>(startPos.x)) > kWallSwapRadius ||
          std::abs(ny64 - static_cast<int64_t>(startPos.y)) > kWallSwapRadius) {
        result.capped = true;
        continue;
      }
      visited.insert(next);
      queue.push(next);
    }
  }

  std::sort(result.positions.begin(), result.positions.end());
  return result;
}

WallSwapPlan planWallMaterialSwap(const Domain::ChunkedMap &map,
                                  Brushes::BrushRegistry &registry,
                                  const Domain::Position &startPos,
                                  const Brushes::WallBrush &targetBrush,
                                  uint32_t seed, bool autoBorder,
                                  size_t maxTiles) {
  WallSwapPlan plan;
  plan.targetBrush = &targetBrush;
  auto component =
      collectConnectedWallComponent(map, registry, startPos, targetBrush, maxTiles);
  if (!component.sourceBrush || component.positions.empty()) {
    return plan;
  }

  plan.sourceBrush = component.sourceBrush;
  plan.capped = component.capped;
  plan.componentPositions = component.positions;

  std::unordered_set<Domain::Position, PosHash> componentSet(
      component.positions.begin(), component.positions.end());

  // Clone a 2-tile Chebyshev halo so border rebuilds see true outer neighbors.
  std::vector<Domain::Position> clonePositions;
  clonePositions.reserve(component.positions.size() * 9);
  for (const auto &p : component.positions) {
    for (int32_t dy = -2; dy <= 2; ++dy) {
      for (int32_t dx = -2; dx <= 2; ++dx) {
        const Domain::Position hp{p.x + dx, p.y + dy, p.z};
        if (withinMapBounds(map, hp.x, hp.y, hp.z)) {
          clonePositions.push_back(hp);
        }
      }
    }
  }
  std::sort(clonePositions.begin(), clonePositions.end());
  clonePositions.erase(
      std::unique(clonePositions.begin(), clonePositions.end()),
      clonePositions.end());

  Domain::ChunkedMap scratchMap;
  for (const auto &p : clonePositions) {
    if (const auto *existing = map.getTile(p)) {
      scratchMap.setTile(p, existing->clone());
    }
  }

  const auto targetBrushId = registry.getBrushId(&targetBrush);
  const auto *sourceBrush = component.sourceBrush;

  uint32_t baseSeed = seed != 0u ? seed : Utils::kFnvOffsetBasis;
  Utils::mixSeed(baseSeed, targetBrush.getName());
  Utils::mixSeed(baseSeed, sourceBrush->getName());

  for (const auto &pos : component.positions) {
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
    for (const auto &item : tile->getItems()) {
      if (!item) {
        continue;
      }
      const auto *itemBrush = resolveBaseWallBrush(*item, registry);
      if (!itemBrush ||
          (itemBrush != sourceBrush && !sourceBrush->ownsItem(item.get()))) {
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
            Brushes::Types::updateItemVisuals(*item, registry, newId,
                                              targetBrushId);
            tileChanged = true;
          }
          ++plan.swappedDoors;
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
            Brushes::Types::updateItemVisuals(*item, registry, newId,
                                              targetBrushId);
            tileChanged = true;
          }
          ++plan.swappedWalls;
        }
      }
    }
    if (tileChanged) {
      tile->markDirty();
    }
  }

  std::vector<Domain::Position> rebuildPositions;
  rebuildPositions.reserve(component.positions.size() * 9);
  for (const auto &p : component.positions) {
    for (int32_t dy = -1; dy <= 1; ++dy) {
      for (int32_t dx = -1; dx <= 1; ++dx) {
        const Domain::Position np{p.x + dx, p.y + dy, p.z};
        if (withinMapBounds(map, np.x, np.y, np.z)) {
          rebuildPositions.push_back(np);
        }
      }
    }
  }
  std::sort(rebuildPositions.begin(), rebuildPositions.end());
  rebuildPositions.erase(
      std::unique(rebuildPositions.begin(), rebuildPositions.end()),
      rebuildPositions.end());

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
        const auto *wb = resolveBaseWallBrush(*item, registry);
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
