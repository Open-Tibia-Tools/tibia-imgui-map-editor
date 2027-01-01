#include "Services/Autoborder/DualGridBorderPlanner.h"

#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Domain/TilePrunePolicy.h"
#include "Utils/HashUtils.h"
#include "Utils/PositionUtils.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <random>
#include <set>
#include <utility>

namespace MapEditor::Services::Autoborder {
namespace {

using Brushes::EdgeType;
struct StampCoord2D {
  int64_t x = 0, y = 0;
  [[nodiscard]] bool operator==(const StampCoord2D &) const noexcept = default;
  [[nodiscard]] bool operator<(const StampCoord2D &o) const noexcept { return (x != o.x) ? (x < o.x) : (y < o.y); }
};
constexpr std::array<StampCoord2D, 8> kDirs8{
    {{1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}, {0, -1}, {1, -1}}};

[[nodiscard]] int randRange(std::mt19937 &rng, int lo, int hi) {
  return (lo >= hi) ? lo : std::uniform_int_distribution<int>(lo, hi)(rng);
}
[[nodiscard]] bool hasAll4Diags(const Brushes::BorderBlock &b) noexcept {
  return b.hasItemsFor(EdgeType::DNW) && b.hasItemsFor(EdgeType::DNE) &&
         b.hasItemsFor(EdgeType::DSW) && b.hasItemsFor(EdgeType::DSE);
}
[[nodiscard]] bool hasAnyDiag(const Brushes::BorderBlock &b) noexcept {
  return b.hasItemsFor(EdgeType::DNW) || b.hasItemsFor(EdgeType::DNE) ||
         b.hasItemsFor(EdgeType::DSW) || b.hasItemsFor(EdgeType::DSE);
}
[[nodiscard]] bool fitsStampInt32(int64_t v) noexcept {
  return v >= std::numeric_limits<int32_t>::min() && v <= std::numeric_limits<int32_t>::max();
}
[[nodiscard]] int computeSpan(std::span<const Domain::Position> pts) noexcept {
  if (pts.empty()) return 1;
  int64_t minX = pts.front().x, maxX = minX, minY = pts.front().y, maxY = minY;
  for (const auto &p : pts) {
    minX = std::min<int64_t>(minX, p.x); maxX = std::max<int64_t>(maxX, p.x);
    minY = std::min<int64_t>(minY, p.y); maxY = std::max<int64_t>(maxY, p.y);
  }
  return static_cast<int>(std::clamp<int64_t>(std::max(maxX - minX + 1, maxY - minY + 1), 1, 101));
}
[[nodiscard]] bool isStampInBounds(const Domain::ChunkedMap &map, int64_t tx, int64_t ty, int16_t z) noexcept {
  if (z < Config::Map::MIN_FLOOR || z > Config::Map::MAX_FLOOR || !fitsStampInt32(tx) || !fitsStampInt32(ty)) return false;
  const uint16_t w = map.getWidth(), h = map.getHeight();
  return (w == 0 || h == 0) || (tx >= 0 && ty >= 0 && tx < static_cast<int64_t>(w) && ty < static_cast<int64_t>(h));
}
[[nodiscard]] bool completes2x2(const std::set<StampCoord2D> &occ, const StampCoord2D &p) {
  for (int64_t oy = -1; oy <= 0; ++oy)
    for (int64_t ox = -1; ox <= 0; ++ox) {
      int n = 0;
      for (int64_t dy = 0; dy <= 1; ++dy)
        for (int64_t dx = 0; dx <= 1; ++dx)
          if (const StampCoord2D q{p.x + ox + dx, p.y + oy + dy}; q == p || occ.contains(q)) ++n;
      if (n == 4) return true;
    }
  return false;
}
[[nodiscard]] int countAdj(const std::set<StampCoord2D> &occ, const StampCoord2D &p, bool diag) {
  int hits = 0;
  for (size_t i = diag ? 1u : 0u; i < 8u; i += 2u) if (occ.contains(StampCoord2D{p.x + kDirs8[i].x, p.y + kDirs8[i].y})) ++hits;
  return hits;
}
[[nodiscard]] size_t pickWeighted(std::mt19937 &rng, std::span<const int> weights, int totalW) {
  int roll = randRange(rng, 0, totalW - 1);
  for (size_t i = 0; i < weights.size(); ++i) { if (roll < weights[i]) return i; roll -= weights[i]; }
  return 0;
}

std::vector<StampCoord2D> generateMicroPatchOffsets(int span, std::mt19937 &rng) {
  const int hi = std::clamp(
      static_cast<int>(span * 2.2f + (span * span) * 0.015f), 6, 380);
  const int target = (span <= 1) ? randRange(rng, 1, 3) : (span == 2) ? randRange(rng, 2, 4)
                     : (span == 3) ? randRange(rng, 4, 8) : randRange(rng, std::max(6, hi - std::max(2, hi / 8)), hi);
  const int64_t maxRad = std::max<int64_t>(3, (span + 1) / 2);
  const int64_t side = maxRad * 2 + 1;
  std::vector<uint8_t> state(static_cast<size_t>(side * side), 0u); // 0=empty, 1=frontier, 2=occ
  auto at = [&](int64_t x, int64_t y) noexcept -> uint8_t & {
    return state[static_cast<size_t>((y + maxRad) * side + (x + maxRad))];
  };
  auto isOcc = [&](int64_t x, int64_t y) noexcept {
    return std::abs(x) <= maxRad && std::abs(y) <= maxRad &&
           state[static_cast<size_t>((y + maxRad) * side + (x + maxRad))] == 2u;
  };
  auto completes2x2Flat = [&](const StampCoord2D &p) noexcept {
    for (int64_t oy = -1; oy <= 0; ++oy)
      for (int64_t ox = -1; ox <= 0; ++ox) {
        int n = 0;
        for (int64_t dy = 0; dy <= 1; ++dy)
          for (int64_t dx = 0; dx <= 1; ++dx)
            if (const int64_t qx = p.x + ox + dx, qy = p.y + oy + dy; (qx == p.x && qy == p.y) || isOcc(qx, qy)) ++n;
        if (n == 4) return true;
      }
    return false;
  };
  auto countAdjFlat = [&](const StampCoord2D &p, bool diag) noexcept {
    int hits = 0;
    for (size_t i = diag ? 1u : 0u; i < 8u; i += 2u) if (isOcc(p.x + kDirs8[i].x, p.y + kDirs8[i].y)) ++hits;
    return hits;
  };
  std::vector<StampCoord2D> rel{{0, 0}}, frontier;
  at(0, 0) = 2u;
  auto pushNeighbors = [&](const StampCoord2D &v) {
    for (const auto &d : kDirs8)
      if (const StampCoord2D c{v.x + d.x, v.y + d.y};
          std::abs(c.x) <= maxRad && std::abs(c.y) <= maxRad && at(c.x, c.y) == 0u) {
        at(c.x, c.y) = 1u; frontier.push_back(c);
      }
  };
  pushNeighbors({0, 0});
  std::vector<int> weights;
  while (static_cast<int>(rel.size()) < target && !frontier.empty()) {
    weights.clear(); weights.reserve(frontier.size());
    int totalW = 0;
    for (const auto &c : frontier) {
      const int card = countAdjFlat(c, false), diag = countAdjFlat(c, true);
      int w = 4;
      if (!completes2x2Flat(c)) w = (diag > 0 && card == 0) ? ((diag >= 3) ? 28 : 62) : (card == 1 ? ((diag == 1) ? 40 : 30) : 8);
      weights.push_back(w); totalW += w;
    }
    const size_t pick = pickWeighted(rng, weights, totalW);
    const StampCoord2D chosen = frontier[pick];
    frontier[pick] = frontier.back(); frontier.pop_back();
    rel.push_back(chosen); at(chosen.x, chosen.y) = 2u;
    pushNeighbors(chosen);
  }
  return rel;
}

std::vector<StampCoord2D> generateBranchingVeinOffsets(int span, std::mt19937 &rng) {
  const int64_t maxRad = std::max<int64_t>(3, (span + 1) / 2);
  const int spineLen = (span <= 1) ? 3 : (span == 2) ? 5 : (span == 3) ? 7 : std::clamp(span * 2, 8, 160);
  const int dir = randRange(rng, 0, 3) * 2 + (randRange(rng, 0, 99) < 70 ? 1 : 0);
  std::vector<StampCoord2D> rel{{0, 0}}; std::vector<std::pair<StampCoord2D, int>> spine{{{0, 0}, dir}}; std::set<StampCoord2D> occ{{0, 0}};
  auto walk = [&](StampCoord2D cur, int curDir, int steps, bool toSpine) {
    static constexpr std::array<std::pair<int, int>, 5> kTurns{{{0, 55}, {1, 22}, {-1, 22}, {2, 6}, {-2, 6}}};
    for (int s = 0; s < steps; ++s) {
      std::array<StampCoord2D, 5> cands{}; std::array<int, 5> dirs{}, weights{};
      size_t count = 0; int totalW = 0;
      for (const auto &[delta, baseW] : kTurns) {
        const int nd = (curDir + delta + 8) & 7;
        const StampCoord2D nxt{cur.x + kDirs8[nd].x, cur.y + kDirs8[nd].y};
        if (std::abs(nxt.x) > maxRad || std::abs(nxt.y) > maxRad || occ.contains(nxt) || completes2x2(occ, nxt)) continue;
        const int w = (countAdj(occ, nxt, false) <= 1) ? baseW : std::max(1, baseW / 5);
        cands[count] = nxt; dirs[count] = nd; weights[count] = w; totalW += w; ++count;
      }
      if (count == 0 || totalW <= 0) break;
      const size_t pick = pickWeighted(rng, std::span<const int>(weights.data(), count), totalW);
      cur = cands[pick]; curDir = dirs[pick]; rel.push_back(cur); occ.insert(cur);
      if (toSpine) spine.emplace_back(cur, curDir);
    }
  };
  walk({0, 0}, dir, spineLen - 1, true);
  if (spine.size() >= 3) {
    const int forks = (span >= 30) ? randRange(rng, 3, 6) : (span >= 14) ? randRange(rng, 2, 4) : (spine.size() >= 6 ? randRange(rng, 1, 2) : 1);
    const int maxFork = std::clamp(span / 2 + 2, 2, 28);
    int sign = (randRange(rng, 0, 1) == 0) ? 1 : -1;
    for (int f = 0; f < forks; ++f) {
      const size_t idx = static_cast<size_t>(randRange(rng, 1, static_cast<int>(spine.size()) - 2));
      walk(spine[idx].first, (spine[idx].second + randRange(rng, 1, 2) * sign + 8) & 7, randRange(rng, 2, maxFork), false);
      sign = -sign;
    }
  }
  return rel;
}

template <typename EraseFn>
TileDiffList eraseOverFootprint(const Domain::ChunkedMap &baseMap, std::span<const Domain::Position> positions,
                                bool full4x4, EraseFn &&eraseTile) {
  if (positions.empty()) return {};
  std::vector<Domain::Position> targets;
  targets.reserve(positions.size() * (full4x4 ? 16u : 12u));
  static constexpr std::array<StampCoord2D, 12> kDiamond{{
      {-1, -1}, {0, -1}, {-1, 0}, {0, 0}, {-1, -2}, {0, -2}, {-2, -1}, {-2, 0}, {1, -1}, {1, 0}, {-1, 1}, {0, 1}}};
  auto tryPush = [&](int64_t tx, int64_t ty, int16_t z) {
    if (isStampInBounds(baseMap, tx, ty, z)) targets.emplace_back(static_cast<int32_t>(tx), static_cast<int32_t>(ty), z);
  };
  for (const auto &p : positions) {
    if (full4x4) {
      for (int64_t dy = -2; dy <= 1; ++dy)
        for (int64_t dx = -2; dx <= 1; ++dx) tryPush(static_cast<int64_t>(p.x) + dx, static_cast<int64_t>(p.y) + dy, p.z);
    } else {
      for (const auto &q : kDiamond) tryPush(static_cast<int64_t>(p.x) + q.x, static_cast<int64_t>(p.y) + q.y, p.z);
    }
  }
  targets = Utils::dedupeAndSortPositions(std::move(targets));
  TileDiffList diffs; diffs.reserve(targets.size());
  for (const auto &pos : targets) {
    const Domain::Tile *before = baseMap.getTile(pos);
    if (!before) continue;
    auto tile = before->clone();
    eraseTile(*tile);
    if (tile && Domain::canPruneEmptyTile(baseMap, *tile)) tile.reset();
    if (!tile && Domain::hasMapMetadataAt(baseMap, pos)) tile = std::make_unique<Domain::Tile>(pos);
    if (tile && before->hasSameState(tile.get())) continue;
    diffs.push_back(TileDiff{.position = pos, .after = std::move(tile)});
  }
  return diffs;
}

struct EdgeMaskSpec { EdgeType edge; uint8_t cleanMask; uint8_t sharpMask; };
constexpr std::array<EdgeMaskSpec, 12> kEdgeMaskSpecs{{
    {EdgeType::N, 0x03u, 0x0Bu},   {EdgeType::E, 0x0Au, 0x07u},
    {EdgeType::S, 0x0Cu, 0x0Eu},   {EdgeType::W, 0x05u, 0x0Du},
    {EdgeType::CNW, 0x01u, 0x10u}, {EdgeType::CNE, 0x02u, 0x20u},
    {EdgeType::CSW, 0x04u, 0x40u}, {EdgeType::CSE, 0x08u, 0x80u},
    {EdgeType::DNW, 0x07u, 0x09u}, {EdgeType::DNE, 0x0Bu, 0x03u},
    {EdgeType::DSW, 0x0Du, 0x0Cu}, {EdgeType::DSE, 0x0Eu, 0x06u},
}};

template <typename GetItemsFn>
[[nodiscard]] uint8_t decodeMaskFromTile(const Domain::Tile &tile, bool sharpJagged,
                                         const GetItemsFn &getItems) noexcept {
  uint8_t mask = 0u;
  for (const auto &item : tile.getItems()) {
    if (!item) continue;
    const uint32_t sid = item->getServerId();
    for (const auto &spec : kEdgeMaskSpecs) {
      for (const auto &[id, _] : getItems(spec.edge)) {
        if (static_cast<uint32_t>(id) == sid) {
          mask |= sharpJagged ? spec.sharpMask : spec.cleanMask;
          break;
        }
      }
    }
  }
  return mask;
}

} // namespace

ResolvedDualGridBorder resolveDualGridBorderBlockEx(const Brushes::GroundBrush &brush) noexcept {
  const auto &rules = brush.getBorderRules();
  for (const auto &r : rules)
    if (r.outer && !r.targetNone && (r.normalizedTargetName.empty() || r.normalizedTargetName == "all") && hasAll4Diags(r.block))
      return {&r.block, false};
  for (const auto &r : rules) if (r.outer && hasAll4Diags(r.block)) return {&r.block, false};
  for (const auto &r : rules) if (!r.outer && hasAll4Diags(r.block)) return {&r.block, true};
  if (const auto &opt = brush.getOptionalBorder(); opt && hasAll4Diags(*opt)) return {&*opt, false};
  for (const auto &r : rules) if (r.outer && hasAnyDiag(r.block)) return {&r.block, false};
  return {nullptr, false};
}

const Brushes::BorderBlock *resolveDualGridBorderBlock(const Brushes::GroundBrush &brush) noexcept {
  return resolveDualGridBorderBlockEx(brush).block;
}

bool is25DCliffGroundBrush(const Brushes::GroundBrush &brush) noexcept {
  bool hasOuter = false, hasInner = false;
  for (const auto &r : brush.getBorderRules()) {
    if (r.targetNone || (!r.normalizedTargetName.empty() && r.normalizedTargetName != "all")) continue;
    if (r.outer) hasOuter = true;
    else {
      hasInner = true;
      if (!r.block.hasItemsFor(EdgeType::N) || !r.block.hasItemsFor(EdgeType::E) ||
          !r.block.hasItemsFor(EdgeType::S) || !r.block.hasItemsFor(EdgeType::W)) return true;
    }
  }
  return hasOuter && hasInner;
}

bool supportsDualGridCarpet(const Brushes::CarpetBrush &brush) noexcept {
  return !brush.getItemsForEdge(EdgeType::DNW).empty() && !brush.getItemsForEdge(EdgeType::DNE).empty() &&
         !brush.getItemsForEdge(EdgeType::DSW).empty() && !brush.getItemsForEdge(EdgeType::DSE).empty();
}

bool supportsDualGridBorder(const Brushes::BorderBrush &brush) noexcept {
  const auto &byEdge = brush.getItemsByEdge();
  return !byEdge[static_cast<size_t>(EdgeType::DNW)].empty() &&
         !byEdge[static_cast<size_t>(EdgeType::DNE)].empty() &&
         !byEdge[static_cast<size_t>(EdgeType::DSW)].empty() &&
         !byEdge[static_cast<size_t>(EdgeType::DSE)].empty();
}

uint8_t decodeTileBorderMask(const Domain::Tile &tile, const Brushes::BorderBlock &block,
                             bool sharpJagged) noexcept {
  return decodeMaskFromTile(tile, sharpJagged,
                            [&block](EdgeType e) -> const auto & { return block.getItems(e); });
}

uint8_t decodeTileCarpetMask(const Domain::Tile &tile, const Brushes::CarpetBrush &brush,
                             bool sharpJagged) noexcept {
  return decodeMaskFromTile(tile, sharpJagged,
                            [&brush](EdgeType e) -> const auto & { return brush.getItemsForEdge(e); });
}

uint8_t decodeTileBorderBrushMask(const Domain::Tile &tile,
                                  const Brushes::BorderBrush &brush,
                                  bool sharpJagged) noexcept {
  uint8_t mask = 0u;
  for (const auto &item : tile.getItems()) {
    if (!item || !brush.ownsItem(item.get())) {
      continue;
    }
    const auto edge =
        brush.findEdgeForItem(static_cast<uint16_t>(item->getServerId()));
    if (!edge) {
      continue;
    }
    for (const auto &spec : kEdgeMaskSpecs) {
      if (spec.edge == *edge) {
        mask |= sharpJagged ? spec.sharpMask : spec.cleanMask;
        break;
      }
    }
  }
  return mask;
}

std::vector<Domain::Position> generateBorderArtStampVertices(
    const Domain::Position &anchor, std::span<const Domain::Position> footprint, uint32_t seed, ::MapEditor::Brushes::BorderArtStampPattern pattern) {
  const int span = computeSpan(footprint);
  uint32_t rngSeed = Utils::kFnvOffsetBasis;
  Utils::mixSeed(rngSeed, seed); Utils::mixSeed(rngSeed, static_cast<uint32_t>(span)); Utils::mixSeed(rngSeed, static_cast<uint32_t>(pattern));
  std::mt19937 rng(rngSeed);
  const auto offsets = (pattern == ::MapEditor::Brushes::BorderArtStampPattern::BranchingVein)
                           ? generateBranchingVeinOffsets(span, rng) : generateMicroPatchOffsets(span, rng);
  std::vector<Domain::Position> result; result.reserve(offsets.size());
  for (const auto &o : offsets)
    if (const int64_t wx = static_cast<int64_t>(anchor.x) + o.x, wy = static_cast<int64_t>(anchor.y) + o.y; fitsStampInt32(wx) && fitsStampInt32(wy))
      result.emplace_back(static_cast<int32_t>(wx), static_cast<int32_t>(wy), anchor.z);
  return result;
}

TileDiffList planDualGridBorderArtErase(const Domain::ChunkedMap &baseMap, const Brushes::GroundBrush &brush,
                                        std::span<const Domain::Position> positions, bool is25DCliff) {
  return eraseOverFootprint(baseMap, positions, is25DCliff, [&brush](Domain::Tile &tile) { brush.eraseFromTile(tile); });
}

TileDiffList planDualGridCarpetArtErase(const Domain::ChunkedMap &baseMap, const Brushes::CarpetBrush &brush,
                                        std::span<const Domain::Position> positions) {
  return eraseOverFootprint(baseMap, positions, false, [&brush](Domain::Tile &tile) { brush.eraseFromTile(tile); });
}

TileDiffList planDualGridBorderBrushArtErase(const Domain::ChunkedMap &baseMap,
                                             const Brushes::BorderBrush &brush,
                                             std::span<const Domain::Position> positions) {
  return eraseOverFootprint(baseMap, positions, false, [&brush](Domain::Tile &tile) { brush.eraseFromTile(tile); });
}

} // namespace MapEditor::Services::Autoborder
