#include "WallPushPull.h"
#include "WallPushPullHelpers.h"

#include "Domain/History/HistoryManager.h"
#include "Utils/HashUtils.h"
#include <algorithm>
#include <cmath>
#include <random>
#include <vector>

namespace MapEditor::Services::Map {

namespace {

using namespace Detail;

struct WallNeighbors {
  bool w = false;
  bool e = false;
  bool n = false;
  bool s = false;
};

struct WallPushPlanContext {
  const Domain::ChunkedMap &map;
  Brushes::BrushRegistry &registry;
  const Brushes::WallBrush &grabBrush;
  Domain::Position origin;
  Domain::Position cursor;
  int32_t rawDx = 0;
  int32_t rawDy = 0;
  WallPushAxis lockedAxis = WallPushAxis::None;
  bool autoBorder = true;
  int32_t spanSizeX = 1;
  int32_t spanSizeY = 1;
  WallNeighbors neighbors;
  std::mt19937 &rng;
};

struct StraightBaySpan {
  int32_t iMin = 0;
  int32_t iMax = 0;
  int32_t effectiveDu = 0;
};

[[nodiscard]] Domain::Position toAxisPos(bool horiz, int16_t z, int32_t u,
                                         int32_t v) noexcept {
  return horiz ? Domain::Position{u, v, z} : Domain::Position{v, u, z};
}

void cloneHalo(const Domain::ChunkedMap &src, Domain::ChunkedMap &dst,
               int32_t minX, int32_t minY, int32_t maxX, int32_t maxY,
               int16_t z, std::vector<Domain::Position> &clonedList) {
  for (int32_t y = minY - 2; y <= maxY + 2; ++y) {
    for (int32_t x = minX - 2; x <= maxX + 2; ++x) {
      if (!withinMapBounds(src, x, y, z)) continue;
      const Domain::Position p{x, y, z};
      clonedList.push_back(p);
      if (const auto *existing = src.getTile(p)) dst.setTile(p, existing->clone());
    }
  }
  dedupSort(clonedList);
}

int32_t clampToAxisExtent(int32_t originCoord, int32_t rawDelta,
                          uint32_t mapExtent, bool &clamped) {
  int32_t d = std::clamp(rawDelta, -kMaxPushPullDelta, kMaxPushPullDelta);
  if (d != rawDelta) clamped = true;
  if (originCoord + d < 0) {
    d = -originCoord;
    clamped = true;
  }
  if (mapExtent > 0 && originCoord + d >= static_cast<int32_t>(mapExtent)) {
    d = static_cast<int32_t>(mapExtent - 1) - originCoord;
    clamped = true;
  }
  return d;
}

[[nodiscard]] int32_t walkWallSegmentEnd(
    const Domain::ChunkedMap &map, const Brushes::BrushRegistry &registry,
    const Brushes::WallBrush &grabBrush, bool horiz, int16_t z, int32_t u0,
    int32_t v0, int32_t stepDir) {
  int32_t uEnd = u0;
  for (int32_t step = 1; step <= kMaxSegmentHalfLen; ++step) {
    const int32_t u = u0 + step * stepDir;
    const Domain::Position p = toAxisPos(horiz, z, u, v0);
    if (!withinMapBounds(map, p.x, p.y, z) ||
        !connectingWallAt(map, registry, p, grabBrush)) {
      break;
    }
    uEnd = u;
    if (connectingWallAt(map, registry, toAxisPos(horiz, z, u, v0 - 1),
                         grabBrush) ||
        connectingWallAt(map, registry, toAxisPos(horiz, z, u, v0 + 1),
                         grabBrush)) {
      break;
    }
  }
  return uEnd;
}

[[nodiscard]] int32_t clampFreeWallSteps(
    const Domain::ChunkedMap &map, const Brushes::BrushRegistry &registry,
    bool horiz, int16_t z, int32_t startU, int32_t startV, int32_t stepU,
    int32_t stepV, int32_t maxSteps, bool &clamped) {
  int32_t safeSteps = 0;
  for (int32_t step = 1; step <= maxSteps; ++step) {
    const Domain::Position p =
        toAxisPos(horiz, z, startU + step * stepU, startV + step * stepV);
    if (anyBaseWallAt(map, registry, p)) {
      clamped = true;
      break;
    }
    safeSteps = step;
  }
  return safeSteps;
}

void finalizeScratchPlan(const Domain::ChunkedMap &map,
                         Domain::ChunkedMap &scratchMap,
                         Brushes::BrushRegistry &registry,
                         const Brushes::WallBrush &grabBrush,
                         const std::vector<Domain::Position> &touched,
                         bool autoBorder, std::mt19937 &rng,
                         WallPushPullPlan &plan) {
  std::vector<Domain::Position> rebuildPositions;
  rebuildPositions.reserve(touched.size() * 9);
  for (const auto &tp : touched) {
    for (int32_t dy = -1; dy <= 1; ++dy) {
      for (int32_t dx = -1; dx <= 1; ++dx) {
        const Domain::Position np{tp.x + dx, tp.y + dy, tp.z};
        if (withinMapBounds(map, np.x, np.y, np.z)) rebuildPositions.push_back(np);
      }
    }
  }
  dedupSort(rebuildPositions);

  if (autoBorder) {
    for (const auto &np : rebuildPositions) {
      const auto *tile = scratchMap.getTile(np);
      if (!tile) continue;
      std::vector<const Brushes::WallBrush *> tileBrushes;
      for (const auto &item : tile->getItems()) {
        if (!item) continue;
        const auto *wb = resolveBaseWallBrush(*item, registry);
        if (wb && std::find(tileBrushes.begin(), tileBrushes.end(), wb) ==
                      tileBrushes.end()) {
          tileBrushes.push_back(wb);
        }
      }
      for (const auto *wb : tileBrushes) wb->rebuildTile(scratchMap, np, &rng);
    }
  }

  // Recompute placed/removed from final wall occupancy so intermediate multi-step
  // changes (e.g., Case 1 shrink Step 1 place -> Step 2 remove) never conflict.
  plan.placedPositions.clear();
  plan.removedPositions.clear();
  for (const auto &pos : rebuildPositions) {
    const auto *before = map.getTile(pos);
    const auto *afterRaw = scratchMap.getTile(pos);
    const auto *after =
        (afterRaw && !Domain::canPruneEmptyTile(map, *afterRaw))
            ? afterRaw
            : nullptr;
    if ((before == nullptr) != (after == nullptr) ||
        (before && after && !before->hasSameState(after))) {
      plan.diffs.push_back(
          {.position = pos, .after = after ? after->clone() : nullptr});
      const bool hadWall =
          connectingWallAt(map, registry, pos, grabBrush) != nullptr;
      const bool hasWall =
          after && connectingWallAt(scratchMap, registry, pos, grabBrush) != nullptr;
      if (!hadWall && hasWall) plan.placedPositions.push_back(pos);
      else if (hadWall && !hasWall) plan.removedPositions.push_back(pos);
    }
  }

  dedupSort(plan.placedPositions);
  dedupSort(plan.removedPositions);
  plan.hasMutation = !plan.diffs.empty();
}

// Case 1: True 2-wall corner — stretch both X and Y walls freely in 2D.
void planTwoWallCorner(const WallPushPlanContext &ctx, WallPushPullPlan &plan) {
  const int16_t z = ctx.origin.z;
  plan.is2DCorner = true;
  const int32_t xOther = walkWallSegmentEnd(
      ctx.map, ctx.registry, ctx.grabBrush, true, z, ctx.origin.x, ctx.origin.y,
      ctx.neighbors.w ? -1 : 1);
  const int32_t yOther = walkWallSegmentEnd(
      ctx.map, ctx.registry, ctx.grabBrush, false, z, ctx.origin.y, ctx.origin.x,
      ctx.neighbors.n ? -1 : 1);

  const int32_t dx =
      clampToAxisExtent(ctx.origin.x, ctx.rawDx, ctx.map.getWidth(), plan.clamped);
  const int32_t dy =
      clampToAxisExtent(ctx.origin.y, ctx.rawDy, ctx.map.getHeight(), plan.clamped);
  const int32_t xMin = std::min(ctx.origin.x, xOther);
  const int32_t xMax = std::max(ctx.origin.x, xOther);
  const int32_t yMin = std::min(ctx.origin.y, yOther);
  const int32_t yMax = std::max(ctx.origin.y, yOther);

  Domain::ChunkedMap scratchMap;
  std::vector<Domain::Position> touched;
  std::vector<Domain::Position> clonedList;
  cloneHalo(ctx.map, scratchMap, std::min(xMin, ctx.origin.x + dx),
            std::min(yMin, ctx.origin.y + dy),
            std::max(xMax, ctx.origin.x + dx),
            std::max(yMax, ctx.origin.y + dy), z, clonedList);

  int32_t actualDy = 0;
  if (dy != 0) {
    const bool hasIn = (xMax - xMin + 1) >= 3;
    const auto resY = executeAxisRubberStep(
        ctx.map, ctx.map, scratchMap, ctx.registry, ctx.grabBrush, true, z,
        ctx.origin.y, dy, xMin, xMax, hasIn ? xMin + 1 : xMin,
        hasIn ? xMax - 1 : xMax, hasIn, ctx.rng, touched, plan.placedPositions,
        plan.removedPositions);
    actualDy = resY.delta;
    plan.clamped = plan.clamped || resY.clamped;
  }

  int32_t actualDx = 0;
  if (dx != 0) {
    Domain::ChunkedMap midMap;
    midMap.createNew(ctx.map.getWidth(), ctx.map.getHeight(),
                     ctx.map.getVersion().client_version);
    for (const auto &p : clonedList) {
      if (const auto *t = scratchMap.getTile(p)) midMap.setTile(p, t->clone());
    }
    const int32_t yNew = ctx.origin.y + actualDy;
    const int32_t vyMin = std::min(yNew, yOther);
    const int32_t vyMax = std::max(yNew, yOther);
    const bool hasIn = (vyMax - vyMin + 1) >= 3;
    const auto resX = executeAxisRubberStep(
        ctx.map, midMap, scratchMap, ctx.registry, ctx.grabBrush, false, z,
        ctx.origin.x, dx, vyMin, vyMax, hasIn ? vyMin + 1 : vyMin,
        hasIn ? vyMax - 1 : vyMax, hasIn, ctx.rng, touched,
        plan.placedPositions, plan.removedPositions);
    actualDx = resX.delta;
    plan.clamped = plan.clamped || resX.clamped;
  }

  plan.deltaX = actualDx;
  plan.deltaY = actualDy;
  plan.axis = (std::abs(actualDy) >= std::abs(actualDx))
                  ? WallPushAxis::Horizontal
                  : WallPushAxis::Vertical;
  plan.delta = (plan.axis == WallPushAxis::Horizontal) ? actualDy : actualDx;
  plan.segmentLength =
      static_cast<size_t>(std::max(xMax - xMin + 1, yMax - yMin + 1));
  if (actualDx == 0 && actualDy == 0) return;
  finalizeScratchPlan(ctx.map, scratchMap, ctx.registry, ctx.grabBrush, touched,
                      ctx.autoBorder, ctx.rng, plan);
}

// Case 2: Freestanding wall endpoint — lengthen/shorten along wall and bend in 2D.
void planFreestandingEndpoint(const WallPushPlanContext &ctx,
                              WallPushPullPlan &plan) {
  const int16_t z = ctx.origin.z;
  const bool horiz = (ctx.neighbors.w != ctx.neighbors.e);
  const int32_t u0 = horiz ? ctx.origin.x : ctx.origin.y;
  const int32_t v0 = horiz ? ctx.origin.y : ctx.origin.x;
  const int32_t duRaw = horiz ? ctx.rawDx : ctx.rawDy;
  const int32_t dvRaw = horiz ? ctx.rawDy : ctx.rawDx;
  const int32_t walkDir =
      horiz ? (ctx.neighbors.w ? -1 : 1) : (ctx.neighbors.n ? -1 : 1);

  const int32_t uOther = walkWallSegmentEnd(
      ctx.map, ctx.registry, ctx.grabBrush, horiz, z, u0, v0, walkDir);

  int32_t du = clampToAxisExtent(
      u0, duRaw, horiz ? ctx.map.getWidth() : ctx.map.getHeight(), plan.clamped);
  int32_t dv = clampToAxisExtent(
      v0, dvRaw, horiz ? ctx.map.getHeight() : ctx.map.getWidth(), plan.clamped);
  const int32_t extendDir = -walkDir;
  if (du != 0 && ((du > 0 ? 1 : -1) != extendDir)) {
    const int32_t maxShrink = std::abs(u0 - uOther);
    if (std::abs(du) > maxShrink) {
      du = (du > 0 ? 1 : -1) * maxShrink;
      plan.clamped = true;
    }
  } else if (du != 0) {
    du = extendDir *
         clampFreeWallSteps(ctx.map, ctx.registry, horiz, z, u0, v0, extendDir,
                            0, std::abs(du), plan.clamped);
  }

  const int32_t uNew = u0 + du;
  if (dv != 0) {
    const int32_t dirV = (dv > 0) ? 1 : -1;
    dv = dirV * clampFreeWallSteps(ctx.map, ctx.registry, horiz, z, uNew, v0, 0,
                                   dirV, std::abs(dv), plan.clamped);
  }

  const Domain::Position bendTip = toAxisPos(horiz, z, uNew, v0 + dv);
  const Domain::Position otherEnd = toAxisPos(horiz, z, uOther, v0);
  Domain::ChunkedMap scratchMap;
  std::vector<Domain::Position> touched;
  std::vector<Domain::Position> clonedList;
  cloneHalo(ctx.map, scratchMap, std::min({ctx.origin.x, bendTip.x, otherEnd.x}),
            std::min({ctx.origin.y, bendTip.y, otherEnd.y}),
            std::max({ctx.origin.x, bendTip.x, otherEnd.x}),
            std::max({ctx.origin.y, bendTip.y, otherEnd.y}), z, clonedList);

  if (du != 0) {
    const int32_t dU = (du > 0) ? 1 : -1;
    if (dU == extendDir) {
      touched.push_back(toAxisPos(horiz, z, u0, v0));
      for (int32_t u = u0 + dU; u != uNew + dU; u += dU) {
        const Domain::Position p = toAxisPos(horiz, z, u, v0);
        touched.push_back(p);
        placeSideWallIfMissing(scratchMap, ctx.registry, p, ctx.grabBrush,
                               ctx.grabBrush, ctx.rng, plan.placedPositions);
      }
    } else {
      for (int32_t u = u0; u != uNew; u += dU) {
        const Domain::Position p = toAxisPos(horiz, z, u, v0);
        touched.push_back(p);
        removeWallAt(ctx.map, scratchMap, ctx.registry, p, ctx.grabBrush,
                     plan.removedPositions);
      }
      touched.push_back(toAxisPos(horiz, z, uNew, v0));
    }
  }
  if (dv != 0) {
    const int32_t dV = (dv > 0) ? 1 : -1;
    touched.push_back(toAxisPos(horiz, z, uNew, v0));
    for (int32_t v = v0 + dV; v != v0 + dv + dV; v += dV) {
      const Domain::Position p = toAxisPos(horiz, z, uNew, v);
      touched.push_back(p);
      placeSideWallIfMissing(scratchMap, ctx.registry, p, ctx.grabBrush,
                             ctx.grabBrush, ctx.rng, plan.placedPositions);
    }
  }

  plan.deltaX = horiz ? du : dv;
  plan.deltaY = horiz ? dv : du;
  plan.axis = (std::abs(plan.deltaY) >= std::abs(plan.deltaX))
                  ? WallPushAxis::Horizontal
                  : WallPushAxis::Vertical;
  plan.delta = (plan.axis == WallPushAxis::Horizontal) ? plan.deltaY : plan.deltaX;
  plan.segmentLength = static_cast<size_t>(std::abs(uNew - uOther) + 1);
  if (du == 0 && dv == 0) return;
  finalizeScratchPlan(ctx.map, scratchMap, ctx.registry, ctx.grabBrush, touched,
                      ctx.autoBorder, ctx.rng, plan);
}

// Case 3: Isolated pole — pull a straight wall or a hollow 2D rubber room rectangle.
void planIsolatedPole(const WallPushPlanContext &ctx, WallPushPullPlan &plan) {
  const int16_t z = ctx.origin.z;
  int32_t dx =
      clampToAxisExtent(ctx.origin.x, ctx.rawDx, ctx.map.getWidth(), plan.clamped);
  int32_t dy =
      clampToAxisExtent(ctx.origin.y, ctx.rawDy, ctx.map.getHeight(), plan.clamped);
  clampIsolatedPoleRect(ctx.map, ctx.registry, ctx.grabBrush, ctx.origin, dx, dy,
                        plan.clamped);
  const int32_t xMin = std::min(ctx.origin.x, ctx.origin.x + dx);
  const int32_t xMax = std::max(ctx.origin.x, ctx.origin.x + dx);
  const int32_t yMin = std::min(ctx.origin.y, ctx.origin.y + dy);
  const int32_t yMax = std::max(ctx.origin.y, ctx.origin.y + dy);

  Domain::ChunkedMap scratchMap;
  std::vector<Domain::Position> touched;
  std::vector<Domain::Position> clonedList;
  cloneHalo(ctx.map, scratchMap, xMin, yMin, xMax, yMax, z, clonedList);
  for (int32_t y = yMin; y <= yMax; ++y) {
    for (int32_t x = xMin; x <= xMax; ++x) {
      if (x == xMin || x == xMax || y == yMin || y == yMax) {
        const Domain::Position sp{x, y, z};
        touched.push_back(sp);
        placeSideWallIfMissing(scratchMap, ctx.registry, sp, ctx.grabBrush,
                               ctx.grabBrush, ctx.rng, plan.placedPositions);
      }
    }
  }
  plan.deltaX = dx;
  plan.deltaY = dy;
  plan.axis = (std::abs(dy) >= std::abs(dx)) ? WallPushAxis::Horizontal
                                             : WallPushAxis::Vertical;
  plan.delta = (plan.axis == WallPushAxis::Horizontal) ? dy : dx;
  if (dx == 0 && dy == 0) return;
  finalizeScratchPlan(ctx.map, scratchMap, ctx.registry, ctx.grabBrush, touched,
                      ctx.autoBorder, ctx.rng, plan);
}

[[nodiscard]] StraightBaySpan resolveStraightBaySpan(
    int32_t u0, int32_t uCur, int32_t wallMin, int32_t wallMax, int32_t span,
    WallPushAxis lockedAxis) {
  const int32_t wallLen = wallMax - wallMin + 1;
  StraightBaySpan out{.iMin = u0, .iMax = u0, .effectiveDu = 0};
  if (wallLen < 3) return out;
  if (span >= wallLen - 2) {
    out.iMin = wallMin + 1;
    out.iMax = wallMax - 1;
    return out;
  }

  int32_t iMin = u0 - (span - 1) / 2;
  int32_t iMax = iMin + span - 1;
  if (iMin < wallMin + 1) {
    const int32_t s = (wallMin + 1) - iMin;
    iMin += s;
    iMax += s;
  }
  if (iMax > wallMax - 1) {
    const int32_t s = iMax - (wallMax - 1);
    iMin -= s;
    iMax -= s;
  }
  iMin = std::clamp(iMin, wallMin + 1, wallMax - 1);
  iMax = std::clamp(iMax, iMin, wallMax - 1);
  const int32_t baseMin = iMin;
  const int32_t baseMax = iMax;
  // Dynamically widen toward the cursor after fitting the initial span inside
  // [wallMin + 1, wallMax - 1] so corner-crossing drags never flip sides.
  if (lockedAxis == WallPushAxis::None) {
    iMin = std::clamp(std::min(iMin, uCur), wallMin + 1, wallMax - 1);
    iMax = std::clamp(std::max(iMax, uCur), iMin, wallMax - 1);
    if (iMin < baseMin) out.effectiveDu = iMin - baseMin;
    else if (iMax > baseMax) out.effectiveDu = iMax - baseMax;
  }
  out.iMin = iMin;
  out.iMax = iMax;
  return out;
}

// Case 4: Straight wall / T-junction — stretch perpendicularly while widening the bay freely in 2D.
void planStraightOrTJunction(const WallPushPlanContext &ctx,
                             WallPushPullPlan &plan) {
  const int16_t z = ctx.origin.z;
  WallPushAxis axis = ctx.lockedAxis;
  if (axis == WallPushAxis::None) {
    const bool anyH = ctx.neighbors.w || ctx.neighbors.e;
    const bool anyV = ctx.neighbors.n || ctx.neighbors.s;
    if (anyH && !anyV) axis = WallPushAxis::Horizontal;
    else if (anyV && !anyH) axis = WallPushAxis::Vertical;
    else if (ctx.neighbors.w && ctx.neighbors.e) axis = WallPushAxis::Horizontal;
    else axis = WallPushAxis::Vertical;
  }

  const bool horiz = (axis == WallPushAxis::Horizontal);
  const int32_t u0 = horiz ? ctx.origin.x : ctx.origin.y;
  const int32_t v0 = horiz ? ctx.origin.y : ctx.origin.x;
  const int32_t uCur = horiz ? ctx.cursor.x : ctx.cursor.y;
  const int32_t dvRaw = horiz ? ctx.rawDy : ctx.rawDx;

  const int32_t wallMin = walkWallSegmentEnd(
      ctx.map, ctx.registry, ctx.grabBrush, horiz, z, u0, v0, -1);
  const int32_t wallMax = walkWallSegmentEnd(
      ctx.map, ctx.registry, ctx.grabBrush, horiz, z, u0, v0, 1);

  const int32_t wallLen = wallMax - wallMin + 1;
  const int32_t span = std::max<int32_t>(1, horiz ? ctx.spanSizeX : ctx.spanSizeY);
  const bool hasInner = (wallLen >= 3);
  const StraightBaySpan bay = resolveStraightBaySpan(
      u0, uCur, wallMin, wallMax, span, ctx.lockedAxis);

  plan.axis = axis;
  plan.innerWidth =
      hasInner ? static_cast<size_t>(bay.iMax - bay.iMin + 1) : 0u;
  plan.segmentLength = hasInner ? static_cast<size_t>(bay.iMax - bay.iMin + 3)
                                : static_cast<size_t>(wallLen);
  if (dvRaw == 0) return;

  const int32_t dvClamp = clampToAxisExtent(
      v0, dvRaw, horiz ? ctx.map.getHeight() : ctx.map.getWidth(), plan.clamped);
  const int32_t uL = hasInner ? (bay.iMin - 1) : wallMin;
  const int32_t uR = hasInner ? (bay.iMax + 1) : wallMax;
  const int32_t vMin = std::min(v0, v0 + dvClamp);
  const int32_t vMax = std::max(v0, v0 + dvClamp);

  Domain::ChunkedMap scratchMap;
  std::vector<Domain::Position> touched;
  std::vector<Domain::Position> clonedList;
  cloneHalo(ctx.map, scratchMap, horiz ? uL : vMin, horiz ? vMin : uL,
            horiz ? uR : vMax, horiz ? vMax : uR, z, clonedList);

  const auto stepRes = executeAxisRubberStep(
      ctx.map, ctx.map, scratchMap, ctx.registry, ctx.grabBrush, horiz, z, v0,
      dvRaw, wallMin, wallMax, bay.iMin, bay.iMax, hasInner, ctx.rng, touched,
      plan.placedPositions, plan.removedPositions);
  plan.delta = stepRes.delta;
  plan.clamped = stepRes.clamped;
  if (stepRes.delta == 0) {
    plan.deltaX = 0;
    plan.deltaY = 0;
    return;
  }
  plan.deltaX = horiz ? bay.effectiveDu : stepRes.delta;
  plan.deltaY = horiz ? stepRes.delta : bay.effectiveDu;
  finalizeScratchPlan(ctx.map, scratchMap, ctx.registry, ctx.grabBrush, touched,
                      ctx.autoBorder, ctx.rng, plan);
}

} // namespace

const Brushes::WallBrush *hasMovableWallAt(const Domain::ChunkedMap &map,
                                           Brushes::BrushRegistry &registry,
                                           const Domain::Position &pos) {
  if (!withinMapBounds(map, pos.x, pos.y, pos.z)) return nullptr;
  const auto *tile = map.getTile(pos);
  if (!tile) return nullptr;
  const auto &items = tile->getItems();
  for (auto it = items.rbegin(); it != items.rend(); ++it) {
    if (*it) {
      if (const auto *wb = resolveBaseWallBrush(**it, registry)) return wb;
    }
  }
  return nullptr;
}

WallPushPullPlan planWallPushPull(const Domain::ChunkedMap &map,
                                  Brushes::BrushRegistry &registry,
                                  const Domain::Position &origin,
                                  const Domain::Position &cursor,
                                  WallPushAxis lockedAxis, bool autoBorder,
                                  uint32_t seed, int32_t spanSizeX,
                                  int32_t spanSizeY) {
  WallPushPullPlan plan;
  plan.origin = origin;
  const auto *grabBrush = hasMovableWallAt(map, registry, origin);
  if (!grabBrush) return plan;

  const int16_t z = origin.z;
  const WallNeighbors nb{
      .w = connectingWallAt(map, registry, {origin.x - 1, origin.y, z}, *grabBrush) != nullptr,
      .e = connectingWallAt(map, registry, {origin.x + 1, origin.y, z}, *grabBrush) != nullptr,
      .n = connectingWallAt(map, registry, {origin.x, origin.y - 1, z}, *grabBrush) != nullptr,
      .s = connectingWallAt(map, registry, {origin.x, origin.y + 1, z}, *grabBrush) != nullptr,
  };

  const int32_t rawDx = cursor.x - origin.x;
  const int32_t rawDy = cursor.y - origin.y;
  plan.valid = true;
  if (rawDx == 0 && rawDy == 0) return plan;

  uint32_t baseSeed = seed != 0u ? seed : Utils::kFnvOffsetBasis;
  Utils::mixSeed(baseSeed, grabBrush->getName());
  Utils::mixSeed(baseSeed, static_cast<uint32_t>(origin.x));
  Utils::mixSeed(baseSeed, static_cast<uint32_t>(origin.y));
  Utils::mixSeed(baseSeed, static_cast<uint32_t>(z));
  std::mt19937 rng(baseSeed);

  const WallPushPlanContext ctx{
      .map = map,
      .registry = registry,
      .grabBrush = *grabBrush,
      .origin = origin,
      .cursor = cursor,
      .rawDx = rawDx,
      .rawDy = rawDy,
      .lockedAxis = lockedAxis,
      .autoBorder = autoBorder,
      .spanSizeX = spanSizeX,
      .spanSizeY = spanSizeY,
      .neighbors = nb,
      .rng = rng,
  };

  if (lockedAxis == WallPushAxis::None && (nb.w != nb.e) && (nb.n != nb.s)) {
    planTwoWallCorner(ctx, plan);
  } else if (lockedAxis == WallPushAxis::None &&
             (((nb.w != nb.e) && !nb.n && !nb.s) ||
              ((nb.n != nb.s) && !nb.w && !nb.e))) {
    planFreestandingEndpoint(ctx, plan);
  } else if (lockedAxis == WallPushAxis::None && !nb.w && !nb.e && !nb.n &&
             !nb.s) {
    planIsolatedPole(ctx, plan);
  } else {
    planStraightOrTJunction(ctx, plan);
  }
  return plan;
}

WallPushPullApplyResult applyWallPushPull(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const WallPushPullPlan &plan, bool manageHistoryOp) {
  WallPushPullApplyResult result;
  if (!plan.valid || !plan.hasMutation || plan.diffs.empty()) return result;
  if (manageHistoryOp) {
    history.beginOperation("Stretch Wall", Domain::History::ActionType::Draw, nullptr);
  }
  result.changedPositions.reserve(plan.diffs.size());
  for (const auto &diff : plan.diffs) {
    history.recordTileBefore(diff.position, map.getTile(diff.position));
    if (diff.after) map.setTile(diff.position, diff.after->clone());
    else map.removeTile(diff.position);
    result.changedPositions.push_back(diff.position);
  }
  map.markChanged();
  if (manageHistoryOp) history.endOperation(&map, nullptr);
  result.applied = true;
  return result;
}

} // namespace MapEditor::Services::Map
