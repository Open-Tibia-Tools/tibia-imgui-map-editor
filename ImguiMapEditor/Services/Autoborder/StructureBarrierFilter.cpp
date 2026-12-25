#include "Services/Autoborder/StructureBarrierFilter.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/Autoborder/DualGridBorderPlanner.h"
#include "Services/ClientDataService.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <queue>
#include <utility>

namespace MapEditor::Services::Autoborder {
namespace {

constexpr std::array<std::pair<int32_t, int32_t>, 4> kCardinal4{
    {{-1, 0}, {1, 0}, {0, -1}, {0, 1}}};

[[nodiscard]] const Domain::ItemType *lookupItemType(
    const Domain::Item *item,
    const Services::ClientDataService *clientData) noexcept {
  if (!item) {
    return nullptr;
  }
  if (const auto *cached = item->getType()) {
    return cached;
  }
  return clientData ? clientData->getItemTypeByServerId(item->getServerId())
                    : nullptr;
}

[[nodiscard]] bool isBlockingProjectileGroundDef(
    const Domain::ItemType *def) noexcept {
  return def && def->isGround() && def->isBlocking() &&
         def->blocksProjectile() && !def->isMoveable();
}

} // namespace

bool isWallOrDoorBarrierTile(
    const Domain::Tile &tile, const Brushes::BrushRegistry *registry,
    const Services::ClientDataService *clientData) noexcept {
  for (const auto &itemPtr : tile.getItems()) {
    const Domain::Item *item = itemPtr.get();
    if (!item) {
      continue;
    }
    const auto sid = static_cast<uint16_t>(item->getServerId());
    if (registry) {
      for (const Brushes::IBrush *brush : registry->getRegisteredBrushesForItem(sid)) {
        if (brush && (brush->getType() == Brushes::BrushType::Wall ||
                      brush->getType() == Brushes::BrushType::Door)) {
          return true;
        }
      }
    }
    const Domain::ItemType *def = lookupItemType(item, clientData);
    if (!def) {
      continue;
    }
    if (def->isDoor()) {
      return true;
    }
    if (def->isWall() && def->alwaysOnTopOrder() == 2 &&
        !(registry && registry->isRegisteredBorderItem(sid))) {
      return true;
    }
  }
  return false;
}

bool isBlockingMountainGround(
    const Domain::Item *ground, const Brushes::BrushRegistry *registry,
    const Services::ClientDataService *clientData) noexcept {
  if (!ground) {
    return false;
  }
  if (const auto *def = lookupItemType(ground, clientData);
      isBlockingProjectileGroundDef(def)) {
    return true;
  }
  if (!registry) {
    return false;
  }
  const auto sid = static_cast<uint16_t>(ground->getServerId());
  for (const Brushes::IBrush *brush : registry->getRegisteredBrushesForItem(sid)) {
    if (brush && brush->getType() == Brushes::BrushType::Ground) {
      const auto *gb = static_cast<const Brushes::GroundBrush *>(brush);
      if (is25DCliffGroundBrush(*gb)) {
        for (const auto &[id, chance] : gb->getGroundItems()) {
          if (id == sid && chance > 0) {
            return true;
          }
        }
      }
    }
  }
  return false;
}

bool isActiveBrushMountainOrEarth(
    const Brushes::IBrush *activeBrush, const Brushes::BrushRegistry *registry,
    const Services::ClientDataService *clientData) noexcept {
  const auto *gb = Brushes::asBrush<Brushes::GroundBrush>(activeBrush);
  if (!gb) {
    return false;
  }
  if (is25DCliffGroundBrush(*gb)) {
    return true;
  }
  const Services::ClientDataService *cd =
      clientData ? clientData
                 : (registry ? registry->getClientDataService() : nullptr);
  if (!cd) {
    return false;
  }
  for (const auto &[id, chance] : gb->getGroundItems()) {
    if (chance == 0) {
      continue;
    }
    if (isBlockingProjectileGroundDef(cd->getItemTypeByServerId(id))) {
      return true;
    }
  }
  return false;
}

namespace {

bool isMountainStructureTileUnchecked(
    const Domain::Tile &tile, const Brushes::BrushRegistry *registry,
    const Services::ClientDataService *clientData) noexcept {
  if (isBlockingMountainGround(tile.getGround(), registry, clientData)) {
    return true;
  }
  for (const auto &itemPtr : tile.getItems()) {
    const Domain::Item *item = itemPtr.get();
    if (!item) {
      continue;
    }
    const auto sid = static_cast<uint16_t>(item->getServerId());
    if (registry && registry->isRegisteredBorderItem(sid)) {
      if (const auto *def = lookupItemType(item, clientData);
          def && def->isWall() && def->alwaysOnTopOrder() == 2) {
        return true;
      }
    }
  }
  return false;
}

} // namespace

bool isMountainStructureTile(
    const Domain::Tile &tile, const Brushes::IBrush *activeBrush,
    const Brushes::BrushRegistry *registry,
    const Services::ClientDataService *clientData) noexcept {
  if (isActiveBrushMountainOrEarth(activeBrush, registry, clientData)) {
    return false;
  }
  return isMountainStructureTileUnchecked(tile, registry, clientData);
}

std::vector<Domain::Position> filterProtectedPositions(
    const Domain::ChunkedMap &map, const Brushes::IBrush *activeBrush,
    const Domain::Position &anchor, std::span<const Domain::Position> candidates,
    const Brushes::DrawContext &ctx, bool protectWalls, bool protectMountains) {
  if (candidates.empty() || (!protectWalls && !protectMountains)) {
    return std::vector<Domain::Position>(candidates.begin(), candidates.end());
  }

  const auto *registry = ctx.brushRegistry;
  const Services::ClientDataService *clientData =
      ctx.clientData ? ctx.clientData
                     : (registry ? registry->getClientDataService() : nullptr);
  const bool checkMountains =
      protectMountains &&
      !isActiveBrushMountainOrEarth(activeBrush, registry, clientData);

  std::vector<uint8_t> reachable;
  int32_t minX = anchor.x;
  int32_t maxX = anchor.x;
  int32_t minY = anchor.y;
  int32_t maxY = anchor.y;
  size_t gw = 0;
  size_t gh = 0;
  const int16_t z = anchor.z;

  if (protectWalls) {
    if (const Domain::Tile *anchorTile = map.getTile(anchor);
        anchorTile && isWallOrDoorBarrierTile(*anchorTile, registry, clientData)) {
      return {};
    }
    for (const auto &p : candidates) {
      if (p.z != z) {
        continue;
      }
      minX = std::min(minX, p.x);
      maxX = std::max(maxX, p.x);
      minY = std::min(minY, p.y);
      maxY = std::max(maxY, p.y);
    }
    const int64_t spanX =
        static_cast<int64_t>(maxX) - static_cast<int64_t>(minX) + 1;
    const int64_t spanY =
        static_cast<int64_t>(maxY) - static_cast<int64_t>(minY) + 1;
    constexpr int64_t kMaxBfsCells = 513 * 513; // covers GroundFloodFill max radius 256
    if (spanX > 0 && spanY > 0 && spanX <= std::numeric_limits<int64_t>::max() / spanY &&
        spanX * spanY <= kMaxBfsCells) {
      gw = static_cast<size_t>(spanX);
      gh = static_cast<size_t>(spanY);
      reachable.assign(gw * gh, 0u);
      auto toIdx = [&](int32_t x, int32_t y) noexcept -> size_t {
        return static_cast<size_t>(static_cast<int64_t>(y) - minY) * gw +
               static_cast<size_t>(static_cast<int64_t>(x) - minX);
      };
      std::queue<std::pair<int32_t, int32_t>> q;
      reachable[toIdx(anchor.x, anchor.y)] = 1u;
      q.emplace(anchor.x, anchor.y);
      while (!q.empty()) {
        const auto [cx, cy] = q.front();
        q.pop();
        for (const auto &[dx, dy] : kCardinal4) {
          const int64_t nx64 = static_cast<int64_t>(cx) + dx;
          const int64_t ny64 = static_cast<int64_t>(cy) + dy;
          if (nx64 < minX || nx64 > maxX || ny64 < minY || ny64 > maxY) {
            continue;
          }
          const int32_t nx = static_cast<int32_t>(nx64);
          const int32_t ny = static_cast<int32_t>(ny64);
          const size_t idx = toIdx(nx, ny);
          if (reachable[idx] != 0u) {
            continue;
          }
          const Domain::Tile *nt = map.getTile({nx, ny, z});
          if (nt && isWallOrDoorBarrierTile(*nt, registry, clientData)) {
            reachable[idx] = 2u; // barrier
            continue;
          }
          reachable[idx] = 1u;
          q.emplace(nx, ny);
        }
      }
    }
  }

  std::vector<Domain::Position> result;
  result.reserve(candidates.size());
  for (const auto &p : candidates) {
    if (protectWalls) {
      if (p.z == z && !reachable.empty()) {
        if (p.x < minX || p.x > maxX || p.y < minY || p.y > maxY) {
          continue;
        }
        const size_t idx =
            static_cast<size_t>(static_cast<int64_t>(p.y) - minY) * gw +
            static_cast<size_t>(static_cast<int64_t>(p.x) - minX);
        if (reachable[idx] != 1u) {
          continue;
        }
      } else if (const Domain::Tile *t = map.getTile(p);
                 t && isWallOrDoorBarrierTile(*t, registry, clientData)) {
        continue;
      }
    }
    if (checkMountains) {
      if (const Domain::Tile *t = map.getTile(p);
          t && isMountainStructureTileUnchecked(*t, registry, clientData)) {
        continue;
      }
    }
    result.push_back(p);
  }
  return result;
}

std::vector<Domain::Position> filterProtectedAffectedPositions(
    const Domain::ChunkedMap &map, const Brushes::IBrush *activeBrush,
    const Domain::Position &anchor, std::span<const Domain::Position> affected,
    const Brushes::DrawContext &ctx, bool protectWalls, bool protectMountains) {
  return filterProtectedPositions(map, activeBrush, anchor, affected, ctx,
                                  protectWalls, protectMountains);
}

} // namespace MapEditor::Services::Autoborder
