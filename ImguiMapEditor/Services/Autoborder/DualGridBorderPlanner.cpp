#include "Services/Autoborder/DualGridBorderPlanner.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Helpers/AlignedBrushHelpers.h"
#include "Brushes/Helpers/BorderOwnershipHelpers.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/BrushUtils.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Core/BrushId.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Domain/TilePrunePolicy.h"
#include "Services/Autoborder/AutoborderResolvers.h"
#include "Services/Autoborder/StructureBarrierFilter.h"
#include "Services/BrushSettingsService.h"
#include "Utils/HashUtils.h"
#include "Utils/PositionUtils.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <random>
#include <set>
#include <unordered_map>
#include <utility>

namespace MapEditor::Services::Autoborder {
namespace {

using Brushes::EdgeType;
constexpr uint8_t kEdgeN = 1u, kEdgeE = 2u, kEdgeS = 4u, kEdgeW = 8u;
constexpr uint8_t kCornerNW = 1u, kCornerNE = 2u, kCornerSW = 4u, kCornerSE = 8u;
constexpr std::array<std::pair<int64_t, int64_t>, 4> kCardOffsets{{{0, -1}, {0, 1}, {-1, 0}, {1, 0}}};

struct Coord2D {
  int64_t x = 0, y = 0;
  [[nodiscard]] bool operator==(const Coord2D &) const noexcept = default;
  [[nodiscard]] bool operator<(const Coord2D &o) const noexcept { return (x != o.x) ? (x < o.x) : (y < o.y); }
};
struct Coord2DHash {
  [[nodiscard]] size_t operator()(const Coord2D &c) const noexcept {
    uint64_t h = static_cast<uint64_t>(c.x) * 0x9E3779B97F4A7C15ULL;
    h ^= static_cast<uint64_t>(c.y) * 0xBF58476D1CE4E5B9ULL + (h >> 27);
    return static_cast<size_t>(h ^ (h >> 31));
  }
};
struct TileArtPlan {
  bool solidGround = false, clearOwnBorders = false;
  bool placeGroundWithBorders = false, keepGroundWithBorders = false;
  std::array<EdgeType, 4> edges{EdgeType::None, EdgeType::None, EdgeType::None, EdgeType::None};
  uint8_t edgeCount = 0;
  void add(EdgeType e) noexcept { if (e != EdgeType::None && edgeCount < edges.size()) edges[edgeCount++] = e; }
};
struct PlannedEntry {
  Domain::Position pos; TileArtPlan plan; uint8_t rawMask = 0u; bool isExteriorFrame = false;
};

[[nodiscard]] int64_t floorDiv2(int64_t v) noexcept { return (v >= 0) ? (v / 2) : -((1 - v) / 2); }
[[nodiscard]] bool fitsInt32(int64_t v) noexcept { return v >= std::numeric_limits<int32_t>::min() && v <= std::numeric_limits<int32_t>::max(); }
[[nodiscard]] bool isInBounds(const Domain::ChunkedMap &map, int64_t tx, int64_t ty, int16_t z) noexcept {
  if (z < Config::Map::MIN_FLOOR || z > Config::Map::MAX_FLOOR || !fitsInt32(tx) || !fitsInt32(ty)) return false;
  const uint16_t w = map.getWidth(), h = map.getHeight();
  return (w == 0 || h == 0) || (tx >= 0 && ty >= 0 && tx < static_cast<int64_t>(w) && ty < static_cast<int64_t>(h));
}
[[nodiscard]] uint32_t makeTileSeed(uint32_t seed, const Domain::Position &pos, int64_t refX, int64_t refY) noexcept {
  uint32_t s = Utils::kFnvOffsetBasis;
  Utils::mixSeed(s, seed); Utils::mixSeed(s, static_cast<uint32_t>(static_cast<int64_t>(pos.x) - refX));
  Utils::mixSeed(s, static_cast<uint32_t>(static_cast<int64_t>(pos.y) - refY)); Utils::mixSeed(s, static_cast<uint32_t>(pos.z));
  return s;
}
void stripAllBorderItems(Domain::Tile &tile, const Brushes::GroundBrush &brush, const Brushes::BrushRegistry *reg) {
  tile.removeItemsIf([&brush, reg](const Domain::Item *it) {
    if (!it) return false;
    const auto sid = static_cast<uint16_t>(it->getServerId());
    return (reg && reg->isRegisteredBorderItem(sid)) || brush.isBorderItem(sid);
  });
}
[[nodiscard]] std::vector<Domain::Position> resolveInputVertices(
    std::span<const Domain::Position> positions, const ::MapEditor::Brushes::AutoborderExperimentalConfig &expCfg, uint32_t seed) {
  if (positions.empty()) return {};
  int64_t minX = positions.front().x, maxX = minX, minY = positions.front().y, maxY = minY;
  for (const auto &p : positions) {
    minX = std::min<int64_t>(minX, p.x); maxX = std::max<int64_t>(maxX, p.x);
    minY = std::min<int64_t>(minY, p.y); maxY = std::max<int64_t>(maxY, p.y);
  }
  const Domain::Position anchor{static_cast<int32_t>(floorDiv2(minX + maxX)),
                                static_cast<int32_t>(floorDiv2(minY + maxY)), positions.front().z};
  return generateBorderArtStampVertices(anchor, positions, seed, expCfg.border_art_stamp_pattern);
}
[[nodiscard]] Brushes::DrawContext makeLocalCtx(
    const Brushes::DrawContext &base, std::mt19937 &rng, const Brushes::IBrush *brush,
    const ::MapEditor::Brushes::AutoborderExperimentalConfig *expCfg = nullptr, bool clearAlt = false) noexcept {
  Brushes::DrawContext c = base; c.rng = &rng;
  if (clearAlt) { c.modifiers &= ~Brushes::Modifiers::Alt; c.altReplace = nullptr; }
  if (expCfg) { c.experimentalConfig = expCfg; c.activeStrokeBrush = brush; }
  if (c.ownerBrushId == Core::InvalidBrushId && c.brushRegistry) c.ownerBrushId = c.brushRegistry->getBrushId(brush);
  return c;
}

template <typename HasEdgeFn>
void addCorners(TileArtPlan &plan, uint8_t cm, const HasEdgeFn &hasEdge, bool noStacked = false) noexcept {
  auto tryAdd = [&](uint8_t bit, EdgeType e) {
    if ((cm & bit) && hasEdge(e) && (!noStacked || plan.edgeCount == 0)) plan.add(e);
  };
  tryAdd(kCornerNW, EdgeType::CNW); tryAdd(kCornerNE, EdgeType::CNE);
  tryAdd(kCornerSW, EdgeType::CSW); tryAdd(kCornerSE, EdgeType::CSE);
}

template <typename HasEdgeFn>
TileArtPlan resolveSharpJaggedPlan(uint8_t packedMask, bool allowCore, const HasEdgeFn &hasEdge) noexcept {
  TileArtPlan plan;
  const uint8_t edgeMask = packedMask & 0x0Fu, cornerMask = static_cast<uint8_t>((packedMask >> 4) & 0x0Fu);
  if (edgeMask == 0u) { addCorners(plan, cornerMask, hasEdge); return plan; }
  if (edgeMask == (kEdgeN | kEdgeE | kEdgeS | kEdgeW)) { plan.solidGround = allowCore; plan.clearOwnBorders = !allowCore; return plan; }
  using P = std::pair<EdgeType, EdgeType>;
  static constexpr std::array<P, 16> kTable{{
      {EdgeType::None, EdgeType::None}, {EdgeType::None, EdgeType::None}, {EdgeType::None, EdgeType::None}, {EdgeType::DNE, EdgeType::None},
      {EdgeType::None, EdgeType::None}, {EdgeType::None, EdgeType::None}, {EdgeType::DSE, EdgeType::None},  {EdgeType::DNE, EdgeType::DSE},
      {EdgeType::None, EdgeType::None}, {EdgeType::DNW, EdgeType::None}, {EdgeType::None, EdgeType::None}, {EdgeType::DNW, EdgeType::DNE},
      {EdgeType::DSW, EdgeType::None},  {EdgeType::DNW, EdgeType::DSW},   {EdgeType::DSW, EdgeType::DSE},   {EdgeType::None, EdgeType::None},
  }};
  const auto &[e1, e2] = kTable[edgeMask];
  plan.add(e1); plan.add(e2);
  static constexpr std::array<uint8_t, 16> kOpp{0, 0, 0, kCornerSW, 0, 0, kCornerNW, 0, 0, kCornerSE, 0, 0, kCornerNE, 0, 0, 0};
  if (const uint8_t opp = static_cast<uint8_t>(cornerMask & kOpp[edgeMask]); opp != 0u) addCorners(plan, opp, hasEdge);
  return plan;
}

template <typename HasEdgeFn>
TileArtPlan resolveClean45Plan(uint8_t mask, bool allowCore, const HasEdgeFn &hasEdge, bool noStacked) noexcept {
  TileArtPlan plan;
  auto edgeOrDiags = [&](EdgeType s, EdgeType d1, EdgeType d2) {
    if (hasEdge(s)) plan.add(s); else if (!noStacked) { plan.add(d1); plan.add(d2); }
  };
  switch (mask) {
  case (kCornerNW | kCornerNE | kCornerSW | kCornerSE): plan.solidGround = allowCore; plan.clearOwnBorders = !allowCore; break;
  case (kCornerNW | kCornerNE | kCornerSW): plan.add(EdgeType::DNW); break;
  case (kCornerNW | kCornerNE | kCornerSE): plan.add(EdgeType::DNE); break;
  case (kCornerNW | kCornerSW | kCornerSE): plan.add(EdgeType::DSW); break;
  case (kCornerNE | kCornerSW | kCornerSE): plan.add(EdgeType::DSE); break;
  case (kCornerNW | kCornerNE): edgeOrDiags(EdgeType::N, EdgeType::DNW, EdgeType::DNE); break;
  case (kCornerSW | kCornerSE): edgeOrDiags(EdgeType::S, EdgeType::DSW, EdgeType::DSE); break;
  case (kCornerNW | kCornerSW): edgeOrDiags(EdgeType::W, EdgeType::DNW, EdgeType::DSW); break;
  case (kCornerNE | kCornerSE): edgeOrDiags(EdgeType::E, EdgeType::DNE, EdgeType::DSE); break;
  case kCornerNW: case kCornerNE: case kCornerSW: case kCornerSE:
  case (kCornerNW | kCornerSE): case (kCornerNE | kCornerSW): addCorners(plan, mask, hasEdge, noStacked); break;
  default: break;
  }
  return plan;
}

void stampCorner(std::unordered_map<Coord2D, uint8_t, Coord2DHash> &masks, const Coord2D &c, unsigned shift) {
  masks[Coord2D{c.x, c.y}] |= static_cast<uint8_t>(kCornerNW << shift); masks[Coord2D{c.x - 1, c.y}] |= static_cast<uint8_t>(kCornerNE << shift);
  masks[Coord2D{c.x, c.y - 1}] |= static_cast<uint8_t>(kCornerSW << shift); masks[Coord2D{c.x - 1, c.y - 1}] |= static_cast<uint8_t>(kCornerSE << shift);
}

void eliminateClean45Saddles(std::set<Coord2D> &corners, std::unordered_map<Coord2D, uint8_t, Coord2DHash> &masks) {
  auto count4 = [&](const Coord2D &c) {
    int n = 0; for (const auto &[dx, dy] : kCardOffsets) if (corners.contains(Coord2D{c.x + dx, c.y + dy})) ++n;
    return n;
  };
  for (int pass = 0; pass < 64; ++pass) {
    std::vector<Coord2D> saddles;
    for (const auto &[coord, m] : masks) if (m == (kCornerNW | kCornerSE) || m == (kCornerNE | kCornerSW)) saddles.push_back(coord);
    if (saddles.empty()) break;
    std::sort(saddles.begin(), saddles.end());
    bool changed = false;
    for (const auto &coord : saddles) {
      const uint8_t m = masks[coord];
      if (m != (kCornerNW | kCornerSE) && m != (kCornerNE | kCornerSW)) continue;
      const Coord2D c1 = (m == (kCornerNW | kCornerSE)) ? Coord2D{coord.x + 1, coord.y} : coord;
      const Coord2D c2 = (m == (kCornerNW | kCornerSE)) ? Coord2D{coord.x, coord.y + 1} : Coord2D{coord.x + 1, coord.y + 1};
      if (const Coord2D chosen = (count4(c2) > count4(c1)) ? c2 : c1; corners.insert(chosen).second) { stampCorner(masks, chosen, 0u); changed = true; }
    }
    if (!changed) break;
  }
}

template <typename HasEdgeFn, typename DecodeFn, typename HasCoreFn>
[[nodiscard]] bool fusePlannedTile(
    const Domain::Tile *before, PlannedEntry &entry, bool sharpOuter, bool noStacked,
    bool effectiveInner, bool placeGroundUnderRim, bool allowCore,
    const HasEdgeFn &hasEdge, const DecodeFn &decodeExisting, const HasCoreFn &hasExistingCore) {
  if (!before) return true;
  if (!effectiveInner) {
    if (hasExistingCore(*before)) return true;
    if (const uint8_t ex = decodeExisting(*before, sharpOuter); ex != 0u) {
      entry.plan = sharpOuter ? resolveSharpJaggedPlan(static_cast<uint8_t>(ex | entry.rawMask), allowCore, hasEdge)
                              : resolveClean45Plan(static_cast<uint8_t>((ex | entry.rawMask) & 0x0Fu), allowCore, hasEdge, noStacked);
    }
    return true;
  }
  if (!placeGroundUnderRim && entry.isExteriorFrame) return decodeExisting(*before, false) == 0u;
  if (placeGroundUnderRim && !hasExistingCore(*before)) return true;
  const uint8_t ex = decodeExisting(*before, false);
  if (!placeGroundUnderRim && ex == 0u) return true;
  const uint8_t newRim = (entry.rawMask == 0x0Fu) ? 0u : static_cast<uint8_t>((~entry.rawMask) & 0x0Fu);
  if (const uint8_t merged = static_cast<uint8_t>(ex & newRim); merged == 0u) {
    if (placeGroundUnderRim && ex == 0u) return false;
    entry.plan = TileArtPlan{}; entry.plan.clearOwnBorders = true;
  } else {
    entry.plan = resolveClean45Plan(merged, false, hasEdge, noStacked);
    entry.plan.keepGroundWithBorders = placeGroundUnderRim;
  }
  return true;
}

template <typename HasEdgeFn, typename DecodeFn, typename HasCoreFn, typename ApplyFn>
TileDiffList executeDualGridPlan(
    const Domain::ChunkedMap &baseMap, const Brushes::IBrush &brush,
    std::span<const Domain::Position> vertices, uint32_t seed, const Brushes::DrawContext &ctx,
    bool isSharp, bool noStacked, bool effectiveInner, bool placeGroundUnderRim, bool allowCore,
    bool includeUnchangedPlanned, const HasEdgeFn &hasEdge, const DecodeFn &decodeExisting,
    const HasCoreFn &hasExistingCore, ApplyFn &&applyTile,
    std::optional<Domain::Position> anchorPos = std::nullopt,
    bool emitsSolidCore = true) {
  const int16_t z = vertices.front().z;
  const int64_t refX = vertices.front().x, refY = vertices.front().y;
  std::set<Coord2D> verts;
  for (const auto &v : vertices) if (v.z == z) verts.insert(Coord2D{v.x, v.y});
  if (verts.empty()) return {};

  const bool sharpOuter = !effectiveInner && isSharp && !noStacked;
  std::unordered_map<Coord2D, uint8_t, Coord2DHash> masks;
  std::set<Coord2D> corners;
  if (sharpOuter) {
    masks.reserve(verts.size() * 12);
    for (const auto &v : verts) {
      masks[Coord2D{v.x - 1, v.y - 1}] |= (kEdgeS | kEdgeE); masks[Coord2D{v.x, v.y - 1}] |= (kEdgeS | kEdgeW);
      masks[Coord2D{v.x - 1, v.y}] |= (kEdgeN | kEdgeE);     masks[Coord2D{v.x, v.y}] |= (kEdgeN | kEdgeW);
      for (const auto &[dx, dy] : kCardOffsets)
        if (const Coord2D c{v.x + dx, v.y + dy}; !verts.contains(c)) corners.insert(c);
    }
    for (const auto &c : corners) stampCorner(masks, c, 4u);
  } else {
    if (effectiveInner && isSharp && !noStacked) corners = verts;
    else {
      for (const auto &v : verts) {
        corners.insert(v);
        for (const auto &[dx, dy] : kCardOffsets) corners.insert(Coord2D{v.x + dx, v.y + dy});
      }
    }
    masks.reserve(corners.size() * 4);
    for (const auto &c : corners) stampCorner(masks, c, 0u);
    if (noStacked) eliminateClean45Saddles(corners, masks);
  }

  const bool invertedOuterFrame = effectiveInner && !placeGroundUnderRim;
  std::set<Coord2D> exteriorGround;
  std::vector<PlannedEntry> planned;
  planned.reserve(masks.size());
  for (const auto &[coord, mask] : masks) {
    if (!isInBounds(baseMap, coord.x, coord.y, z)) continue;
    TileArtPlan plan;
    if (effectiveInner) {
      if (mask == 0x0Fu) { plan.solidGround = (!invertedOuterFrame && allowCore); plan.clearOwnBorders = !plan.solidGround; }
      else if (mask != 0u) {
        const uint8_t invMask = static_cast<uint8_t>((~mask) & 0x0Fu);
        plan = resolveClean45Plan(invMask, false, hasEdge, noStacked);
        plan.placeGroundWithBorders = placeGroundUnderRim;
        if (invertedOuterFrame && allowCore) {
          auto markExt = [&](int64_t ex, int64_t ey) {
            if (const auto it = masks.find(Coord2D{ex, ey}); it == masks.end() || it->second == 0u) exteriorGround.insert(Coord2D{ex, ey});
          };
          if ((invMask & (kCornerNW | kCornerNE)) == (kCornerNW | kCornerNE)) markExt(coord.x, coord.y - 1);
          if ((invMask & (kCornerSW | kCornerSE)) == (kCornerSW | kCornerSE)) markExt(coord.x, coord.y + 1);
          if ((invMask & (kCornerNW | kCornerSW)) == (kCornerNW | kCornerSW)) markExt(coord.x - 1, coord.y);
          if ((invMask & (kCornerNE | kCornerSE)) == (kCornerNE | kCornerSE)) markExt(coord.x + 1, coord.y);
        }
      }
    } else {
      plan = sharpOuter ? resolveSharpJaggedPlan(mask, allowCore, hasEdge) : resolveClean45Plan(mask, allowCore, hasEdge, noStacked);
    }
    if (plan.solidGround || plan.edgeCount > 0 || plan.clearOwnBorders || plan.placeGroundWithBorders)
      planned.push_back({Domain::Position{static_cast<int32_t>(coord.x), static_cast<int32_t>(coord.y), z}, plan, mask, false});
  }
  for (const auto &ec : exteriorGround)
    if (isInBounds(baseMap, ec.x, ec.y, z))
      planned.push_back({Domain::Position{static_cast<int32_t>(ec.x), static_cast<int32_t>(ec.y), z}, TileArtPlan{.solidGround = true}, 0u, true});
  std::sort(planned.begin(), planned.end(), [](const auto &a, const auto &b) { return a.pos < b.pos; });
  if (ctx.protectWalls || ctx.protectMountains) {
    std::vector<Domain::Position> cands; cands.reserve(planned.size());
    for (const auto &e : planned) cands.push_back(e.pos);
    const Domain::Position barrierAnchor = anchorPos.value_or(vertices.front());
    auto allowed = filterProtectedPositions(baseMap, &brush, barrierAnchor, cands, ctx, ctx.protectWalls, ctx.protectMountains);
    std::sort(allowed.begin(), allowed.end());
    std::erase_if(planned, [&allowed](const PlannedEntry &e) { return !std::binary_search(allowed.begin(), allowed.end(), e.pos); });
  }

  const bool autoBorderFuse = !ctx.brushSettings || ctx.brushSettings->getAutoBorder();
  TileDiffList diffs; diffs.reserve(planned.size());
  for (auto &entry : planned) {
    const Domain::Tile *before = baseMap.getTile(entry.pos);
    const bool keepUnchanged =
        includeUnchangedPlanned &&
        (entry.plan.edgeCount > 0 || (emitsSolidCore && entry.plan.solidGround));
    if (autoBorderFuse && !fusePlannedTile(before, entry, sharpOuter, noStacked, effectiveInner, placeGroundUnderRim, allowCore, hasEdge, decodeExisting, hasExistingCore)) {
      if (keepUnchanged && before) diffs.push_back(TileDiff{.position = entry.pos, .after = before->clone()});
      continue;
    }
    auto tile = before ? before->clone() : std::make_unique<Domain::Tile>(entry.pos);
    std::mt19937 tileRng(makeTileSeed(seed, entry.pos, refX, refY));
    auto localCtx = makeLocalCtx(ctx, tileRng, &brush);
    applyTile(before, *tile, entry.plan, autoBorderFuse, tileRng, localCtx);
    if (tile && Domain::canPruneEmptyTile(baseMap, *tile)) tile.reset();
    if ((!before && !tile) || (!keepUnchanged && before && tile && before->hasSameState(tile.get()))) continue;
    diffs.push_back(TileDiff{.position = entry.pos, .after = std::move(tile)});
  }
  return diffs;
}

template <typename PickFn, typename AddFn>
void emitUniquePlanEdges(const TileArtPlan &plan, PickFn &&pickId, AddFn &&addItem) {
  std::array<uint16_t, 4> emitted{};
  uint8_t count = 0;
  for (uint8_t i = 0; i < plan.edgeCount; ++i) {
    const uint16_t sid = pickId(plan.edges[i]);
    if (sid == 0 || std::find(emitted.begin(), emitted.begin() + count, sid) != emitted.begin() + count) continue;
    if (count < emitted.size()) emitted[count++] = sid;
    addItem(sid);
  }
}

[[nodiscard]] bool tileOwnsGroundBrush(const Domain::Tile &tile, const Brushes::GroundBrush &brush, const Brushes::BrushRegistry *reg) {
  return tile.hasGround() && ((reg && Brushes::GroundBrush::resolveGroundBrush(*reg, tile) == &brush) || brush.ownsItem(tile.getGround()));
}
[[nodiscard]] bool tileHasOwnBorderItem(const Domain::Tile &tile, const Brushes::GroundBrush &brush) {
  for (const auto &it : tile.getItems()) if (it && brush.isBorderItem(static_cast<uint16_t>(it->getServerId()))) return true;
  return false;
}
[[nodiscard]] uint16_t pickCarpetItem(const Brushes::CarpetBrush &brush, EdgeType edge, std::mt19937 &rng) {
  return Brushes::Helpers::selectWeightedItem(brush.getItemsForEdge(edge), rng);
}
[[nodiscard]] uint16_t pickBorderItem(const Brushes::BorderBrush &brush, EdgeType edge, std::mt19937 &rng) {
  const auto edgeIdx = static_cast<size_t>(edge);
  if (edgeIdx >= Brushes::BorderBrush::kEdgeTypeCount) return 0;
  return Brushes::Helpers::selectWeightedItem(brush.getItemsByEdge()[edgeIdx], rng);
}
[[nodiscard]] bool tileHasCarpetCenter(const Domain::Tile &tile, const Brushes::CarpetBrush &brush) {
  const auto &centers = brush.getItemsForEdge(EdgeType::Center);
  for (const auto &it : tile.getItems())
    if (it) for (const auto &[cid, _] : centers) if (cid == static_cast<uint16_t>(it->getServerId())) return true;
  return false;
}

TileDiffList plan25DCliffBorderArt(
    const Domain::ChunkedMap &baseMap, const Brushes::GroundBrush &brush, std::span<const Domain::Position> vertices,
    const ::MapEditor::Brushes::AutoborderExperimentalConfig &expCfg, const Brushes::DrawContext &ctx, uint32_t seed,
    bool includeUnchangedPlanned, std::optional<Domain::Position> anchorPos = std::nullopt) {
  const int16_t z = vertices.front().z;
  const int64_t refX = vertices.front().x, refY = vertices.front().y;
  std::vector<Domain::Position> footprint; footprint.reserve(vertices.size() * 4);
  static constexpr std::array<Coord2D, 4> kQuad{{{-1, -1}, {0, -1}, {-1, 0}, {0, 0}}};
  for (const auto &v : vertices)
    if (v.z == z) for (const auto &q : kQuad)
      if (const int64_t tx = static_cast<int64_t>(v.x) + q.x, ty = static_cast<int64_t>(v.y) + q.y; isInBounds(baseMap, tx, ty, z))
        footprint.emplace_back(static_cast<int32_t>(tx), static_cast<int32_t>(ty), z);
  footprint = Utils::dedupeAndSortPositions(std::move(footprint));
  if (footprint.empty()) return {};
  auto filterBounds = [&baseMap](std::vector<Domain::Position> pts) {
    std::erase_if(pts, [&baseMap](const Domain::Position &p) { return !isInBounds(baseMap, p.x, p.y, p.z); });
    return pts;
  };
  const bool autoBorderFuse = !ctx.brushSettings || ctx.brushSettings->getAutoBorder();
  const Domain::Position barrierAnchor = anchorPos.value_or(vertices.front());
  if (ctx.protectWalls) {
    footprint = filterProtectedPositions(baseMap, &brush, barrierAnchor, footprint, ctx, true, false);
    if (footprint.empty()) return {};
  }
  auto affected = autoBorderFuse ? filterBounds(expandByOne(footprint)) : footprint;
  if (ctx.protectWalls) {
    affected = filterProtectedAffectedPositions(baseMap, &brush, barrierAnchor, affected, ctx, true, false);
    if (affected.empty()) return {};
  }
  Domain::ChunkedMap scratchMap;
  for (const auto &p : (autoBorderFuse ? filterBounds(expandByOne(affected)) : affected))
    if (const auto *t = baseMap.getTile(p)) scratchMap.setTile(p, t->clone());
  for (const auto &pos : footprint) {
    std::mt19937 rng(makeTileSeed(seed, pos, refX, refY));
    const auto localCtx = makeLocalCtx(ctx, rng, &brush, &expCfg, true);
    if (auto *tile = scratchMap.getOrCreateTile(pos)) { stripAllBorderItems(*tile, brush, localCtx.brushRegistry); brush.placeGroundTile(*tile, localCtx); }
  }
  if (autoBorderFuse) for (const auto &pos : affected) { std::mt19937 rng(makeTileSeed(seed, pos, refX, refY)); brush.rebuildTile(scratchMap, pos, makeLocalCtx(ctx, rng, &brush, &expCfg, true)); }
  TileDiffList diffs; diffs.reserve(affected.size());
  for (const auto &pos : affected) {
    const auto *before = baseMap.getTile(pos), *after = scratchMap.getTile(pos);
    if (before && !after && Domain::hasMapMetadataAt(baseMap, pos)) after = scratchMap.getOrCreateTile(pos);
    if (after && Domain::canPruneEmptyTile(baseMap, *after)) after = nullptr;
    const bool inFp = includeUnchangedPlanned && std::binary_search(footprint.begin(), footprint.end(), pos);
    if ((!before && !after) || (!inFp && before && after && before->hasSameState(after))) continue;
    diffs.push_back(TileDiff{.position = pos, .after = after ? after->clone() : nullptr});
  }
  return diffs;
}

void rebuildStrippedForeignBorders(
    const Domain::ChunkedMap &baseMap, const Brushes::DrawContext &ctx,
    uint32_t seed, bool includeUnchangedPlanned,
    const std::vector<Domain::Position> &replaceSeedPositions,
    const std::vector<const Brushes::BorderBrush *> &strippedForeignBorders,
    TileDiffList &diffs) {
  auto affected = expandByOne(replaceSeedPositions);
  const auto baseAffected = affected;
  for (const auto *fb : strippedForeignBorders) {
    auto expanded = baseAffected;
    fb->expandStraightRunAffected(baseMap, expanded);
    affected.insert(affected.end(), expanded.begin(), expanded.end());
  }
  affected = Utils::dedupeAndSortPositions(std::move(affected));
  std::erase_if(affected, [&baseMap](const Domain::Position &p) {
    return !isInBounds(baseMap, p.x, p.y, p.z);
  });
  if (affected.empty()) {
    return;
  }

  const auto readPositions = expandByOne(expandByOne(affected));
  Domain::ChunkedMap scratchMap;
  for (const auto &pos : readPositions) {
    if (const auto *t = baseMap.getTile(pos)) {
      scratchMap.setTile(pos, t->clone());
    }
  }
  for (const auto &d : diffs) {
    if (d.after) {
      scratchMap.setTile(d.position, d.after->clone());
    } else {
      scratchMap.removeTile(d.position);
    }
  }

  std::mt19937 rebuildRng(seed != 0u ? seed : Utils::kFnvOffsetBasis);
  Brushes::DrawContext rebuildCtx = ctx;
  rebuildCtx.rng = &rebuildRng;
  rebuildCtx.modifiers &= ~Brushes::Modifiers::Alt;
  for (const auto *fb : strippedForeignBorders) {
    fb->rebuildTilesSimultaneous(scratchMap, affected, &rebuildRng, &rebuildCtx,
                                 {});
  }

  std::unordered_map<Domain::Position, size_t> diffIndex;
  diffIndex.reserve(diffs.size());
  for (size_t i = 0; i < diffs.size(); ++i) {
    diffIndex.emplace(diffs[i].position, i);
  }
  std::vector<uint8_t> removeDiff(diffs.size(), 0u);
  bool anyRemoved = false;

  for (const auto &pos : affected) {
    const auto *before = baseMap.getTile(pos);
    const auto *after = scratchMap.getTile(pos);
    if (before && !after && Domain::hasMapMetadataAt(baseMap, pos)) {
      after = scratchMap.getOrCreateTile(pos);
    }
    if (after && Domain::canPruneEmptyTile(baseMap, *after)) {
      after = nullptr;
    }
    const bool unchanged =
        (before == nullptr && after == nullptr) ||
        (before != nullptr && after != nullptr && before->hasSameState(after));
    if (const auto it = diffIndex.find(pos); it != diffIndex.end()) {
      if ((!before && !after) || (unchanged && !includeUnchangedPlanned)) {
        removeDiff[it->second] = 1u;
        anyRemoved = true;
      } else {
        diffs[it->second].after = after ? after->clone() : nullptr;
      }
    } else if (!unchanged) {
      diffs.push_back(
          TileDiff{.position = pos, .after = after ? after->clone() : nullptr});
    }
  }

  if (anyRemoved) {
    size_t writeIdx = 0;
    for (size_t i = 0; i < diffs.size(); ++i) {
      if (i < removeDiff.size() && removeDiff[i] != 0u) {
        continue;
      }
      if (writeIdx != i) {
        diffs[writeIdx] = std::move(diffs[i]);
      }
      ++writeIdx;
    }
    diffs.resize(writeIdx);
  }

  std::sort(diffs.begin(), diffs.end(),
            [](const TileDiff &a, const TileDiff &b) {
              return a.position < b.position;
            });
}

} // namespace

bool supportsDualGridBrush(const Brushes::IBrush *brush) noexcept {
  if (!brush) {
    return false;
  }
  switch (brush->getType()) {
  case Brushes::BrushType::Ground:
    return true;
  case Brushes::BrushType::Carpet: {
    const auto *cb = Brushes::asBrush<Brushes::CarpetBrush>(brush);
    return cb != nullptr && supportsDualGridCarpet(*cb);
  }
  case Brushes::BrushType::Border: {
    const auto *bb = Brushes::asBrush<Brushes::BorderBrush>(brush);
    return bb != nullptr && supportsDualGridBorder(*bb);
  }
  default:
    return false;
  }
}

TileDiffList planDualGridBorderArtFromVertices(
    const Domain::ChunkedMap &baseMap, const Brushes::GroundBrush &brush, std::span<const Domain::Position> vertices,
    const ::MapEditor::Brushes::AutoborderExperimentalConfig &expCfg, const Brushes::DrawContext &ctx, uint32_t seed,
    bool includeUnchangedPlanned, std::optional<Domain::Position> anchorPos) {
  if (vertices.empty()) return {};
  if (is25DCliffGroundBrush(brush)) return plan25DCliffBorderArt(baseMap, brush, vertices, expCfg, ctx, seed, includeUnchangedPlanned, anchorPos);
  const auto resolved = resolveDualGridBorderBlockEx(brush);
  if (!resolved.block) return {};
  const auto *block = resolved.block;
  const bool isSharp = (expCfg.border_art_edge_style == ::MapEditor::Brushes::BorderArtEdgeStyle::SharpJagged);
  const bool effectiveInner = (resolved.isInner != expCfg.border_art_invert_inner_outer);
  const bool placeGroundUnderRim = (resolved.isInner && effectiveInner);
  return executeDualGridPlan(
      baseMap, brush, vertices, seed, ctx, isSharp, expCfg.border_art_no_stacked_diagonals, effectiveInner,
      placeGroundUnderRim, expCfg.border_art_allow_ground_core, includeUnchangedPlanned,
      [block](EdgeType e) noexcept { return block->hasItemsFor(e); },
      [block](const Domain::Tile &t, bool sj) noexcept { return decodeTileBorderMask(t, *block, sj); },
      [&brush, reg = ctx.brushRegistry](const Domain::Tile &t) { return tileOwnsGroundBrush(t, brush, reg); },
      [&brush, block, effectiveInner](const Domain::Tile *before, Domain::Tile &tile, const TileArtPlan &plan,
                                      bool autoBorderFuse, std::mt19937 &rng, Brushes::DrawContext &localCtx) {
        auto stripOwn = [&]() { tile.removeItemsIf([&brush](const Domain::Item *it) { return it && brush.isBorderItem(static_cast<uint16_t>(it->getServerId())); }); };
        auto emitEdges = [&]() {
          emitUniquePlanEdges(plan, [block, &rng](EdgeType e) -> uint16_t { return block->hasItemsFor(e) ? static_cast<uint16_t>(block->getRandomItem(e, rng)) : 0u; },
              [&tile, &localCtx](uint16_t sid) {
                if (auto item = Brushes::Types::createTypedItem(localCtx, sid)) {
                  const auto *t = item->getType();
                  if (t && t->isGround() && localCtx.brushRegistry) {
                    if (auto *g = tile.getGround(); g && !g->isInvalidOtbmItem()) {
                      if (const uint16_t base = Brushes::GroundBrush::resolveBorderBaseGroundId(*localCtx.brushRegistry, sid);
                          base != 0 && (g->getServerId() == base || Brushes::GroundBrush::resolveBorderBaseGroundId(*localCtx.brushRegistry, g) == base)) {
                        g->setServerId(sid); g->setType(t); g->setClientId(t->client_id); tile.markDirty(); return;
                      }
                    }
                  }
                  Brushes::Helpers::insertItemRespectingProps(
                      tile, std::move(item),
                      Brushes::Helpers::AlignedInsertLayer::Border,
                      localCtx.brushRegistry);
                }
              });
        };
        if (plan.solidGround) { stripAllBorderItems(tile, brush, localCtx.brushRegistry); localCtx.modifiers &= ~Brushes::Modifiers::Alt; localCtx.altReplace = nullptr; brush.placeGroundTile(tile, localCtx); }
        else if (plan.clearOwnBorders) { stripOwn(); }
        else if (plan.keepGroundWithBorders) { stripOwn(); emitEdges(); }
        else if (effectiveInner && plan.placeGroundWithBorders) {
          if (!autoBorderFuse || !(before && tileOwnsGroundBrush(*before, brush, localCtx.brushRegistry) && !tileHasOwnBorderItem(*before, brush))) {
            stripAllBorderItems(tile, brush, localCtx.brushRegistry); localCtx.modifiers &= ~Brushes::Modifiers::Alt; localCtx.altReplace = nullptr; brush.placeGroundTile(tile, localCtx); emitEdges();
          }
        } else { stripOwn(); if (!autoBorderFuse || !(before && tileOwnsGroundBrush(*before, brush, localCtx.brushRegistry))) emitEdges(); }
      }, anchorPos);
}

TileDiffList planDualGridBorderArt(
    const Domain::ChunkedMap &baseMap, const Brushes::GroundBrush &brush, std::span<const Domain::Position> positions,
    const ::MapEditor::Brushes::AutoborderExperimentalConfig &expCfg, const Brushes::DrawContext &ctx, uint32_t seed,
    bool includeUnchangedPlanned, std::optional<Domain::Position> anchorPos) {
  const auto verts = resolveInputVertices(positions, expCfg, seed);
  return verts.empty() ? TileDiffList{} : planDualGridBorderArtFromVertices(baseMap, brush, verts, expCfg, ctx, seed, includeUnchangedPlanned, anchorPos);
}

TileDiffList planDualGridCarpetArtFromVertices(
    const Domain::ChunkedMap &baseMap, const Brushes::CarpetBrush &brush, std::span<const Domain::Position> vertices,
    const ::MapEditor::Brushes::AutoborderExperimentalConfig &expCfg, const Brushes::DrawContext &ctx, uint32_t seed,
    bool includeUnchangedPlanned, std::optional<Domain::Position> anchorPos) {
  if (vertices.empty() || !supportsDualGridCarpet(brush)) return {};
  return executeDualGridPlan(
      baseMap, brush, vertices, seed, ctx,
      expCfg.border_art_edge_style == ::MapEditor::Brushes::BorderArtEdgeStyle::SharpJagged, expCfg.border_art_no_stacked_diagonals,
      expCfg.border_art_invert_inner_outer, false, expCfg.border_art_allow_ground_core, includeUnchangedPlanned,
      [&brush](EdgeType e) noexcept { return !brush.getItemsForEdge(e).empty(); },
      [&brush](const Domain::Tile &t, bool sj) noexcept { return decodeTileCarpetMask(t, brush, sj); },
      [&brush](const Domain::Tile &t) { return tileHasCarpetCenter(t, brush); },
      [&brush](const Domain::Tile *before, Domain::Tile &tile, const TileArtPlan &plan,
               bool autoBorderFuse, std::mt19937 &rng, Brushes::DrawContext &localCtx) {
        auto addCarpet = [&](uint16_t sid) {
          if (sid == 0) return;
          if (auto item = Brushes::Types::createTypedItem(localCtx, sid)) {
            Brushes::Helpers::insertItemRespectingProps(
                tile, std::move(item),
                Brushes::Helpers::AlignedInsertLayer::Carpet,
                localCtx.brushRegistry);
          }
        };
        if (plan.solidGround) { brush.eraseFromTile(tile); addCarpet(pickCarpetItem(brush, EdgeType::Center, rng)); }
        else if (plan.clearOwnBorders) { if (!(autoBorderFuse && before && tileHasCarpetCenter(*before, brush))) brush.eraseFromTile(tile); }
        else if (!autoBorderFuse || !(before && tileHasCarpetCenter(*before, brush))) {
          brush.eraseFromTile(tile);
          emitUniquePlanEdges(plan, [&brush, &rng](EdgeType e) { return pickCarpetItem(brush, e, rng); }, addCarpet);
        }
      }, anchorPos);
}

TileDiffList planDualGridCarpetArt(
    const Domain::ChunkedMap &baseMap, const Brushes::CarpetBrush &brush, std::span<const Domain::Position> positions,
    const ::MapEditor::Brushes::AutoborderExperimentalConfig &expCfg, const Brushes::DrawContext &ctx, uint32_t seed,
    bool includeUnchangedPlanned, std::optional<Domain::Position> anchorPos) {
  if (!supportsDualGridCarpet(brush)) return {};
  const auto verts = resolveInputVertices(positions, expCfg, seed);
  return verts.empty() ? TileDiffList{} : planDualGridCarpetArtFromVertices(baseMap, brush, verts, expCfg, ctx, seed, includeUnchangedPlanned, anchorPos);
}

TileDiffList planDualGridBorderBrushArtFromVertices(
    const Domain::ChunkedMap &baseMap, const Brushes::BorderBrush &brush, std::span<const Domain::Position> vertices,
    const ::MapEditor::Brushes::AutoborderExperimentalConfig &expCfg, const Brushes::DrawContext &ctx, uint32_t seed,
    bool includeUnchangedPlanned, std::optional<Domain::Position> anchorPos) {
  if (vertices.empty() || !supportsDualGridBorder(brush)) return {};
  const bool effectiveInner =
      (expCfg.border_art_invert_inner_outer != Brushes::BorderBrush::isInvertEdgesActive(ctx));
  std::vector<Domain::Position> replaceSeedPositions;
  std::vector<const Brushes::BorderBrush *> strippedForeignBorders;
  auto diffs = executeDualGridPlan(
      baseMap, brush, vertices, seed, ctx,
      expCfg.border_art_edge_style == ::MapEditor::Brushes::BorderArtEdgeStyle::SharpJagged, expCfg.border_art_no_stacked_diagonals,
      effectiveInner, false, false, includeUnchangedPlanned,
      [&brush](EdgeType e) noexcept {
        const auto idx = static_cast<size_t>(e);
        return idx < Brushes::BorderBrush::kEdgeTypeCount && !brush.getItemsByEdge()[idx].empty();
      },
      [&brush](const Domain::Tile &t, bool sj) noexcept { return decodeTileBorderBrushMask(t, brush, sj); },
      [](const Domain::Tile &) noexcept { return false; },
      [&brush, &replaceSeedPositions, &strippedForeignBorders](
          const Domain::Tile * /*before*/, Domain::Tile &tile, const TileArtPlan &plan,
          bool /*autoBorderFuse*/, std::mt19937 &rng, Brushes::DrawContext &localCtx) {
        auto addBorder = [&](uint16_t sid) {
          if (sid == 0) return;
          if (auto item = Brushes::Types::createTypedItem(localCtx, sid)) {
            Brushes::Helpers::insertItemRespectingProps(
                tile, std::move(item),
                Brushes::Helpers::AlignedInsertLayer::Border,
                localCtx.brushRegistry);
          }
        };
        if (plan.solidGround || plan.clearOwnBorders) {
          brush.eraseFromTile(tile);
          return;
        }
        if (plan.edgeCount > 0 && Brushes::BorderBrush::isReplaceMode(localCtx) && localCtx.brushRegistry) {
          const auto *reg = localCtx.brushRegistry;
          std::vector<const Brushes::BorderBrush *> tileForeign;
          Brushes::Helpers::collectAlignedBrushesOnTile<Brushes::BorderBrush>(
              tile, *reg, Brushes::BrushType::Border, &brush, tileForeign);
          for (const auto *bb : tileForeign) {
            if (std::find(strippedForeignBorders.begin(),
                          strippedForeignBorders.end(),
                          bb) == strippedForeignBorders.end()) {
              strippedForeignBorders.push_back(bb);
            }
          }
          tile.removeItemsIf([&brush, reg](const Domain::Item *item) {
            if (!item || brush.ownsItem(item)) return false;
            return Brushes::Helpers::isItemBorderBrushOwned(item, *reg) ||
                   Brushes::Helpers::isItemGroundBorder(item, *reg);
          });
          if (!tileForeign.empty()) {
            replaceSeedPositions.push_back(tile.getPosition());
          }
        }
        brush.eraseFromTile(tile);
        emitUniquePlanEdges(plan, [&brush, &rng](EdgeType e) { return pickBorderItem(brush, e, rng); }, addBorder);
      }, anchorPos, /*emitsSolidCore=*/false);

  if (!strippedForeignBorders.empty() && !replaceSeedPositions.empty()) {
    rebuildStrippedForeignBorders(baseMap, ctx, seed, includeUnchangedPlanned,
                                  replaceSeedPositions, strippedForeignBorders,
                                  diffs);
  }
  return diffs;
}

TileDiffList planDualGridBorderBrushArt(
    const Domain::ChunkedMap &baseMap, const Brushes::BorderBrush &brush, std::span<const Domain::Position> positions,
    const ::MapEditor::Brushes::AutoborderExperimentalConfig &expCfg, const Brushes::DrawContext &ctx, uint32_t seed,
    bool includeUnchangedPlanned, std::optional<Domain::Position> anchorPos) {
  if (!supportsDualGridBorder(brush)) return {};
  const auto verts = resolveInputVertices(positions, expCfg, seed);
  return verts.empty() ? TileDiffList{} : planDualGridBorderBrushArtFromVertices(baseMap, brush, verts, expCfg, ctx, seed, includeUnchangedPlanned, anchorPos);
}

} // namespace MapEditor::Services::Autoborder
