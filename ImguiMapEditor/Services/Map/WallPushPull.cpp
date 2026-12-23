#include "WallPushPull.h"
#include "WallPushPullHelpers.h"

#include "Domain/History/HistoryManager.h"
#include "Utils/HashUtils.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <random>
#include <vector>

namespace MapEditor::Services::Map {

namespace {

using namespace Detail;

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
  const bool hasW = connectingWallAt(map, registry, {origin.x - 1, origin.y, z}, *grabBrush) != nullptr;
  const bool hasE = connectingWallAt(map, registry, {origin.x + 1, origin.y, z}, *grabBrush) != nullptr;
  const bool hasN = connectingWallAt(map, registry, {origin.x, origin.y - 1, z}, *grabBrush) != nullptr;
  const bool hasS = connectingWallAt(map, registry, {origin.x, origin.y + 1, z}, *grabBrush) != nullptr;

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

  Domain::ChunkedMap scratchMap;
  std::vector<Domain::Position> touched;
  std::vector<Domain::Position> clonedList;

  // Case 1: True 2-wall corner — stretch both X and Y walls freely in 2D.
  if (lockedAxis == WallPushAxis::None && (hasW != hasE) && (hasN != hasS)) {
    plan.is2DCorner = true;
    const int32_t dirXWalk = hasW ? -1 : 1;
    const int32_t dirYWalk = hasN ? -1 : 1;
    int32_t xOther = origin.x;
    for (int32_t step = 1; step <= kMaxSegmentHalfLen; ++step) {
      const int32_t x = origin.x + step * dirXWalk;
      if (!withinMapBounds(map, x, origin.y, z) ||
          !connectingWallAt(map, registry, {x, origin.y, z}, *grabBrush)) break;
      xOther = x;
      if (connectingWallAt(map, registry, {x, origin.y - 1, z}, *grabBrush) ||
          connectingWallAt(map, registry, {x, origin.y + 1, z}, *grabBrush)) break;
    }
    int32_t yOther = origin.y;
    for (int32_t step = 1; step <= kMaxSegmentHalfLen; ++step) {
      const int32_t y = origin.y + step * dirYWalk;
      if (!withinMapBounds(map, origin.x, y, z) ||
          !connectingWallAt(map, registry, {origin.x, y, z}, *grabBrush)) break;
      yOther = y;
      if (connectingWallAt(map, registry, {origin.x - 1, y, z}, *grabBrush) ||
          connectingWallAt(map, registry, {origin.x + 1, y, z}, *grabBrush)) break;
    }

    const int32_t dx = clampToAxisExtent(origin.x, rawDx, map.getWidth(), plan.clamped);
    const int32_t dy = clampToAxisExtent(origin.y, rawDy, map.getHeight(), plan.clamped);
    const int32_t xMin = std::min(origin.x, xOther), xMax = std::max(origin.x, xOther);
    const int32_t yMin = std::min(origin.y, yOther), yMax = std::max(origin.y, yOther);
    cloneHalo(map, scratchMap, std::min(xMin, origin.x + dx), std::min(yMin, origin.y + dy),
              std::max(xMax, origin.x + dx), std::max(yMax, origin.y + dy), z, clonedList);

    int32_t actualDy = 0;
    if (dy != 0) {
      const bool hasIn = (xMax - xMin + 1) >= 3;
      const auto resY = executeAxisRubberStep(
          map, map, scratchMap, registry, *grabBrush, true, z, origin.y, dy,
          xMin, xMax, hasIn ? xMin + 1 : xMin, hasIn ? xMax - 1 : xMax, hasIn,
          rng, touched, plan.placedPositions, plan.removedPositions);
      actualDy = resY.delta;
      plan.clamped = plan.clamped || resY.clamped;
    }

    int32_t actualDx = 0;
    if (dx != 0) {
      Domain::ChunkedMap midMap;
      midMap.createNew(map.getWidth(), map.getHeight(), map.getVersion().client_version);
      for (const auto &p : clonedList) {
        if (const auto *t = scratchMap.getTile(p)) midMap.setTile(p, t->clone());
      }
      const int32_t yNew = origin.y + actualDy;
      const int32_t vyMin = std::min(yNew, yOther), vyMax = std::max(yNew, yOther);
      const bool hasIn = (vyMax - vyMin + 1) >= 3;
      const auto resX = executeAxisRubberStep(
          map, midMap, scratchMap, registry, *grabBrush, false, z, origin.x, dx,
          vyMin, vyMax, hasIn ? vyMin + 1 : vyMin, hasIn ? vyMax - 1 : vyMax, hasIn,
          rng, touched, plan.placedPositions, plan.removedPositions);
      actualDx = resX.delta;
      plan.clamped = plan.clamped || resX.clamped;
    }

    plan.deltaX = actualDx;
    plan.deltaY = actualDy;
    plan.axis = (std::abs(actualDy) >= std::abs(actualDx)) ? WallPushAxis::Horizontal : WallPushAxis::Vertical;
    plan.delta = (plan.axis == WallPushAxis::Horizontal) ? actualDy : actualDx;
    plan.segmentLength = static_cast<size_t>(std::max(xMax - xMin + 1, yMax - yMin + 1));
    if (actualDx == 0 && actualDy == 0) return plan;
    finalizeScratchPlan(map, scratchMap, registry, *grabBrush, touched, autoBorder, rng, plan);
    return plan;
  }

  // Case 2: Freestanding wall endpoint — lengthen/shorten along wall and bend in 2D.
  if (lockedAxis == WallPushAxis::None &&
      (((hasW != hasE) && !hasN && !hasS) || ((hasN != hasS) && !hasW && !hasE))) {
    const bool horiz = (hasW != hasE);
    const int32_t u0 = horiz ? origin.x : origin.y;
    const int32_t v0 = horiz ? origin.y : origin.x;
    const int32_t duRaw = horiz ? rawDx : rawDy;
    const int32_t dvRaw = horiz ? rawDy : rawDx;
    const int32_t walkDir = (horiz ? (hasW ? -1 : 1) : (hasN ? -1 : 1));
    auto toPos = [horiz, z](int32_t u, int32_t v) noexcept {
      return horiz ? Domain::Position{u, v, z} : Domain::Position{v, u, z};
    };

    int32_t uOther = u0;
    for (int32_t step = 1; step <= kMaxSegmentHalfLen; ++step) {
      const int32_t u = u0 + step * walkDir;
      const Domain::Position p = toPos(u, v0);
      if (!withinMapBounds(map, p.x, p.y, z) || !connectingWallAt(map, registry, p, *grabBrush)) break;
      uOther = u;
      if (connectingWallAt(map, registry, toPos(u, v0 - 1), *grabBrush) ||
          connectingWallAt(map, registry, toPos(u, v0 + 1), *grabBrush)) break;
    }

    int32_t du = clampToAxisExtent(u0, duRaw, horiz ? map.getWidth() : map.getHeight(), plan.clamped);
    int32_t dv = clampToAxisExtent(v0, dvRaw, horiz ? map.getHeight() : map.getWidth(), plan.clamped);
    const int32_t extendDir = -walkDir;
    if (du != 0 && ((du > 0 ? 1 : -1) != extendDir)) {
      const int32_t maxShrink = std::abs(u0 - uOther);
      if (std::abs(du) > maxShrink) { du = (du > 0 ? 1 : -1) * maxShrink; plan.clamped = true; }
    } else if (du != 0) {
      int32_t safeSteps = 0;
      for (int32_t step = 1; step <= std::abs(du); ++step) {
        if (anyBaseWallAt(map, registry, toPos(u0 + step * extendDir, v0))) {
          plan.clamped = true; break;
        }
        safeSteps = step;
      }
      du = extendDir * safeSteps;
    }
    const int32_t uNew = u0 + du;
    if (dv != 0) {
      const int32_t dirV = (dv > 0) ? 1 : -1;
      int32_t safeSteps = 0;
      for (int32_t step = 1; step <= std::abs(dv); ++step) {
        if (anyBaseWallAt(map, registry, toPos(uNew, v0 + step * dirV))) {
          plan.clamped = true; break;
        }
        safeSteps = step;
      }
      dv = dirV * safeSteps;
    }

    const Domain::Position bendTip = toPos(uNew, v0 + dv);
    const Domain::Position otherEnd = toPos(uOther, v0);
    const int32_t xMin = std::min({origin.x, bendTip.x, otherEnd.x});
    const int32_t xMax = std::max({origin.x, bendTip.x, otherEnd.x});
    const int32_t yMin = std::min({origin.y, bendTip.y, otherEnd.y});
    const int32_t yMax = std::max({origin.y, bendTip.y, otherEnd.y});
    cloneHalo(map, scratchMap, xMin, yMin, xMax, yMax, z, clonedList);

    if (du != 0) {
      const int32_t dU = (du > 0) ? 1 : -1;
      if (dU == extendDir) {
        touched.push_back(toPos(u0, v0));
        for (int32_t u = u0 + dU; u != uNew + dU; u += dU) {
          touched.push_back(toPos(u, v0));
          placeSideWallIfMissing(scratchMap, registry, toPos(u, v0), *grabBrush, *grabBrush, rng, plan.placedPositions);
        }
      } else {
        for (int32_t u = u0; u != uNew; u += dU) {
          touched.push_back(toPos(u, v0));
          removeWallAt(map, scratchMap, registry, toPos(u, v0), *grabBrush, plan.removedPositions);
        }
        touched.push_back(toPos(uNew, v0));
      }
    }
    if (dv != 0) {
      const int32_t dV = (dv > 0) ? 1 : -1;
      touched.push_back(toPos(uNew, v0));
      for (int32_t v = v0 + dV; v != v0 + dv + dV; v += dV) {
        touched.push_back(toPos(uNew, v));
        placeSideWallIfMissing(scratchMap, registry, toPos(uNew, v), *grabBrush, *grabBrush, rng, plan.placedPositions);
      }
    }

    plan.deltaX = horiz ? du : dv;
    plan.deltaY = horiz ? dv : du;
    plan.axis = (std::abs(plan.deltaY) >= std::abs(plan.deltaX)) ? WallPushAxis::Horizontal : WallPushAxis::Vertical;
    plan.delta = (plan.axis == WallPushAxis::Horizontal) ? plan.deltaY : plan.deltaX;
    plan.segmentLength = static_cast<size_t>(std::abs(uNew - uOther) + 1);
    if (du == 0 && dv == 0) return plan;
    finalizeScratchPlan(map, scratchMap, registry, *grabBrush, touched, autoBorder, rng, plan);
    return plan;
  }

  // Case 3: Isolated pole — pull a straight wall or a hollow 2D rubber room rectangle.
  if (lockedAxis == WallPushAxis::None && !hasW && !hasE && !hasN && !hasS) {
    int32_t dx = clampToAxisExtent(origin.x, rawDx, map.getWidth(), plan.clamped);
    int32_t dy = clampToAxisExtent(origin.y, rawDy, map.getHeight(), plan.clamped);
    clampIsolatedPoleRect(map, registry, *grabBrush, origin, dx, dy, plan.clamped);
    const int32_t xMin = std::min(origin.x, origin.x + dx), xMax = std::max(origin.x, origin.x + dx);
    const int32_t yMin = std::min(origin.y, origin.y + dy), yMax = std::max(origin.y, origin.y + dy);
    cloneHalo(map, scratchMap, xMin, yMin, xMax, yMax, z, clonedList);
    for (int32_t y = yMin; y <= yMax; ++y) {
      for (int32_t x = xMin; x <= xMax; ++x) {
        if (x == xMin || x == xMax || y == yMin || y == yMax) {
          const Domain::Position sp{x, y, z};
          touched.push_back(sp);
          placeSideWallIfMissing(scratchMap, registry, sp, *grabBrush, *grabBrush, rng, plan.placedPositions);
        }
      }
    }
    plan.deltaX = dx;
    plan.deltaY = dy;
    plan.axis = (std::abs(dy) >= std::abs(dx)) ? WallPushAxis::Horizontal : WallPushAxis::Vertical;
    plan.delta = (plan.axis == WallPushAxis::Horizontal) ? dy : dx;
    if (dx == 0 && dy == 0) return plan;
    finalizeScratchPlan(map, scratchMap, registry, *grabBrush, touched, autoBorder, rng, plan);
    return plan;
  }

  // Case 4: Straight wall / T-junction — stretch perpendicularly while widening the bay freely in 2D.
  WallPushAxis axis = lockedAxis;
  if (axis == WallPushAxis::None) {
    if ((hasW || hasE) && !(hasN || hasS)) axis = WallPushAxis::Horizontal;
    else if ((hasN || hasS) && !(hasW || hasE)) axis = WallPushAxis::Vertical;
    else if (hasW && hasE) axis = WallPushAxis::Horizontal;
    else axis = WallPushAxis::Vertical;
  }
  const bool horiz = (axis == WallPushAxis::Horizontal);
  const int32_t u0 = horiz ? origin.x : origin.y;
  const int32_t v0 = horiz ? origin.y : origin.x;
  const int32_t uCur = horiz ? cursor.x : cursor.y;
  const int32_t dvRaw = horiz ? rawDy : rawDx;
  auto toPos = [horiz, z](int32_t u, int32_t v) noexcept {
    return horiz ? Domain::Position{u, v, z} : Domain::Position{v, u, z};
  };
  auto hasPerpAt = [&](int32_t u) {
    return connectingWallAt(map, registry, toPos(u, v0 - 1), *grabBrush) != nullptr ||
           connectingWallAt(map, registry, toPos(u, v0 + 1), *grabBrush) != nullptr;
  };

  int32_t wallMin = u0, wallMax = u0;
  for (int32_t step = 1; step <= kMaxSegmentHalfLen; ++step) {
    const int32_t u = u0 - step;
    if (!withinMapBounds(map, toPos(u, v0).x, toPos(u, v0).y, z) ||
        !connectingWallAt(map, registry, toPos(u, v0), *grabBrush)) break;
    wallMin = u;
    if (hasPerpAt(u)) break;
  }
  for (int32_t step = 1; step <= kMaxSegmentHalfLen; ++step) {
    const int32_t u = u0 + step;
    if (!withinMapBounds(map, toPos(u, v0).x, toPos(u, v0).y, z) ||
        !connectingWallAt(map, registry, toPos(u, v0), *grabBrush)) break;
    wallMax = u;
    if (hasPerpAt(u)) break;
  }

  const int32_t wallLen = wallMax - wallMin + 1;
  const int32_t span = std::max<int32_t>(1, horiz ? spanSizeX : spanSizeY);
  const bool hasInner = (wallLen >= 3);
  int32_t iMin = u0, iMax = u0;
  int32_t effectiveDu = 0;
  if (hasInner) {
    if (span >= wallLen - 2) {
      iMin = wallMin + 1;
      iMax = wallMax - 1;
    } else {
      iMin = u0 - (span - 1) / 2;
      iMax = iMin + span - 1;
      if (iMin < wallMin + 1) { const int32_t s = (wallMin + 1) - iMin; iMin += s; iMax += s; }
      if (iMax > wallMax - 1) { const int32_t s = iMax - (wallMax - 1); iMin -= s; iMax -= s; }
      iMin = std::clamp(iMin, wallMin + 1, wallMax - 1);
      iMax = std::clamp(iMax, iMin, wallMax - 1);
      const int32_t baseMin = iMin;
      const int32_t baseMax = iMax;
      // Dynamically widen toward the cursor after fitting the initial span inside
      // [wallMin + 1, wallMax - 1] so corner-crossing drags never flip sides.
      if (lockedAxis == WallPushAxis::None) {
        iMin = std::clamp(std::min(iMin, uCur), wallMin + 1, wallMax - 1);
        iMax = std::clamp(std::max(iMax, uCur), iMin, wallMax - 1);
        if (iMin < baseMin) effectiveDu = iMin - baseMin;
        else if (iMax > baseMax) effectiveDu = iMax - baseMax;
      }
    }
  }

  plan.axis = axis;
  plan.innerWidth = hasInner ? static_cast<size_t>(iMax - iMin + 1) : 0u;
  plan.segmentLength = hasInner ? static_cast<size_t>(iMax - iMin + 3) : static_cast<size_t>(wallLen);
  if (dvRaw == 0) return plan;

  const int32_t dvClamp = clampToAxisExtent(v0, dvRaw, horiz ? map.getHeight() : map.getWidth(), plan.clamped);
  const int32_t uL = hasInner ? (iMin - 1) : wallMin;
  const int32_t uR = hasInner ? (iMax + 1) : wallMax;
  const int32_t vMin = std::min(v0, v0 + dvClamp), vMax = std::max(v0, v0 + dvClamp);
  cloneHalo(map, scratchMap, horiz ? uL : vMin, horiz ? vMin : uL,
            horiz ? uR : vMax, horiz ? vMax : uR, z, clonedList);

  const auto stepRes = executeAxisRubberStep(
      map, map, scratchMap, registry, *grabBrush, horiz, z, v0, dvRaw,
      wallMin, wallMax, iMin, iMax, hasInner, rng, touched,
      plan.placedPositions, plan.removedPositions);
  plan.delta = stepRes.delta;
  plan.clamped = stepRes.clamped;
  if (stepRes.delta == 0) {
    plan.deltaX = 0;
    plan.deltaY = 0;
    return plan;
  }
  plan.deltaX = horiz ? effectiveDu : stepRes.delta;
  plan.deltaY = horiz ? stepRes.delta : effectiveDu;
  finalizeScratchPlan(map, scratchMap, registry, *grabBrush, touched, autoBorder, rng, plan);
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
