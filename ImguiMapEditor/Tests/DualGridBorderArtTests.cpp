#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Brushes/Core/AutoborderExperimentalConfig.h"
#include "Services/Autoborder/DualGridBorderPlanner.h"
#include "Services/BrushSettingsService.h"
#include "Services/ConfigService.h"
#include "Services/Preview/BrushPreviewFactory.h"
#include "Services/Preview/PreviewService.h"
#include "Tests/TestEntry.h"
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Brushes;
using namespace MapEditor::Domain;
using namespace MapEditor::Services;
using namespace MapEditor::Services::Autoborder;
using namespace MapEditor::Services::Preview;
using Ids = std::vector<uint32_t>;

void require(bool cond, std::string_view msg) { if (!cond) throw std::runtime_error(std::string(msg)); }

Ids tileIds(const Tile *tile) {
  Ids ids; if (!tile) return ids;
  if (const auto *g = tile->getGround()) ids.push_back(g->getServerId());
  for (const auto &it : tile->getItems()) if (it) ids.push_back(it->getServerId());
  return ids;
}

Ids sortedItemIds(const Tile *tile) {
  Ids ids; if (!tile) return ids;
  for (const auto &it : tile->getItems()) if (it) ids.push_back(it->getServerId());
  std::sort(ids.begin(), ids.end());
  return ids;
}

bool hasGroundId(const Tile *tile, uint32_t id) {
  return tile && tile->getGround() && tile->getGround()->getServerId() == id;
}

void applyDiffs(ChunkedMap &map, const TileDiffList &diffs) {
  for (const auto &d : diffs) {
    if (d.after) map.setTile(d.position, d.after->clone());
    else map.removeTile(d.position);
  }
  map.markChanged();
}

void requireNoDirtGroundOrStraights(const ChunkedMap &map, int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
  for (int32_t y = y0; y <= y1; ++y)
    for (int32_t x = x0; x <= x1; ++x)
      if (const Tile *t = map.getTile({x, y, 7})) {
        require(!hasGroundId(t, 200), "SharpJagged must place 0 Dirt ground tiles here");
        for (const auto &it : t->getItems())
          require(it->getServerId() < 2100 || it->getServerId() > 2103,
                  "SharpJagged must place 0 straight N/E/S/W borders");
      }
}

GroundBrush *makeGroundBrush(BrushRegistry &reg, std::string name, uint16_t groundId,
                             int zOrder, uint16_t borderBase = 0, int variants = 1) {
  auto ptr = std::make_unique<GroundBrush>(std::move(name), groundId, reg);
  ptr->setZOrder(zOrder);
  for (int v = 0; v < variants; ++v) ptr->addGroundItem(static_cast<uint16_t>(groundId + v), 10);
  if (borderBase != 0) {
    BorderBlock blk; blk.setTemplateId(borderBase);
    static constexpr EdgeType kEdges[12] = {
        EdgeType::N, EdgeType::E, EdgeType::S, EdgeType::W,
        EdgeType::CNW, EdgeType::CNE, EdgeType::CSW, EdgeType::CSE,
        EdgeType::DNW, EdgeType::DNE, EdgeType::DSW, EdgeType::DSE};
    for (uint16_t i = 0; i < 12u; ++i)
      for (int v = 0; v < variants; ++v)
        blk.addItem(kEdges[i], static_cast<uint16_t>(borderBase + i + v * 20), 10);
    reg.registerBorderTemplate(borderBase, blk);
    ptr->addBorderRule({.block = blk, .outer = true});
  }
  auto *raw = ptr.get(); reg.addBrush(std::move(ptr));
  return raw;
}

struct BorderArtHarness {
  BrushRegistry reg;
  ChunkedMap map;
  History::HistoryManager history;
  BrushSettingsService settings;
  PreviewService preview;
  BrushPreviewFactory previewFactory;
  BrushController ctrl;
  GroundBrush *grass = nullptr;
  GroundBrush *dirt = nullptr;

  explicit BorderArtHarness(int brushSize = 0, int dim = 48) {
    map.createNew(static_cast<uint16_t>(dim), static_cast<uint16_t>(dim), 1098);
    settings.setStandardSize(brushSize); settings.setAutoBorder(true);
    ctrl.initialize(&map, &history, nullptr);
    ctrl.setBrushRegistry(&reg); ctrl.setBrushSettingsService(&settings);
    ctrl.setPreviewService(&preview); ctrl.setPreviewFactory(&previewFactory);
    grass = makeGroundBrush(reg, "ba_grass", 100, 10);
    dirt = makeGroundBrush(reg, "ba_dirt", 200, 20, 2100);
    settings.updateExperimentalAutoborder([](auto &e) { e.enable_border_art = true; });
    ::TestHarness::setTestBrush(ctrl, dirt);
  }

  void fillGrass(int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    const DrawContext ctx{.brushRegistry = &reg, .ownerBrushId = reg.getBrushId(grass)};
    for (int32_t y = y0; y <= y1; ++y)
      for (int32_t x = x0; x <= x1; ++x) grass->placeGroundTile(*map.getOrCreateTile({x, y, 7}), ctx);
    map.markChanged();
  }

  DrawContext dirtCtx(uint32_t mods = 0) {
    return {.modifiers = mods, .brushSettings = &settings, .brushRegistry = &reg,
            .ownerBrushId = reg.getBrushId(dirt), .experimentalConfig = &settings.getExperimentalAutoborder()};
  }
};

std::map<Position, Ids> captureRelativePreview(BorderArtHarness &h, Position cursor) {
  h.preview.updateCursor(cursor);
  h.preview.prepare();
  std::map<Position, Ids> rel;
  for (const auto &pt : h.preview.getPreviewTiles())
    for (const auto &it : pt.items) rel[pt.relativePosition].push_back(it.itemId);
  return rel;
}

std::map<Position, Ids> captureAbsolutePreview(BorderArtHarness &h, Position cursor) {
  h.preview.updateCursor(cursor);
  h.preview.prepare();
  std::map<Position, Ids> predicted;
  for (const auto &pt : h.preview.getPreviewTiles()) {
    const Position absPos{cursor.x + pt.relativePosition.x, cursor.y + pt.relativePosition.y,
                          static_cast<int16_t>(cursor.z + pt.relativePosition.z)};
    for (const auto &it : pt.items) predicted[absPos].push_back(it.itemId);
  }
  return predicted;
}

std::map<Position, Ids>
requirePreviewMatchesCommit(BorderArtHarness &h, Position cursor, std::string_view label, uint32_t mods = 0) {
  h.preview.updateModifiers(mods);
  const auto predicted = captureAbsolutePreview(h, cursor);
  require(!predicted.empty() && h.ctrl.applyBrush(cursor, mods),
          std::string(label).append(": preview empty or commit failed"));
  for (const auto &[pos, expectedIds] : predicted)
    require(tileIds(h.map.getTile(pos)) == expectedIds, std::string(label).append(": preview/commit mismatch"));
  return predicted;
}

void testSessionOnlyConfigAndDefaults() {
  AutoborderExperimentalConfig def;
  require(!def.enable_border_art && !def.hasAnyEnabled() &&
              def.border_art_edge_style == BorderArtEdgeStyle::SharpJagged &&
              def.border_art_stamp_pattern == BorderArtStampPattern::MicroPatch &&
              def.border_art_allow_ground_core && def.border_art_auto_reroll &&
              !def.border_art_no_stacked_diagonals && !def.border_art_invert_inner_outer,
          "Border Art experimental config defaults mismatch");

  BrushSettingsService s1;
  s1.updateExperimentalAutoborder([](auto &exp) {
    exp.enable_border_art = true; exp.border_art_edge_style = BorderArtEdgeStyle::Clean45;
    exp.border_art_stamp_pattern = BorderArtStampPattern::BranchingVein;
    exp.border_art_allow_ground_core = exp.border_art_auto_reroll = false;
  });
  const auto &exp = s1.getExperimentalAutoborder();
  require(exp.hasAnyEnabled(), "hasAnyEnabled() must be true when enable_border_art is set");

  const auto tmpCfg = std::filesystem::temp_directory_path() / "tme_dual_grid_art_cfg_test.toml";
  struct Guard {
    const std::filesystem::path &p;
    ~Guard() { std::error_code ec; std::filesystem::remove(p, ec); }
  } guard{tmpCfg};
  std::error_code ec; std::filesystem::remove(tmpCfg, ec);
  { ConfigService writer; writer.setConfigPath(tmpCfg); s1.saveToConfig(writer); }
  BrushSettingsService s2;
  { ConfigService reader; reader.setConfigPath(tmpCfg); require(reader.load(), "temp config must load"); s2.loadFromConfig(reader); }
  require(!s2.getExperimentalAutoborder().enable_border_art && !s2.getExperimentalAutoborder().hasAnyEnabled(),
          "enable_border_art must remain session-only across config save/load");
  s1.resetExperimentalAutoborder();
  require(!exp.enable_border_art && !exp.hasAnyEnabled(), "resetExperimentalAutoborder() must clear enable_border_art");
}

void testExactVertexDiamondSharpCleanHollowAndOppositeCorner() {
  // 1. Single vertex -> exact 12-tile diamond (4 inner diagonals + 8 outer small corners) over Grass and void.
  {
    BorderArtHarness h(0); h.fillGrass(12, 12, 18, 18);
    const std::vector<Position> v1{{15, 15, 7}};
    const auto diffs = planDualGridBorderArtFromVertices(
        h.map, *h.dirt, v1, h.settings.getExperimentalAutoborder(), h.dirtCtx(), 1u);
    require(diffs.size() == 12, "1-vertex SharpJagged diamond must affect exactly 12 tiles");
    applyDiffs(h.map, diffs);
    const std::pair<Position, uint32_t> kDiamond12[12] = {
        {{14, 14, 7}, 2111}, {{15, 14, 7}, 2110}, {{14, 15, 7}, 2109}, {{15, 15, 7}, 2108},
        {{14, 13, 7}, 2107}, {{15, 13, 7}, 2106}, {{13, 14, 7}, 2107}, {{13, 15, 7}, 2105},
        {{16, 14, 7}, 2106}, {{16, 15, 7}, 2104}, {{14, 16, 7}, 2105}, {{15, 16, 7}, 2104}};
    for (const auto &[p, id] : kDiamond12)
      require(hasGroundId(h.map.getTile(p), 100) && sortedItemIds(h.map.getTile(p)) == Ids{id},
              "1-vertex SharpJagged diamond must preserve Grass and emit exact 4 diagonals + 8 small corners");
    requireNoDirtGroundOrStraights(h.map, 12, 12, 18, 18);
  }

  // 2. 2-vertex horizontal {(10,10),(11,10)}: SharpJagged vs Clean45 (core=true & hollow core=false).
  const std::vector<Position> v2{{10, 10, 7}, {11, 10, 7}};
  {
    BorderArtHarness h(0); h.fillGrass(7, 7, 14, 14);
    applyDiffs(h.map, planDualGridBorderArtFromVertices(
                          h.map, *h.dirt, v2, h.settings.getExperimentalAutoborder(), h.dirtCtx(), 1u));
    require(hasGroundId(h.map.getTile({10, 9, 7}), 100) && sortedItemIds(h.map.getTile({10, 9, 7})) == Ids{2110, 2111} &&
                hasGroundId(h.map.getTile({10, 10, 7}), 100) && sortedItemIds(h.map.getTile({10, 10, 7})) == Ids{2108, 2109} &&
                sortedItemIds(h.map.getTile({10, 8, 7})) == Ids{2106, 2107},
            "SharpJagged 2-vertex must emit dual diagonals on (10,9)/(10,10) and tip corners CSW+CSE on (10,8)");
    requireNoDirtGroundOrStraights(h.map, 7, 7, 14, 14);
  }
  const std::pair<Position, uint32_t> kCleanRim[8] = {
      {{10, 8, 7}, 2102}, {{9, 8, 7}, 2107}, {{11, 8, 7}, 2106}, {{10, 11, 7}, 2100},
      {{9, 9, 7}, 2111},  {{11, 9, 7}, 2110}, {{9, 10, 7}, 2109}, {{11, 10, 7}, 2108}};
  for (const bool allowCore : {true, false}) {
    BorderArtHarness h(0); h.fillGrass(7, 7, 14, 14);
    h.settings.updateExperimentalAutoborder([allowCore](auto &exp) {
      exp.border_art_edge_style = BorderArtEdgeStyle::Clean45; exp.border_art_allow_ground_core = allowCore;
    });
    const auto &exp = h.settings.getExperimentalAutoborder();
    applyDiffs(h.map, planDualGridBorderArtFromVertices(h.map, *h.dirt, v2, exp, h.dirtCtx(), 1u));
    for (const auto &[p, id] : kCleanRim)
      require(sortedItemIds(h.map.getTile(p)) == Ids{id}, "Clean45 rim must emit S/N edges, diags, and bridge corners");
    if (allowCore) {
      require(hasGroundId(h.map.getTile({10, 9, 7}), 200) && hasGroundId(h.map.getTile({10, 10, 7}), 200),
              "Clean45 allow_ground_core=true must fill (10,9)/(10,10) with Dirt ground");
    } else {
      for (int32_t y = 7; y <= 14; ++y)
        for (int32_t x = 7; x <= 14; ++x)
          require(!hasGroundId(h.map.getTile({x, y, 7}), 200), "Clean45 hollow must place 0 Dirt grounds");
      require(tileIds(h.map.getTile({10, 9, 7})) == Ids{100} && tileIds(h.map.getTile({10, 10, 7})) == Ids{100},
              "Clean45 hollow must keep cores truly hollow over Grass (0 Dirt borders)");
    }
  }

  // 3. SharpJagged hollow overlap clears existing own border on 4-edge core + opposite small corner (DSE+CNW).
  {
    BorderArtHarness h(0); h.fillGrass(8, 8, 28, 28);
    h.settings.updateExperimentalAutoborder([](auto &exp) {
      exp.border_art_edge_style = BorderArtEdgeStyle::SharpJagged; exp.border_art_allow_ground_core = false;
    });
    const auto &exp = h.settings.getExperimentalAutoborder();
    const std::vector<Position> vSingle{{25, 25, 7}};
    applyDiffs(h.map, planDualGridBorderArtFromVertices(h.map, *h.dirt, vSingle, exp, h.dirtCtx(), 1u));
    require(sortedItemIds(h.map.getTile({25, 25, 7})) == Ids{2108}, "initial hollow 1-vertex must place DNW at (25,25)");
    std::vector<Position> v3x3;
    for (int32_t y = 24; y <= 26; ++y)
      for (int32_t x = 24; x <= 26; ++x) v3x3.emplace_back(x, y, 7);
    applyDiffs(h.map, planDualGridBorderArtFromVertices(h.map, *h.dirt, v3x3, exp, h.dirtCtx(), 1u));
    require(tileIds(h.map.getTile({25, 25, 7})) == Ids{100},
            "2nd hollow stamp turning (25,25) into a 4-edge core must clear its own interior border");

    const std::vector<Position> oppVerts{{10, 10, 7}, {11, 12, 7}};
    applyDiffs(h.map, planDualGridBorderArtFromVertices(h.map, *h.dirt, oppVerts, exp, h.dirtCtx(), 1u));
    require(hasGroundId(h.map.getTile({10, 11, 7}), 100) && sortedItemIds(h.map.getTile({10, 11, 7})) == Ids{2104, 2111},
            "SharpJagged single-diagonal (10,11) must combine DSE (2111) with opposite small corner CNW (2104)");
  }
}

void testDetailStampPatternsParityVoidAutoBorderOffAndDrag() {
  for (const auto pattern : {BorderArtStampPattern::MicroPatch, BorderArtStampPattern::BranchingVein}) {
    for (const int brushSz : {0, 1, 2}) {
      BorderArtHarness h(brushSz);
      h.settings.updateExperimentalAutoborder([pattern](auto &exp) {
        exp.border_art_stamp_pattern = pattern; exp.border_art_auto_reroll = true;
      });
      h.preview.rerollSeed();

      const auto relA = captureRelativePreview(h, {12, 12, 7});
      const auto relB = captureRelativePreview(h, {22, 22, 7});
      require(!relA.empty() && relA == relB,
              "DetailStamp preview must stay cursor-relative identical when moving cursor with same seed");

      const auto seedBefore = h.preview.getCurrentSeed();
      const auto committed = requirePreviewMatchesCommit(h, {24, 24, 7}, "DetailStamp void preview/commit");
      const auto seedAfter = h.preview.getCurrentSeed();
      require(seedBefore && seedAfter && *seedBefore != *seedAfter,
              "border_art_auto_reroll=true must advance preview seed after DetailStamp click");
      require(!h.history.undo(&h.map).empty(), "DetailStamp undo failed");
      for (const auto &[pos, _] : committed)
        require(h.map.getTile(pos) == nullptr, "DetailStamp undo on void must restore empty tiles");
      require(!h.history.redo(&h.map).empty(), "DetailStamp redo failed");
      for (const auto &[pos, ids] : committed)
        require(tileIds(h.map.getTile(pos)) == ids, "DetailStamp redo must restore exact stamp");
    }

    // Hollow core (allow_ground_core=false) + AutoBorder (A) OFF: 0 Dirt grounds, pure borders over Grass.
    BorderArtHarness hCore(2); hCore.fillGrass(0, 0, 47, 47);
    hCore.settings.setAutoBorder(false);
    hCore.settings.updateExperimentalAutoborder([pattern](auto &exp) {
      exp.border_art_stamp_pattern = pattern; exp.border_art_allow_ground_core = false;
    });
    for (int k = 0; k < 4; ++k) {
      hCore.preview.rerollSeed();
      requirePreviewMatchesCommit(hCore, {8 + k * 10, 24, 7}, "DetailStamp hollow AutoBorder OFF");
    }
    int borderTiles = 0;
    for (int32_t y = 0; y < 48; ++y)
      for (int32_t x = 0; x < 48; ++x)
        if (const Tile *t = hCore.map.getTile({x, y, 7})) {
          require(!hasGroundId(t, 200), "DetailStamp allow_ground_core=false must place 0 Dirt grounds");
          if (t->getItemCount() > 0) ++borderTiles;
        }
    require(borderTiles > 0, "DetailStamp allow_ground_core=false must still place border tiles");
  }

  // DetailStamp drag commits ONCE at initial click without double-stamp smearing.
  BorderArtHarness hDrag(1);
  hDrag.settings.updateExperimentalAutoborder([](auto &exp) {
    exp.border_art_stamp_pattern = BorderArtStampPattern::MicroPatch; exp.border_art_auto_reroll = false;
  });
  hDrag.preview.rerollSeed();
  const auto expectedFirst = captureAbsolutePreview(hDrag, {20, 20, 7});
  require(!expectedFirst.empty(), "DetailStamp drag initial preview must be non-empty");
  hDrag.ctrl.beginStroke(0, false);
  hDrag.ctrl.continueStroke({20, 20, 7}); hDrag.ctrl.continueStroke({21, 20, 7}); hDrag.ctrl.continueStroke({22, 20, 7});
  require(hDrag.ctrl.endStroke(), "DetailStamp drag stroke failed");
  size_t mapTileCount = 0;
  for (int32_t y = 0; y < 48; ++y)
    for (int32_t x = 0; x < 48; ++x)
      if (const Tile *t = hDrag.map.getTile({x, y, 7}); t && !tileIds(t).empty()) {
        ++mapTileCount;
        require(expectedFirst.contains({x, y, 7}) && tileIds(t) == expectedFirst.at({x, y, 7}),
                "DetailStamp drag must commit ONLY the initial click without smearing");
      }
  require(mapTileCount == expectedFirst.size(), "DetailStamp drag must match single initial stamp");
}

void testEraseBoundsSeedParityAndAltSolidCore() {
  // 1. 12-tile Ctrl+Click erase over Grass (clears 4 diagonals + 8 outer small corners, Undo restores both).
  {
    BorderArtHarness h(0); h.fillGrass(13, 13, 17, 17);
    const std::vector<Position> v1{{15, 15, 7}};
    applyDiffs(h.map, planDualGridBorderArtFromVertices(
                          h.map, *h.dirt, v1, h.settings.getExperimentalAutoborder(), h.dirtCtx(), 1u));
    require(sortedItemIds(h.map.getTile({14, 13, 7})) == Ids{2107} &&
                h.ctrl.eraseBrush({15, 15, 7}, Modifiers::Ctrl),
            "12-tile Border Art Ctrl+Click erase failed");
    for (int32_t y = 13; y <= 17; ++y)
      for (int32_t x = 13; x <= 17; ++x)
        require(tileIds(h.map.getTile({x, y, 7})) == Ids{100},
                "12-tile erase must clear all 4 diagonals and 8 small corners while preserving Grass");
    require(!h.history.undo(&h.map).empty() && sortedItemIds(h.map.getTile({14, 14, 7})) == Ids{2111} &&
                sortedItemIds(h.map.getTile({14, 13, 7})) == Ids{2107},
            "Undo of Border Art erase must restore diagonals and small corners");

    // Map corner bounds safety at (0,0,7) and (47,47,7).
    for (const Position corner : {Position{0, 0, 7}, Position{47, 47, 7}}) {
      for (const auto style : {BorderArtEdgeStyle::SharpJagged, BorderArtEdgeStyle::Clean45}) {
        h.settings.updateExperimentalAutoborder([style](auto &exp) {
          exp.border_art_edge_style = style; exp.border_art_stamp_pattern = BorderArtStampPattern::BranchingVein;
        });
        h.preview.rerollSeed(); h.preview.updateCursor(corner); h.preview.prepare();
        require(!h.preview.getPreviewTiles().empty() && h.ctrl.applyBrush(corner), "Border Art corner preview/apply failed");
        require(h.ctrl.eraseBrush(corner, Modifiers::Ctrl), "Border Art corner erase failed");
      }
    }
    for (const Position oob : {Position{-1, 0, 7}, Position{0, -1, 7}, Position{-1, -1, 7},
                               Position{48, 47, 7}, Position{47, 48, 7}, Position{48, 48, 7}})
      require(h.map.getTile(oob) == nullptr, "Border Art at map corners must never create OOB tiles");
  }

  // 2. Un-rerolled multi-variant (seedNonce_ == 0) preview == micro-drag commit parity.
  {
    BorderArtHarness h(0);
    ::TestHarness::setTestBrush(h.ctrl, makeGroundBrush(h.reg, "mv_dirt", 300, 20, 3100, 3));
    const auto expected = captureAbsolutePreview(h, {15, 15, 7});
    h.ctrl.beginStroke(0, false); h.ctrl.continueStroke({15, 15, 7});
    require(!expected.empty() && h.ctrl.endStroke(), "multi-variant micro-drag failed");
    for (const auto &[pos, ids] : expected)
      require(tileIds(h.map.getTile(pos)) == ids, "un-rerolled multi-variant preview must match micro-drag 100%");
  }

  // 3. 1x1 void-center Ctrl+Click erase clears incident border tiles even when cursor tile is nullptr.
  {
    BorderArtHarness h(0);
    const std::vector<Position> vVoid{{30, 30, 7}};
    applyDiffs(h.map, planDualGridBorderArtFromVertices(
                          h.map, *h.dirt, vVoid, h.settings.getExperimentalAutoborder(), h.dirtCtx(), 1u));
    h.map.removeTile({30, 30, 7}); h.map.markChanged();
    require(h.map.getTile({30, 30, 7}) == nullptr && h.ctrl.eraseBrush({30, 30, 7}, Modifiers::Ctrl),
            "void-center Border Art Ctrl+Click erase failed");
    for (const Position p : {Position{29, 29, 7}, Position{30, 29, 7}, Position{29, 30, 7}, Position{29, 28, 7}})
      require(tileIds(h.map.getTile(p)).empty(), "void-center erase must clear incident border tiles");
  }

  // 4. Clean45 + allow_ground_core=true with Modifiers::Alt on heterogeneous substrate (void + Grass).
  {
    BorderArtHarness h(1); h.fillGrass(10, 10, 22, 22);
    h.map.removeTile({16, 16, 7});
    h.map.getTile({15, 16, 7})->addItem(std::make_unique<Item>(2100));
    h.map.markChanged();
    h.settings.updateExperimentalAutoborder([](auto &exp) {
      exp.border_art_edge_style = BorderArtEdgeStyle::Clean45; exp.border_art_allow_ground_core = true;
    });
    const auto &exp = h.settings.getExperimentalAutoborder();
    requirePreviewMatchesCommit(h, {16, 16, 7}, "Clean45 Alt DetailStamp", Modifiers::Alt);

    std::vector<Position> v3x3;
    for (int32_t y = 15; y <= 17; ++y)
      for (int32_t x = 15; x <= 17; ++x) v3x3.emplace_back(x, y, 7);
    h.map.clear(); h.fillGrass(10, 10, 22, 22);
    h.map.removeTile({16, 16, 7});
    h.map.getTile({15, 16, 7})->addItem(std::make_unique<Item>(2100));
    applyDiffs(h.map, planDualGridBorderArtFromVertices(h.map, *h.dirt, v3x3, exp, h.dirtCtx(Modifiers::Alt), 1u));
    const auto adjIds = sortedItemIds(h.map.getTile({15, 16, 7}));
    require(hasGroundId(h.map.getTile({16, 16, 7}), 200) && hasGroundId(h.map.getTile({15, 16, 7}), 200) &&
                std::find(adjIds.begin(), adjIds.end(), 2100u) == adjIds.end(),
            "Clean45 Alt on heterogeneous void/Grass must place solid Dirt cores without half-stripped borders");
  }
}

} // namespace

TME_TEST_MAIN(DualGridBorderArtTests) {
  try {
    testSessionOnlyConfigAndDefaults();
    testExactVertexDiamondSharpCleanHollowAndOppositeCorner();
    testDetailStampPatternsParityVoidAutoBorderOffAndDrag();
    testEraseBoundsSeedParityAndAltSolidCore();
    std::cout << "DualGridBorderArtTests passed\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "DualGridBorderArtTests failed: " << ex.what() << "\n";
    return 1;
  }
}
