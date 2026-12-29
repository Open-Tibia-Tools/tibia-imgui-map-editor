#pragma once

#include "Brushes/Types/GroundBorderEnhancements.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ItemType.h"
#include "Services/Autoborder/AutoborderExperimentalConfig.h"
#include "Services/Autoborder/AutoborderFootprintOps.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <unordered_set>
#include <vector>
namespace {
inline void runAutoborderExperimentalAuditTests() {
  using namespace MapEditor;
  using namespace MapEditor::Brushes;
  using namespace MapEditor::Domain;
  using namespace MapEditor::Services;
  using namespace MapEditor::Services::Autoborder;
  using namespace MapEditor::Services::Preview;

  // 1. Preview regressions: map.getRevision() auto-invalidation, Ctrl-erase, unlimited live preview (>512).
  {
    TestHarness h(64, 0);
    auto *gLow = makeGroundBrush(h.reg, "pr_low", 100, 10);
    auto *gHigh = makeGroundBrush(h.reg, "pr_high", 200, 20, 2100, true);

    AutoborderBrushPreviewProvider provider(gLow, &h.settings, &h.map, &h.reg);
    provider.updateCursorPosition({10, 10, 7});
    provider.prepare();
    require(provider.getTiles().size() == 1 && provider.getTiles()[0].items.size() == 1,
            "initial preview must contain ground only");
    gHigh->draw(h.map, h.map.getOrCreateTile({10, 9, 7}),
                {.brushRegistry = &h.reg, .ownerBrushId = h.reg.getBrushId(gHigh)});
    h.map.markChanged();
    provider.prepare();
    require(anyTile(provider.getTiles(), [](const PreviewTileData &t) {
              return t.relativePosition == Position{0, 0, 0} &&
                     std::any_of(t.items.begin(), t.items.end(),
                                 [](const PreviewItemData &i) { return i.itemId == 2100; });
            }),
            "preview must auto-invalidate on map.getRevision() bump");

    placeGround(h.map, h.reg, gLow, {10, 10, 7});
    h.map.markChanged();
    provider.updateModifiers(Modifiers::Ctrl);
    provider.prepare();
    require(anyTile(provider.getTiles(), [](const PreviewTileData &t) {
              return t.relativePosition == Position{0, 0, 0} && t.zone_color != 0 && t.items.empty();
            }),
            "Modifiers::Ctrl must produce erase preview tint");
    provider.updateModifiers(0);

    std::vector<Position> fp625;
    fp625.reserve(625);
    for (int32_t y = 18; y <= 42; ++y)
      for (int32_t x = 18; x <= 42; ++x) fp625.emplace_back(x, y, 7);
    provider.updateCursorPosition({30, 30, 7});
    provider.setCustomFootprintOverride(std::move(fp625));
    provider.prepare();
    const auto &fullPreview = provider.getTiles();
    require(fullPreview.size() >= 625u && anyTile(fullPreview, [](const PreviewTileData &t) {
              return t.relativePosition == Position{0, 0, 0} && !t.items.empty();
            }),
            "625-tile footprint must emit full live sprite preview including interior tiles");
    provider.clearCustomFootprintOverride();
  }

  // 2. Draw on floor below with Feathering + 5-variant ground:
  //    z+1 preview matches applyGroundFloorBelow() 100% (autoBorder true/false).
  for (const bool autoBorder : {true, false}) {
    TestHarness h(48, 1);
    auto *sea = makeGroundBrush(h.reg, "fb_sea", 100, 10);
    auto *grass = makeGroundBrush(h.reg, "fb_grass", 300, 30, 3100, true);
    auto *multi = makeGroundBrush(h.reg, "fb_multi", 5001, 20, 5100, true);
    for (uint16_t id = 5002; id <= 5005; ++id) multi->addGroundItem(id, 10);

    for (int32_t y = 12; y <= 17; ++y) {
      for (int32_t x = 12; x <= 17; ++x) {
        placeGround(h.map, h.reg, grass, {x, y, 7});
        placeGround(h.map, h.reg, sea, {x, y, 8});
      }
    }
    h.map.markChanged();

    h.settings.setAutoBorder(autoBorder);
    h.settings.setDrawOnFloorBelow(true);
    h.settings.setFloorBelowOffsetX(-1);
    h.settings.setFloorBelowOffsetY(-1);
    h.settings.updateExperimentalAutoborder([](auto &exp) {
      exp.enable_edge_feathering = true;
      exp.edge_feathering_strength = 0.85f;
      exp.edge_feathering_scale = 1;
    });

    ::TestHarness::setTestBrush(h.ctrl, multi);
    h.preview.rerollSeed();
    const Position cursor{15, 15, 7};
    h.preview.updateCursor(cursor);
    h.preview.prepare();

    std::set<Position> punchedZ7;
    std::map<Position, std::vector<uint32_t>> expectedBelow;
    for (const auto &pt : h.preview.getPreviewTiles()) {
      const Position absPos{cursor.x + pt.relativePosition.x, cursor.y + pt.relativePosition.y,
                            static_cast<int16_t>(cursor.z + pt.relativePosition.z)};
      if (pt.relativePosition.z == 0 && pt.is_floor_below_punch) punchedZ7.insert(absPos);
      if (pt.relativePosition.z == 1)
        for (const auto &it : pt.items) expectedBelow[absPos].push_back(it.itemId);
    }
    require(punchedZ7.size() == 9 && expectedBelow.size() >= 9,
            "Draw-on-floor-below preview must emit exact 9 floor-z punch tiles and full 3x3 z+1 tiles");
    for (int32_t dy = -1; dy <= 1; ++dy) for (int32_t dx = -1; dx <= 1; ++dx)
      require(punchedZ7.contains({cursor.x + dx, cursor.y + dy, 7}), "punch set mismatch");
    require(h.ctrl.applyBrush(cursor), "Draw-on-floor-below commit failed");
    for (const auto &[pos, expectedIds] : expectedBelow) {
      require(tileIds(h.map.getTile(pos)) == expectedIds,
              "Draw-on-floor-below z+1 preview must match applyGroundFloorBelow commit 100%");
    }
    for (int32_t dy = -1; dy <= 1; ++dy) {
      for (int32_t dx = -1; dx <= 1; ++dx) {
        const Position bp{cursor.x - 1 + dx, cursor.y - 1 + dy, 8};
        require(expectedBelow.contains(bp) && tileIds(h.map.getTile(bp)) == expectedBelow[bp],
                "Draw-on-floor-below 3x3 footprint must stay solid under Feathering");
      }
    }
  }

  // 2b. Draw on floor below at map edge (x=0, offsetX=-1): 0 punch tiles matching commit no-op.
  {
    TestHarness edgeH(32, 0);
    auto *edgeGround = makeGroundBrush(edgeH.reg, "fb_edge", 100, 10);
    edgeH.settings.setDrawOnFloorBelow(true);
    edgeH.settings.setFloorBelowOffsetX(-1);
    edgeH.settings.setFloorBelowOffsetY(-1);
    ::TestHarness::setTestBrush(edgeH.ctrl, edgeGround);
    edgeH.preview.updateCursor({0, 5, 7});
    edgeH.preview.prepare();
    require(edgeH.preview.getPreviewTiles().empty() && !edgeH.ctrl.applyBrush({0, 5, 7}),
            "Draw-on-floor-below out-of-bounds target (x=0, ox=-1) must emit 0 punch tiles and not apply");
  }

  // 3. Wave 5A organic feathering: exhaustive zero-enclosed-hole (exterior BFS),
  //    4-connectivity, footprint containment, determinism, and non-boxy coastline variance.
  {
    auto verifyNoHolesAndContained = [](const std::vector<Position> &survived,
                                        int32_t x0, int32_t y0, int32_t dim,
                                        int16_t z) {
      require(!survived.empty() && isSingle4ConnectedComponent(survived),
              "feathered footprint must be non-empty and a single 4-connected component");
      const int32_t ox = x0 - 1;
      const int32_t oy = y0 - 1;
      const int32_t gw = dim + 2;
      const int32_t gh = dim + 2;
      std::vector<uint8_t> grid(static_cast<size_t>(gw * gh), 0u);
      for (const auto &p : survived) {
        require(p.z == z && p.x >= x0 && p.x < x0 + dim && p.y >= y0 && p.y < y0 + dim,
                "every surviving tile must belong to the original footprint");
        const size_t idx = static_cast<size_t>((p.y - oy) * gw + (p.x - ox));
        require(grid[idx] == 0u, "feathered footprint must not contain duplicate positions");
        grid[idx] = 1u;
      }

      std::vector<int32_t> bfs;
      bfs.reserve(grid.size());
      grid[0] = 2u;
      bfs.push_back(0);
      for (size_t head = 0; head < bfs.size(); ++head) {
        const int32_t cur = bfs[head];
        const int32_t gx = cur % gw;
        const int32_t gy = cur / gw;
        const int32_t nbs[4][2] = {{gx + 1, gy}, {gx - 1, gy}, {gx, gy + 1}, {gx, gy - 1}};
        for (const auto &nb : nbs) {
          if (nb[0] < 0 || nb[0] >= gw || nb[1] < 0 || nb[1] >= gh) continue;
          const int32_t nidx = nb[1] * gw + nb[0];
          if (grid[static_cast<size_t>(nidx)] == 0u) {
            grid[static_cast<size_t>(nidx)] = 2u;
            bfs.push_back(nidx);
          }
        }
      }

      for (int32_t gy = 1; gy <= dim; ++gy) {
        for (int32_t gx = 1; gx <= dim; ++gx) {
          require(grid[static_cast<size_t>(gy * gw + gx)] != 0u,
                  "feathered footprint must contain zero enclosed interior holes of any size");
        }
      }
    };

    auto makeSquare = [](int32_t x0, int32_t y0, int32_t dim, int16_t z) {
      std::vector<Position> out;
      out.reserve(static_cast<size_t>(dim * dim));
      for (int32_t y = y0; y < y0 + dim; ++y)
        for (int32_t x = x0; x < x0 + dim; ++x) out.emplace_back(x, y, z);
      return out;
    };

    constexpr int32_t kX0 = 10;
    constexpr int32_t kY0 = 10;
    constexpr int16_t kZ = 7;
    for (const int32_t dim : {3, 5, 9, 13}) {
      const auto fp = makeSquare(kX0, kY0, dim, kZ);
      for (const float strength : {0.40f, 0.55f, 0.75f, 0.90f, 1.0f}) {
        for (const int scale : {1, 2, 3, 4}) {
          for (uint32_t seed = 1u; seed <= 32u; ++seed) {
            const auto survived = applyOrganicFeathering(fp, seed, strength, scale);
            verifyNoHolesAndContained(survived, kX0, kY0, dim, kZ);
          }
        }
      }
    }

    // 13x13 at strength=0.65: determinism, zero enclosed holes, non-boxy coastline & edge runs.
    const auto fp13 = makeSquare(kX0, kY0, 13, kZ);
    const Position center13{kX0 + 6, kY0 + 6, kZ};
    std::vector<Position> first13;
    bool varied13 = false;
    int totalMaxEdgeRun = 0;
    for (uint32_t seed = 1u; seed <= 32u; ++seed) {
      const auto survived = applyOrganicFeathering(fp13, seed, 0.65f, 2);
      require(survived == applyOrganicFeathering(fp13, seed, 0.65f, 2),
              "13x13 organic feathering must be deterministic for identical seeds");
      verifyNoHolesAndContained(survived, kX0, kY0, 13, kZ);
      if (seed == 1u) first13 = survived;
      else if (survived != first13) varied13 = true;

      std::unordered_set<Position> keepSet(survived.begin(), survived.end());
      double minOuterR = std::numeric_limits<double>::max();
      double maxOuterR = 0.0;
      int perimeterCount = 0;
      for (const auto &p : survived) {
        if (p.x == kX0 || p.x == kX0 + 12 || p.y == kY0 || p.y == kY0 + 12) ++perimeterCount;
        const bool isOuter = !keepSet.contains({p.x, p.y - 1, kZ}) ||
                             !keepSet.contains({p.x, p.y + 1, kZ}) ||
                             !keepSet.contains({p.x - 1, p.y, kZ}) ||
                             !keepSet.contains({p.x + 1, p.y, kZ});
        if (isOuter) {
          const double r = std::hypot(double(p.x - center13.x), double(p.y - center13.y));
          minOuterR = std::min(minOuterR, r);
          maxOuterR = std::max(maxOuterR, r);
        }
      }
      auto maxRunOnEdge = [&](auto posAt) {
        int best = 0, cur = 0;
        for (int32_t i = 0; i < 13; ++i) {
          if (keepSet.contains(posAt(i))) { best = std::max(best, ++cur); } else { cur = 0; }
        }
        return best;
      };
      const int seedMaxRun = std::max({
          maxRunOnEdge([&](int32_t i) { return Position{kX0 + i, kY0, kZ}; }),
          maxRunOnEdge([&](int32_t i) { return Position{kX0 + i, kY0 + 12, kZ}; }),
          maxRunOnEdge([&](int32_t i) { return Position{kX0, kY0 + i, kZ}; }),
          maxRunOnEdge([&](int32_t i) { return Position{kX0 + 12, kY0 + i, kZ}; })});
      totalMaxEdgeRun += seedMaxRun;
      require((maxOuterR - minOuterR) >= 0.75 && seedMaxRun < 13 && perimeterCount * 4 < 48 * 3,
              "13x13 wavy feathering must avoid boxy flat square-edge clipping");
    }
    require(varied13 && totalMaxEdgeRun < 32 * 8,
            "13x13 organic feathering must vary across seeds and keep average max edge run well below 13");

    // Extreme-coordinate span/overflow safety (INT32_MIN and INT32_MAX - 1).
    auto isValidSubset = [](const std::vector<Position> &out, const std::vector<Position> &in) {
      if (out.empty() || out.size() > in.size()) return false;
      return std::all_of(out.begin(), out.end(), [&](const Position &p) {
        return std::find(in.begin(), in.end(), p) != in.end();
      });
    };
    const int32_t kMin = std::numeric_limits<int32_t>::min();
    const int32_t kMax = std::numeric_limits<int32_t>::max();
    const std::vector<Position> minExt{{kMin, 0, kZ}, {kMin + 1, 0, kZ}, {kMin + 2, 0, kZ}};
    const std::vector<Position> wideExt{{0, 0, kZ}, {kMax - 1, 0, kZ}};
    require(isValidSubset(applyOrganicFeathering(minExt, 7u, 0.65f, 2), minExt) &&
                isValidSubset(applyOrganicFeathering(wideExt, 7u, 0.65f, 2), wideExt),
            "extreme int32 coordinates must feather safely without overflow and return valid subset");

    // 4. 2x2 morphology invariant across 3x3, 5x5, 7x7, 13x13 at Strength=0.65/1.0 and Scale=1..4.
    auto verify2x2Morphology = [](const std::vector<Position> &survived,
                                  const Position &center, const char *label) {
      require(!survived.empty(), std::string(label) + " must not be empty");
      std::unordered_set<Position> keep(survived.begin(), survived.end());
      require(keep.contains(center), std::string(label) + " must preserve center");
      require(isSingle4ConnectedComponent(survived), std::string(label) + " must be 4-connected");
      auto has2x2 = [&](int32_t ax, int32_t ay) {
        return keep.contains({ax, ay, center.z}) && keep.contains({ax + 1, ay, center.z}) &&
               keep.contains({ax, ay + 1, center.z}) && keep.contains({ax + 1, ay + 1, center.z});
      };
      for (const auto &p : survived) {
        require(has2x2(p.x, p.y) || has2x2(p.x - 1, p.y) ||
                    has2x2(p.x, p.y - 1) || has2x2(p.x - 1, p.y - 1),
                std::string(label) + " tile must belong to at least one complete 2x2 block");
      }
    };
    for (const int32_t dim : {3, 5, 7, 13}) {
      const auto fp = makeSquare(10, 10, dim, 7);
      const Position ctr{10 + dim / 2, 10 + dim / 2, 7};
      for (const float strength : {0.65f, 1.0f}) {
        for (const int scale : {1, 2, 3, 4}) {
          for (uint32_t seed = 1u; seed <= 8u; ++seed) {
            const auto out = applyOrganicFeathering(fp, seed, strength, scale);
            verify2x2Morphology(out, ctr, "2x2 morphology");
            verifyNoHolesAndContained(out, 10, 10, dim, 7);
            if (dim == 3) require(out.size() < 9, "3x3 feathered output must erode below 9 tiles");
          }
        }
      }
    }
    // 2x2-free footprints (Circle size-1 '+' cross and 3x5 diamond) must never collapse to empty.
    const std::vector<Position> plusCross{{10, 9, 7}, {9, 10, 7}, {10, 10, 7}, {11, 10, 7}, {10, 11, 7}};
    const std::vector<Position> oval3x5{{10, 8, 7}, {10, 9, 7}, {9, 10, 7}, {10, 10, 7}, {11, 10, 7}, {10, 11, 7}, {10, 12, 7}};
    for (const auto &shape : {plusCross, oval3x5}) {
      for (const float strength : {0.65f, 1.0f}) {
        const auto out = applyOrganicFeathering(shape, 7u, strength, 2);
        require(!out.empty() && std::find(out.begin(), out.end(), Position{10, 10, 7}) != out.end() &&
                    isSingle4ConnectedComponent(out),
                "2x2-free cross/oval footprints must stay non-empty, 4-connected, and keep centerTile");
      }
    }
  }

  // 5. Unpassable ground/border guard in tryResolveCurvedNarrowEdges + feathered water/dirt-wall strokes.
  auto makeItem = [](uint16_t id, Domain::ItemFlag extraFlag) {
    Domain::ItemType it;
    it.server_id = id;
    it.client_id = id;
    it.group = Domain::ItemGroup::Ground;
    it.flags = Domain::ItemFlag::FullTile | extraFlag;
    return it;
  };
  {
    Services::ClientDataService cd;
    TestHarness h(48, 0);
    h.reg.setClientDataService(&cd);
    h.ctrl.initialize(&h.map, &h.history, &cd);
    cd.getMutableItemDefinitionStore().setItems({
        makeItem(100, Domain::ItemFlag::None), makeItem(4608, Domain::ItemFlag::Unpassable),
        makeItem(5600, Domain::ItemFlag::Unpassable), makeItem(6700, Domain::ItemFlag::Unpassable),
        makeItem(6701, Domain::ItemFlag::BlockMissiles),
    });
    auto *grass = makeGroundBrush(h.reg, "wf_grass", 100, 1000);
    auto *water = makeGroundBrush(h.reg, "wf_water", 4608, 6000, 4644, true);
    auto *dirt = makeGroundBrush(h.reg, "wf_dirt", 351, 500);
    auto *dirtWall = makeGroundBrush(h.reg, "wf_dirtwall", 5600, 5500, 5631, true);
    auto *passGround = makeGroundBrush(h.reg, "wf_pass", 6600, 4000, 6610, true);
    auto *blockDiag = makeGroundBrush(h.reg, "wf_blockdiag", 6650, 4500, 6692, true);
    auto *blockMissile = makeGroundBrush(h.reg, "wf_blockmissile", 6701, 4600, 6720, true);

    // 5a. Manual U-shape tip (N+W+E): unpassable water emits N+W+E (no DNW+DNE); passable emits DNW+DNE.
    for (int32_t y = 8; y <= 14; ++y)
      for (int32_t x = 8; x <= 14; ++x) placeGround(h.map, h.reg, water, {x, y, 7});
    placeGround(h.map, h.reg, grass, {11, 11, 7});
    placeGround(h.map, h.reg, grass, {11, 12, 7});
    water->rebuildTile(h.map, {11, 11, 7}, nullptr);
    const Tile *waterTip = h.map.getTile({11, 11, 7});
    require(hasItemId(waterTip, 4644) && hasItemId(waterTip, 4645) && hasItemId(waterTip, 4647) &&
                !hasItemId(waterTip, 4652) && !hasItemId(waterTip, 4653),
            "unpassable water U-tip must emit N+E+W instead of DNW+DNE");

    // Blocking diagonal border item on otherwise passable ground also suppresses DNW+DNE.
    std::array<EdgeType, 4> edges{};
    uint8_t count = 0;
    const auto &blockRule = blockDiag->getBorderRules().front().block;
    require(!tryResolveCurvedNarrowEdges(
                blockRule, TileNeighbor::North | TileNeighbor::West | TileNeighbor::East,
                edges, count, &cd, blockDiag),
            "blocking diagonal border item (6700=DNW) must suppress curved DNW+DNE");
    const auto &missileRule = blockMissile->getBorderRules().front().block;
    require(!tryResolveCurvedNarrowEdges(
                missileRule, TileNeighbor::North | TileNeighbor::West | TileNeighbor::East,
                edges, count, &cd, blockMissile),
            "BlockMissiles ground item (6701) must suppress curved DNW+DNE");
    const auto &passRule = passGround->getBorderRules().front().block;
    require(tryResolveCurvedNarrowEdges(
                passRule, TileNeighbor::North | TileNeighbor::West | TileNeighbor::East,
                edges, count, &cd, passGround) &&
                count == 2 && edges[0] == EdgeType::DNW && edges[1] == EdgeType::DNE,
            "passable ground/border must keep curved DNW+DNE resolution");

    // 5b. Feathered 9x9 grass on water & dirt floor on dirt wall: preview==commit, no DNW+DNE or CSW+CSE stacks.
    h.settings.updateExperimentalAutoborder([](auto &exp) {
      exp.setEdgeFeatheringEnabled(true);
      exp.edge_feathering_strength = 1.0f;
      exp.edge_feathering_scale = 4;
    });
    h.settings.setStandardSize(4); // radius 4 -> 9x9, tests full-span feathered stroke
    ::TestHarness::setTestBrush(h.ctrl, grass);
    for (int32_t y = 20; y <= 34; ++y)
      for (int32_t x = 20; x <= 34; ++x) placeGround(h.map, h.reg, water, {x, y, 7});
    h.map.markChanged();
    requirePreviewMatchesCommit(h, {27, 27, 7}, "feathered grass on unpassable water");
    for (int32_t y = 19; y <= 35; ++y) {
      for (int32_t x = 19; x <= 35; ++x) {
        const Tile *t = h.map.getTile({x, y, 7});
        if (!t) continue;
        require(!(hasItemId(t, 4652) && hasItemId(t, 4653)),
                "feathered water stroke must not emit DNW+DNE");
        int wBorders = 0;
        for (const auto &it : t->getItems())
          if (it && it->getServerId() >= 4644 && it->getServerId() <= 4655) ++wBorders;
        require(wBorders <= 1, "feathered 2x2 water stroke must not stack >=2 water borders on a tile");
      }
    }

    for (int32_t y = 20; y <= 34; ++y)
      for (int32_t x = 20; x <= 34; ++x) placeGround(h.map, h.reg, dirtWall, {x, y, 7});
    h.map.markChanged();
    ::TestHarness::setTestBrush(h.ctrl, dirt);
    requirePreviewMatchesCommit(h, {27, 27, 7}, "feathered dirt on unpassable dirt wall");
    for (int32_t y = 19; y <= 35; ++y) {
      for (int32_t x = 19; x <= 35; ++x) {
        const Tile *t = h.map.getTile({x, y, 7});
        if (!t) continue;
        require(!(hasItemId(t, 5637) && hasItemId(t, 5638)),
                "feathered dirt wall stroke must not emit CSW+CSE double-wall stack");
      }
    }
  }

  // 6. CarpetBrush + Organic Feathering (diagonal & rectangular): preview==commit, Z/X seed history, auto-reroll.
  {
    TestHarness h(48, 0);
    auto *grass = makeGroundBrush(h.reg, "cf_grass", 100, 1000);
    auto diagPtr = std::make_unique<CarpetBrush>("cf_diag_carpet", 7000, h.reg);
    diagPtr->addAlignedItem(EdgeType::Center, 7000, 10);
    diagPtr->addAlignedItem(EdgeType::DNW, 7001, 10);
    diagPtr->addAlignedItem(EdgeType::DNE, 7002, 10);
    diagPtr->addAlignedItem(EdgeType::DSW, 7003, 10);
    diagPtr->addAlignedItem(EdgeType::DSE, 7004, 10);
    auto *diagCarpet = diagPtr.get();
    h.reg.addBrush(std::move(diagPtr));

    auto rectPtr = std::make_unique<CarpetBrush>("cf_rect_carpet", 7100, h.reg);
    rectPtr->addAlignedItem(EdgeType::Center, 7100, 10);
    rectPtr->addAlignedItem(EdgeType::N, 7101, 10);
    rectPtr->addAlignedItem(EdgeType::E, 7102, 10);
    auto *rectCarpet = rectPtr.get();
    h.reg.addBrush(std::move(rectPtr));

    for (int32_t y = 5; y <= 40; ++y)
      for (int32_t x = 5; x <= 40; ++x) placeGround(h.map, h.reg, grass, {x, y, 7});
    h.map.markChanged();

    h.settings.updateExperimentalAutoborder([](auto &exp) {
      exp.setEdgeFeatheringEnabled(true);
      exp.edge_feathering_strength = 0.85f;
      exp.edge_feathering_scale = 2;
      exp.edge_feathering_auto_reroll = true;
    });
    h.settings.setStandardSize(2);
    h.settings.setAutoBorder(true);

    for (auto *cb : {diagCarpet, rectCarpet}) {
      ::TestHarness::setTestBrush(h.ctrl, cb);
      require(h.ctrl.isSeedSteppingActive(), "CarpetBrush feathering must activate seed stepping");
      h.preview.rerollSeed();
      const auto s1 = h.preview.getCurrentSeed();
      require(s1.has_value(), "CarpetBrush seed must be initialized");
      require(h.ctrl.stepPreviewSeed(1) && h.ctrl.canStepPreviewSeedBack(),
              "CarpetBrush X seed step must advance history");
      const auto s2 = h.preview.getCurrentSeed();
      require(s2 && *s2 != *s1 && h.ctrl.stepPreviewSeed(-1) && h.preview.getCurrentSeed() == s1,
              "CarpetBrush Z seed step must restore exact previous seed");
      const Position p = (cb == diagCarpet) ? Position{15, 15, 7} : Position{30, 15, 7};
      requirePreviewMatchesCommit(h, p, "feathered CarpetBrush");
      require(h.preview.getCurrentSeed() != s1,
              "feathered CarpetBrush auto-reroll must advance seed after applyBrush");
    }

    // 7. Updated BrushToolOptionsModel capability matrix.
    using MapEditor::UI::BrushToolOptionsModel;
    OptionalBorderBrush optBorder;
    require(!BrushToolOptionsModel::hasExperimentalAutoborderControls(nullptr) &&
                !BrushToolOptionsModel::hasExperimentalGroundOnlyControls(nullptr) &&
                !BrushToolOptionsModel::hasExperimentalFeatheringControls(nullptr) &&
                !BrushToolOptionsModel::hasExperimentalBorderArtControls(nullptr),
            "nullptr must hide all experimental controls");
    require(BrushToolOptionsModel::hasExperimentalAutoborderControls(grass) &&
                BrushToolOptionsModel::hasExperimentalGroundOnlyControls(grass) &&
                BrushToolOptionsModel::hasExperimentalFeatheringControls(grass) &&
                BrushToolOptionsModel::hasExperimentalBorderArtControls(grass),
            "GroundBrush must enable all experimental capabilities");
    require(BrushToolOptionsModel::hasExperimentalAutoborderControls(diagCarpet) &&
                !BrushToolOptionsModel::hasExperimentalGroundOnlyControls(diagCarpet) &&
                BrushToolOptionsModel::hasExperimentalFeatheringControls(diagCarpet) &&
                BrushToolOptionsModel::hasExperimentalBorderArtControls(diagCarpet),
            "diagonal CarpetBrush must enable feathering and 45-deg but not ground-only Z");
    require(BrushToolOptionsModel::hasExperimentalAutoborderControls(rectCarpet) &&
                !BrushToolOptionsModel::hasExperimentalGroundOnlyControls(rectCarpet) &&
                BrushToolOptionsModel::hasExperimentalFeatheringControls(rectCarpet) &&
                !BrushToolOptionsModel::hasExperimentalBorderArtControls(rectCarpet),
            "non-diagonal CarpetBrush must enable feathering only");
    require(!BrushToolOptionsModel::hasExperimentalAutoborderControls(&optBorder) &&
                !BrushToolOptionsModel::hasExperimentalGroundOnlyControls(&optBorder) &&
                !BrushToolOptionsModel::hasExperimentalFeatheringControls(&optBorder) &&
                !BrushToolOptionsModel::hasExperimentalBorderArtControls(&optBorder),
            "OptionalBorderBrush must hide all experimental controls");
  }
}

} // namespace
