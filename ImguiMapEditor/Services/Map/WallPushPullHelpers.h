#pragma once

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Domain/TilePrunePolicy.h"
#include "Services/ClientDataService.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <random>
#include <vector>

namespace MapEditor::Services::Map::Detail {

constexpr int32_t kMaxSegmentHalfLen = 128;
constexpr int32_t kMaxPushPullDelta = 64;

[[nodiscard]] inline bool withinMapBounds(const Domain::ChunkedMap &map,
                                          int32_t x, int32_t y,
                                          int16_t z) noexcept {
  if (z < Domain::ChunkedMap::FLOOR_MIN || z > Domain::ChunkedMap::FLOOR_MAX ||
      x < 0 || y < 0) {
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

[[nodiscard]] inline const Brushes::WallBrush *
resolveBaseWallBrush(const Domain::Item &item,
                     const Brushes::BrushRegistry &reg) {
  const auto *wb = Brushes::WallBrush::resolveWallBrushForItem(item, reg);
  return (wb && wb->getType() != Brushes::BrushType::WallDecoration) ? wb
                                                                     : nullptr;
}

[[nodiscard]] inline bool anyBaseWallAt(const Domain::ChunkedMap &map,
                                        const Brushes::BrushRegistry &reg,
                                        const Domain::Position &pos) {
  const auto *tile = map.getTile(pos);
  if (!tile) return false;
  const auto &items = tile->getItems();
  for (auto it = items.rbegin(); it != items.rend(); ++it) {
    if (*it && resolveBaseWallBrush(**it, reg) != nullptr) {
      return true;
    }
  }
  return false;
}

[[nodiscard]] inline bool wallsConnect(const Brushes::WallBrush *a,
                                       const Brushes::WallBrush *b) {
  return a && b && (a == b || a->connectsTo(b) || b->connectsTo(a));
}

[[nodiscard]] inline const Brushes::WallBrush *
connectingWallAt(const Domain::ChunkedMap &map,
                 const Brushes::BrushRegistry &reg,
                 const Domain::Position &pos, const Brushes::WallBrush &ref) {
  const auto *tile = map.getTile(pos);
  if (!tile) return nullptr;
  const auto &items = tile->getItems();
  for (auto it = items.rbegin(); it != items.rend(); ++it) {
    if (*it) {
      if (const auto *wb = resolveBaseWallBrush(**it, reg);
          wallsConnect(&ref, wb)) {
        return wb;
      }
    }
  }
  return nullptr;
}

[[nodiscard]] inline bool isHangableItem(const Domain::Item &item,
                                         const Brushes::BrushRegistry &reg) {
  const Domain::ItemType *type = item.getType();
  if (!type) {
    if (const auto *cds = reg.getClientDataService()) {
      type = cds->getItemTypeByServerId(item.getServerId());
    }
  }
  return type && type->isHangable();
}

struct WallGroup {
  std::unique_ptr<Domain::Item> base;
  std::vector<std::unique_ptr<Domain::Item>> decos;
};

struct ExtractedItems {
  std::vector<WallGroup> groups;
  std::vector<std::unique_ptr<Domain::Item>> hangables;
};

inline ExtractedItems extractWallItems(Domain::Tile &tile,
                                       const Brushes::WallBrush &refBrush,
                                       Brushes::BrushRegistry &registry,
                                       bool extractHangables) {
  ExtractedItems out;
  std::vector<std::unique_ptr<Domain::Item>> keep;
  const size_t count = tile.getItemCount();
  keep.reserve(count);

  bool lastWasMovedWall = false;
  for (size_t i = 0; i < count; ++i) {
    auto item = tile.removeItem(0);
    if (!item) continue;
    const auto *wb =
        Brushes::WallBrush::resolveWallBrushForItem(*item, registry);
    if (wb && wb->getType() != Brushes::BrushType::WallDecoration &&
        wallsConnect(&refBrush, wb)) {
      WallGroup g;
      g.base = std::move(item);
      out.groups.push_back(std::move(g));
      lastWasMovedWall = true;
    } else if (lastWasMovedWall && wb &&
               wb->getType() == Brushes::BrushType::WallDecoration) {
      out.groups.back().decos.push_back(std::move(item));
    } else {
      lastWasMovedWall = false;
      if (extractHangables && isHangableItem(*item, registry)) {
        out.hangables.push_back(std::move(item));
      } else {
        keep.push_back(std::move(item));
      }
    }
  }
  for (auto &item : keep) tile.addItemDirect(std::move(item));
  return out;
}

inline void insertMovedWallItems(Domain::Tile &dest, ExtractedItems &moved,
                                 const Brushes::WallBrush &refBrush,
                                 Brushes::BrushRegistry &registry) {
  // Always strip existing connecting walls/decos first so parallel collisions
  // never double-stack.
  (void)extractWallItems(dest, refBrush, registry, false);
  for (auto &group : moved.groups) {
    const Domain::Item *basePtr = group.base.get();
    dest.addItem(std::move(group.base));
    size_t insertIdx = dest.getItemCount();
    const auto &items = dest.getItems();
    for (size_t i = 0; i < items.size(); ++i) {
      if (items[i].get() == basePtr) {
        insertIdx = i + 1;
        break;
      }
    }
    for (auto &deco : group.decos) {
      dest.insertItem(insertIdx++, std::move(deco));
    }
  }
  for (auto &hang : moved.hangables) dest.addItem(std::move(hang));
  dest.markDirty();
}

inline void appendUniquePos(std::vector<Domain::Position> &vec,
                            const Domain::Position &pos) {
  if (std::find(vec.begin(), vec.end(), pos) == vec.end()) vec.push_back(pos);
}

inline void dedupSort(std::vector<Domain::Position> &vec) {
  std::sort(vec.begin(), vec.end());
  vec.erase(std::unique(vec.begin(), vec.end()), vec.end());
}

inline void placeSideWallIfMissing(Domain::ChunkedMap &scratchMap,
                                   Brushes::BrushRegistry &registry,
                                   const Domain::Position &sp,
                                   const Brushes::WallBrush & /*grabBrush*/,
                                   const Brushes::WallBrush &flankBrush,
                                   std::mt19937 &rng,
                                   std::vector<Domain::Position> &placed) {
  if (anyBaseWallAt(scratchMap, registry, sp)) return;
  auto *tile = scratchMap.getOrCreateTile(sp);
  if (!tile) return;
  Brushes::DrawContext ctx;
  ctx.brushRegistry = &registry;
  ctx.ownerBrushId = registry.getBrushId(&flankBrush);
  ctx.isDragging = true;
  ctx.rng = &rng;
  if (flankBrush.placeWallTile(*tile, ctx).changed) appendUniquePos(placed, sp);
}

inline void removeWallAt(const Domain::ChunkedMap &metaMap,
                         Domain::ChunkedMap &scratchMap,
                         Brushes::BrushRegistry &registry,
                         const Domain::Position &sp,
                         const Brushes::WallBrush &grabBrush,
                         std::vector<Domain::Position> &removed) {
  if (auto *st = scratchMap.getTile(sp)) {
    (void)extractWallItems(*st, grabBrush, registry, true);
    appendUniquePos(removed, sp);
    if (Domain::canPruneEmptyTile(metaMap, *st)) scratchMap.removeTile(sp);
  }
}

struct AxisStepResult {
  int32_t delta = 0;
  bool clamped = false;
};

inline AxisStepResult executeAxisRubberStep(
    const Domain::ChunkedMap &metaMap, const Domain::ChunkedMap &refMap,
    Domain::ChunkedMap &scratchMap, Brushes::BrushRegistry &registry,
    const Brushes::WallBrush &grabBrush, bool horiz, int16_t z, int32_t v0,
    int32_t requestedDelta, int32_t wallMin, int32_t wallMax, int32_t iMin,
    int32_t iMax, bool hasInner, std::mt19937 &rng,
    std::vector<Domain::Position> &touched,
    std::vector<Domain::Position> &placed,
    std::vector<Domain::Position> &removed) {
  auto toPos = [horiz, z](int32_t u, int32_t v) noexcept {
    return horiz ? Domain::Position{u, v, z} : Domain::Position{v, u, z};
  };
  const int32_t wallLen = wallMax - wallMin + 1;
  const int32_t uLeft = hasInner ? (iMin - 1) : wallMin;
  const int32_t uRight = hasInner ? (iMax + 1) : wallMax;

  int32_t delta =
      std::clamp(requestedDelta, -kMaxPushPullDelta, kMaxPushPullDelta);
  bool clamped = (delta != requestedDelta);
  const int32_t vExtent = horiz ? static_cast<int32_t>(refMap.getHeight())
                                : static_cast<int32_t>(refMap.getWidth());
  if (v0 + delta < 0) {
    delta = -v0;
    clamped = true;
  }
  if (vExtent > 0 && v0 + delta >= vExtent) {
    delta = (vExtent - 1) - v0;
    clamped = true;
  }

  if (delta != 0) {
    const int32_t dir = (delta > 0) ? 1 : -1;
    const int32_t maxSteps = std::abs(delta);
    const bool retractLeft =
        (wallLen == 2) &&
        connectingWallAt(refMap, registry, toPos(uLeft, v0 + dir), grabBrush) &&
        !connectingWallAt(refMap, registry, toPos(uLeft, v0 - dir), grabBrush) &&
        !connectingWallAt(refMap, registry, toPos(uLeft - 1, v0), grabBrush);
    const bool retractRight =
        (wallLen == 2) &&
        connectingWallAt(refMap, registry, toPos(uRight, v0 + dir), grabBrush) &&
        !connectingWallAt(refMap, registry, toPos(uRight, v0 - dir), grabBrush) &&
        !connectingWallAt(refMap, registry, toPos(uRight + 1, v0), grabBrush);
    int32_t safeSteps = 0;
    for (int32_t step = 1; step <= maxSteps; ++step) {
      const int32_t v = v0 + step * dir;
      bool blocked = false;
      if (hasInner) {
        for (int32_t u = iMin; u <= iMax; ++u) {
          if (anyBaseWallAt(refMap, registry, toPos(u, v))) {
            blocked = true;
            break;
          }
        }
        if (!blocked) {
          const Domain::Position pL = toPos(uLeft, v);
          const Domain::Position pR = toPos(uRight, v);
          if ((!connectingWallAt(refMap, registry, pL, grabBrush) &&
               anyBaseWallAt(refMap, registry, pL)) ||
              (!connectingWallAt(refMap, registry, pR, grabBrush) &&
               anyBaseWallAt(refMap, registry, pR))) {
            blocked = true;
          }
        }
      } else if (wallLen == 2) {
        if (retractLeft && retractRight) {
          const bool connL =
              connectingWallAt(refMap, registry, toPos(uLeft, v), grabBrush) != nullptr;
          const bool connR =
              connectingWallAt(refMap, registry, toPos(uRight, v), grabBrush) != nullptr;
          blocked = !connL || !connR ||
                    !connectingWallAt(refMap, registry, toPos(uLeft, v + dir), grabBrush) ||
                    !connectingWallAt(refMap, registry, toPos(uRight, v + dir), grabBrush);
        } else {
          const bool blockL = retractLeft
              ? (!connectingWallAt(refMap, registry, toPos(uLeft, v), grabBrush) ||
                 !connectingWallAt(refMap, registry, toPos(uLeft, v + dir), grabBrush))
              : anyBaseWallAt(refMap, registry, toPos(uLeft, v));
          const bool blockR = retractRight
              ? (!connectingWallAt(refMap, registry, toPos(uRight, v), grabBrush) ||
                 !connectingWallAt(refMap, registry, toPos(uRight, v + dir), grabBrush))
              : anyBaseWallAt(refMap, registry, toPos(uRight, v));
          blocked = blockL || blockR;
        }
      } else if (anyBaseWallAt(refMap, registry, toPos(uLeft, v))) {
        blocked = true;
      }
      if (blocked) {
        clamped = true;
        break;
      }
      safeSteps = step;
    }
    delta = dir * safeSteps;
  }

  if (delta == 0) return {0, clamped};
  const int32_t dir = (delta > 0) ? 1 : -1;
  const int32_t v1 = v0 + delta;

  if (hasInner) {
    const size_t innerCount = static_cast<size_t>(iMax - iMin + 1);
    std::vector<ExtractedItems> moved(innerCount);
    for (size_t i = 0; i < innerCount; ++i) {
      const Domain::Position op = toPos(iMin + static_cast<int32_t>(i), v0);
      touched.push_back(op);
      if (auto *ot = scratchMap.getTile(op)) {
        moved[i] = extractWallItems(*ot, grabBrush, registry, true);
        appendUniquePos(removed, op);
        if (Domain::canPruneEmptyTile(metaMap, *ot)) {
          scratchMap.removeTile(op);
        }
      }
    }
    for (size_t i = 0; i < innerCount; ++i) {
      const Domain::Position dp = toPos(iMin + static_cast<int32_t>(i), v1);
      touched.push_back(dp);
      if (auto *dest = scratchMap.getOrCreateTile(dp)) {
        insertMovedWallItems(*dest, moved[i], grabBrush, registry);
        appendUniquePos(placed, dp);
      }
    }
  }

  std::vector<int32_t> flanks{uLeft};
  if (uRight != uLeft) flanks.push_back(uRight);
  for (const int32_t uF : flanks) {
    const int32_t outDir = (uF == uLeft) ? -1 : 1;
    const bool hasOutsideWallAtV0 =
        (wallLen >= 2) &&
        connectingWallAt(refMap, registry, toPos(uF + outDir, v0), grabBrush) !=
            nullptr;
    const auto *leadingBrush =
        connectingWallAt(refMap, registry, toPos(uF, v0 + dir), grabBrush);
    const auto *trailingBrush =
        connectingWallAt(refMap, registry, toPos(uF, v0 - dir), grabBrush);
    const auto *flankBrush =
        trailingBrush ? trailingBrush : (leadingBrush ? leadingBrush : &grabBrush);

    if (leadingBrush && !trailingBrush && !hasOutsideWallAtV0) {
      bool foundCross = false;
      int32_t vCross = v0;
      for (int32_t v = v0 + dir; v != v1 + dir; v += dir) {
        if (wallLen >= 2 && connectingWallAt(refMap, registry,
                                             toPos(uF + outDir, v), grabBrush)) {
          foundCross = true;
          vCross = v;
          break;
        }
      }
      bool pastCross = false;
      for (int32_t v = v0; v != v1 + dir; v += dir) {
        const Domain::Position sp = toPos(uF, v);
        touched.push_back(sp);
        if (v == v1) {
          placeSideWallIfMissing(scratchMap, registry, sp, grabBrush,
                                 *flankBrush, rng, placed);
        } else if (foundCross && v == vCross) {
          pastCross = true;
        } else if (!pastCross) {
          removeWallAt(metaMap, scratchMap, registry, sp, grabBrush, removed);
        } else {
          placeSideWallIfMissing(scratchMap, registry, sp, grabBrush,
                                 *flankBrush, rng, placed);
        }
      }
    } else {
      touched.push_back(toPos(uF, v0));
      for (int32_t v = v0 + dir; v != v1 + dir; v += dir) {
        const Domain::Position sp = toPos(uF, v);
        touched.push_back(sp);
        placeSideWallIfMissing(scratchMap, registry, sp, grabBrush, *flankBrush,
                               rng, placed);
      }
    }
  }

  return {delta, clamped};
}

inline void clampIsolatedPoleRect(const Domain::ChunkedMap &map,
                                  const Brushes::BrushRegistry &registry,
                                  const Brushes::WallBrush &grabBrush,
                                  const Domain::Position &origin,
                                  int32_t &dx, int32_t &dy, bool &clamped) {
  auto isForeignWall = [&](int32_t x, int32_t y) {
    const Domain::Position p{x, y, origin.z};
    return p != origin && !connectingWallAt(map, registry, p, grabBrush) &&
           anyBaseWallAt(map, registry, p);
  };
  if (dx != 0) {
    const int32_t dirX = (dx > 0) ? 1 : -1;
    int32_t safeX = 0;
    for (int32_t s = 1; s <= std::abs(dx); ++s) {
      if (isForeignWall(origin.x + s * dirX, origin.y)) { clamped = true; break; }
      safeX = s;
    }
    dx = dirX * safeX;
  }
  if (dy != 0) {
    const int32_t dirY = (dy > 0) ? 1 : -1;
    const int32_t x0 = std::min(origin.x, origin.x + dx);
    const int32_t x1 = std::max(origin.x, origin.x + dx);
    int32_t safeY = 0;
    for (int32_t s = 1; s <= std::abs(dy); ++s) {
      const int32_t y = origin.y + s * dirY;
      bool blocked = false;
      for (int32_t x = x0; x <= x1; ++x) {
        if (isForeignWall(x, y)) { blocked = true; break; }
      }
      if (blocked) { clamped = true; break; }
      safeY = s;
    }
    dy = dirY * safeY;
  }
  if (dx != 0 && dy != 0) {
    const int32_t dirX = (dx > 0) ? 1 : -1;
    const int32_t y0 = std::min(origin.y, origin.y + dy);
    const int32_t y1 = std::max(origin.y, origin.y + dy);
    int32_t safeX = 0;
    for (int32_t s = 1; s <= std::abs(dx); ++s) {
      const int32_t x = origin.x + s * dirX;
      bool blocked = false;
      for (int32_t y = y0; y <= y1; ++y) {
        if (isForeignWall(x, y)) { blocked = true; break; }
      }
      if (blocked) { clamped = true; break; }
      safeX = s;
    }
    dx = dirX * safeX;
  }
}

} // namespace MapEditor::Services::Map::Detail
