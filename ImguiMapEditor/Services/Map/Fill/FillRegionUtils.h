#pragma once

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/TfsZoneStore.h"
#include "Services/ClientDataService.h"
#include "Utils/HashUtils.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <queue>
#include <span>
#include <unordered_set>
#include <vector>

namespace MapEditor::Services::Map::Fill {

struct FillPosHash {
  size_t operator()(const Domain::Position &p) const noexcept {
    uint32_t h = Utils::kFnvOffsetBasis;
    Utils::mixSeed(h, static_cast<uint32_t>(p.x));
    Utils::mixSeed(h, static_cast<uint32_t>(p.y));
    Utils::mixSeed(h, static_cast<uint32_t>(p.z));
    return static_cast<size_t>(h);
  }
};

inline constexpr int32_t kDefaultMaxFloodRadius = 512;

inline constexpr std::array<std::pair<int32_t, int32_t>, 4> kFillCardinalDirs{{
    {0, -1},
    {-1, 0},
    {1, 0},
    {0, 1},
}};

inline constexpr std::array<std::pair<int32_t, int32_t>, 4> kFillDiagonalDirs{{
    {-1, -1},
    {1, -1},
    {-1, 1},
    {1, 1},
}};

[[nodiscard]] inline bool fitsI32(int64_t v) noexcept {
  return v >= std::numeric_limits<int32_t>::min() &&
         v <= std::numeric_limits<int32_t>::max();
}

[[nodiscard]] inline bool withinMapBounds(const Domain::ChunkedMap &map,
                                          int32_t x, int32_t y,
                                          int16_t z) noexcept {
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

[[nodiscard]] inline Domain::ViewportTileBounds
clampViewportBounds(const Domain::ChunkedMap &map,
                    const Domain::ViewportTileBounds &raw) noexcept {
  if (raw.min_x == 0 && raw.max_x == -1 && raw.min_y == 0 && raw.max_y == -1) {
    return raw;
  }
  Domain::ViewportTileBounds b{
      std::min(raw.min_x, raw.max_x), std::min(raw.min_y, raw.max_y),
      std::max(raw.min_x, raw.max_x), std::max(raw.min_y, raw.max_y)};
  const int32_t maxMapX =
      map.getWidth() > 0 ? static_cast<int32_t>(map.getWidth()) - 1 : -1;
  const int32_t maxMapY =
      map.getHeight() > 0 ? static_cast<int32_t>(map.getHeight()) - 1 : -1;
  if (b.max_x < 0 || b.max_y < 0 || (maxMapX >= 0 && b.min_x > maxMapX) ||
      (maxMapY >= 0 && b.min_y > maxMapY)) {
    return Domain::ViewportTileBounds{0, 0, -1, -1};
  }
  b.min_x =
      maxMapX >= 0 ? std::clamp(b.min_x, 0, maxMapX) : std::max(b.min_x, 0);
  b.max_x =
      maxMapX >= 0 ? std::clamp(b.max_x, 0, maxMapX) : std::max(b.max_x, 0);
  b.min_y =
      maxMapY >= 0 ? std::clamp(b.min_y, 0, maxMapY) : std::max(b.min_y, 0);
  b.max_y =
      maxMapY >= 0 ? std::clamp(b.max_y, 0, maxMapY) : std::max(b.max_y, 0);
  return b;
}

[[nodiscard]] inline bool zoneHasId(const Domain::IZoneStore *store,
                                    const Domain::Position &pos, uint16_t zid) {
  if (!store) {
    return false;
  }
  if (const auto *tfs = dynamic_cast<const Domain::TfsZoneStore *>(store)) {
    return tfs->hasZoneId(pos, zid);
  }
  if (const auto *canary =
          dynamic_cast<const Domain::CanaryZoneStore *>(store)) {
    return canary->hasZoneId(pos, zid);
  }
  return false;
}

[[nodiscard]] inline bool zoneNeedsChange(const Domain::IZoneStore *store,
                                          const Domain::Position &pos,
                                          uint16_t zid, bool eraseMode) {
  if (!store) {
    return false;
  }
  if (eraseMode || zid == 0) {
    return zid == 0 ? store->hasDataAt(pos) : zoneHasId(store, pos, zid);
  }
  return !zoneHasId(store, pos, zid);
}

[[nodiscard]] inline const Domain::ItemType *
resolveFillItemType(const Domain::Item &item,
                    const ClientDataService *clientData) noexcept {
  if (const auto *type = item.getType()) {
    return type;
  }
  return clientData ? clientData->getItemTypeByServerId(item.getServerId())
                    : nullptr;
}

[[nodiscard]] inline const ::MapEditor::Brushes::WallBrush *
resolveBaseWallBrush(const Domain::Item &item,
                     const ::MapEditor::Brushes::BrushRegistry &registry) {
  const auto *wb =
      ::MapEditor::Brushes::WallBrush::resolveWallBrushForItem(item, registry);
  if (wb && wb->getType() != ::MapEditor::Brushes::BrushType::WallDecoration) {
    return wb;
  }
  for (const auto *b : registry.getRegisteredBrushesForItem(
           static_cast<uint16_t>(item.getServerId()))) {
    if (b && b->getType() == ::MapEditor::Brushes::BrushType::Wall) {
      if (const auto *cand =
              dynamic_cast<const ::MapEditor::Brushes::WallBrush *>(b)) {
        return cand;
      }
    }
  }
  return nullptr;
}

[[nodiscard]] inline bool
isBaseWallItem(const Domain::Item &item,
               const ::MapEditor::Brushes::BrushRegistry *registry) {
  return registry != nullptr && resolveBaseWallBrush(item, *registry) != nullptr;
}

[[nodiscard]] inline bool
isWallOrDoorTile(const Domain::Tile &tile,
                 const ::MapEditor::Brushes::BrushRegistry *registry,
                 const ClientDataService *clientData) {
  for (const auto &item : tile.getItems()) {
    if (!item) {
      continue;
    }
    if (const auto *type = resolveFillItemType(*item, clientData);
        type && (type->isWall() || type->isDoor() ||
                 type->group == Domain::ItemGroup::Door)) {
      return true;
    }
    if (!registry) {
      continue;
    }
    if (isBaseWallItem(*item, registry)) {
      return true;
    }
    for (const auto *b : registry->getRegisteredBrushesForItem(
             static_cast<uint16_t>(item->getServerId()))) {
      if (b && b->getType() == ::MapEditor::Brushes::BrushType::Door) {
        return true;
      }
    }
  }
  return false;
}

[[nodiscard]] inline bool
tileHasBaseWall(const Domain::Tile &tile,
                const ::MapEditor::Brushes::BrushRegistry *registry) {
  for (const auto &item : tile.getItems()) {
    if (item && isBaseWallItem(*item, registry)) {
      return true;
    }
  }
  return false;
}

[[nodiscard]] inline std::vector<Domain::Position>
gatherChebyshevHalo(const Domain::ChunkedMap &map,
                    std::span<const Domain::Position> positions,
                    int32_t radius) {
  std::vector<Domain::Position> out;
  const size_t factor =
      static_cast<size_t>((2 * radius + 1) * (2 * radius + 1));
  out.reserve(positions.size() * std::min<size_t>(factor, 9));
  for (const auto &p : positions) {
    for (int32_t dy = -radius; dy <= radius; ++dy) {
      const int64_t ny64 = static_cast<int64_t>(p.y) + dy;
      if (!fitsI32(ny64)) {
        continue;
      }
      for (int32_t dx = -radius; dx <= radius; ++dx) {
        const int64_t nx64 = static_cast<int64_t>(p.x) + dx;
        if (!fitsI32(nx64)) {
          continue;
        }
        const int32_t nx = static_cast<int32_t>(nx64);
        const int32_t ny = static_cast<int32_t>(ny64);
        if (withinMapBounds(map, nx, ny, p.z)) {
          out.push_back({nx, ny, p.z});
        }
      }
    }
  }
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}

template <typename Pred>
[[nodiscard]] inline std::vector<Domain::Position>
collectBoundedCardinalRegion(const Domain::ChunkedMap &map,
                             const Domain::Position &startPos, size_t maxTiles,
                             int32_t maxRadius, Pred &&matches,
                             bool *outCapped = nullptr) {
  if (outCapped) {
    *outCapped = false;
  }
  if (maxTiles == 0 ||
      !withinMapBounds(map, startPos.x, startPos.y, startPos.z)) {
    return {};
  }
  if (!matches(map.getTile(startPos))) {
    return {};
  }

  std::vector<Domain::Position> result;
  result.reserve(std::min<size_t>(maxTiles, 512));
  std::unordered_set<Domain::Position, FillPosHash> visited;
  visited.reserve(std::min<size_t>(maxTiles, 512));
  std::queue<Domain::Position> queue;

  visited.insert(startPos);
  queue.push(startPos);

  while (!queue.empty()) {
    if (result.size() >= maxTiles) {
      if (outCapped) {
        *outCapped = true;
      }
      break;
    }
    const Domain::Position pos = queue.front();
    queue.pop();
    result.push_back(pos);

    for (const auto &[dx, dy] : kFillCardinalDirs) {
      const int64_t nx64 = static_cast<int64_t>(pos.x) + dx;
      const int64_t ny64 = static_cast<int64_t>(pos.y) + dy;
      if (!fitsI32(nx64) || !fitsI32(ny64)) {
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
      if (!matches(map.getTile(next))) {
        continue;
      }
      if (std::abs(nx64 - static_cast<int64_t>(startPos.x)) > maxRadius ||
          std::abs(ny64 - static_cast<int64_t>(startPos.y)) > maxRadius) {
        if (outCapped) {
          *outCapped = true;
        }
        continue;
      }
      visited.insert(next);
      queue.push(next);
    }
  }

  std::sort(result.begin(), result.end());
  return result;
}

[[nodiscard]] inline std::vector<Domain::Position>
collectRoomFloorRegion(const Domain::ChunkedMap &map,
                       const ::MapEditor::Brushes::BrushRegistry *registry,
                       const ClientDataService *clientData,
                       const Domain::Position &startPos, size_t maxTiles,
                       int32_t maxRadius, bool matchSameGround,
                       bool *outCapped = nullptr) {
  if (outCapped) {
    *outCapped = false;
  }
  if (maxTiles == 0 ||
      !withinMapBounds(map, startPos.x, startPos.y, startPos.z)) {
    return {};
  }
  const Domain::Tile *startTile = map.getTile(startPos);
  if (!startTile || !startTile->hasGround() ||
      isWallOrDoorTile(*startTile, registry, clientData)) {
    return {};
  }

  const ::MapEditor::Brushes::GroundBrush *startGroundBrush =
      (matchSameGround && registry)
          ? ::MapEditor::Brushes::GroundBrush::resolveGroundBrush(*registry,
                                                                  *startTile)
          : nullptr;
  const uint16_t startRawGroundId =
      (matchSameGround && !startGroundBrush)
          ? static_cast<uint16_t>(startTile->getGround()->getServerId())
          : uint16_t{0};

  auto matchesTile = [&](const Domain::Tile *t) -> bool {
    if (!t || !t->hasGround() ||
        isWallOrDoorTile(*t, registry, clientData)) {
      return false;
    }
    if (!matchSameGround) {
      return true;
    }
    if (startGroundBrush && registry) {
      return ::MapEditor::Brushes::GroundBrush::resolveGroundBrush(*registry,
                                                                   *t) ==
             startGroundBrush;
    }
    if (registry &&
        ::MapEditor::Brushes::GroundBrush::resolveGroundBrush(*registry, *t) !=
            nullptr) {
      return false;
    }
    return static_cast<uint16_t>(t->getGround()->getServerId()) ==
           startRawGroundId;
  };

  return collectBoundedCardinalRegion(map, startPos, maxTiles, maxRadius,
                                      matchesTile, outCapped);
}

[[nodiscard]] inline std::vector<Domain::Position>
collectConnectedWallTiles(const Domain::ChunkedMap &map,
                          const ::MapEditor::Brushes::BrushRegistry *registry,
                          const Domain::Position &startPos, size_t maxTiles,
                          int32_t maxRadius, bool *outCapped = nullptr) {
  if (!registry) {
    if (outCapped) {
      *outCapped = false;
    }
    return {};
  }
  return collectBoundedCardinalRegion(
      map, startPos, maxTiles, maxRadius,
      [registry](const Domain::Tile *t) {
        return t != nullptr && tileHasBaseWall(*t, registry);
      },
      outCapped);
}

[[nodiscard]] inline std::vector<Domain::Position>
normalizeSelectionMask(std::span<const Domain::Position> rawMask) {
  std::vector<Domain::Position> mask(rawMask.begin(), rawMask.end());
  std::sort(mask.begin(), mask.end());
  mask.erase(std::unique(mask.begin(), mask.end()), mask.end());
  return mask;
}

[[nodiscard]] inline bool
isCursorInsideSelectionMask(const Domain::Position &cursor,
                            std::span<const Domain::Position> sortedMask) {
  if (sortedMask.empty()) {
    return false;
  }
  if (std::binary_search(sortedMask.begin(), sortedMask.end(), cursor)) {
    return true;
  }
  bool anyOnCursorFloor = false;
  bool matchesXYOtherFloor = false;
  for (const auto &p : sortedMask) {
    if (p.z == cursor.z) {
      anyOnCursorFloor = true;
      break;
    }
    if (p.x == cursor.x && p.y == cursor.y) {
      matchesXYOtherFloor = true;
    }
  }
  return !anyOnCursorFloor && matchesXYOtherFloor;
}

} // namespace MapEditor::Services::Map::Fill
