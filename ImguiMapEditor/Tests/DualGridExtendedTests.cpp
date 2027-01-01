#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Brushes/Core/AutoborderExperimentalConfig.h"
#include "Services/Autoborder/DualGridBorderPlanner.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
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
#include <stdexcept>
#include <string>
#include <string_view>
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

Ids tileIds(const Tile *t) {
  Ids out; if (!t) return out;
  if (const auto *g = t->getGround()) out.push_back(g->getServerId());
  for (const auto &it : t->getItems()) if (it) out.push_back(it->getServerId());
  return out;
}

Ids sortedItemIds(const Tile *t) {
  Ids out; if (!t) return out;
  for (const auto &it : t->getItems()) if (it) out.push_back(it->getServerId());
  std::sort(out.begin(), out.end());
  return out;
}

bool hasGroundId(const Tile *t, uint32_t id) { return t && t->getGround() && t->getGround()->getServerId() == id; }

bool hasItemId(const Tile *t, uint32_t id) {
  if (!t) return false;
  for (const auto &it : t->getItems()) if (it && it->getServerId() == id) return true;
  return false;
}

void applyDiffs(ChunkedMap &map, const TileDiffList &diffs) {
  for (const auto &d : diffs) {
    if (d.after) map.setTile(d.position, d.after->clone());
    else map.removeTile(d.position);
  }
  map.markChanged();
}

static constexpr EdgeType kAllEdges[12] = {
    EdgeType::N, EdgeType::E, EdgeType::S, EdgeType::W, EdgeType::CNW, EdgeType::CNE,
    EdgeType::CSW, EdgeType::CSE, EdgeType::DNW, EdgeType::DNE, EdgeType::DSW, EdgeType::DSE};

BorderBlock makeFullBlock(BrushRegistry &reg, uint16_t base) {
  BorderBlock blk; blk.setTemplateId(base);
  for (uint16_t i = 0; i < 12u; ++i) blk.addItem(kAllEdges[i], static_cast<uint16_t>(base + i), 10);
  reg.registerBorderTemplate(base, blk);
  return blk;
}

GroundBrush *makeGround(BrushRegistry &reg, std::string name, uint16_t groundId, int z,
                        uint16_t borderBase = 0, bool outer = true) {
  auto ptr = std::make_unique<GroundBrush>(std::move(name), groundId, reg);
  ptr->setZOrder(z); ptr->addGroundItem(groundId, 10);
  if (borderBase != 0) ptr->addBorderRule({.block = makeFullBlock(reg, borderBase), .outer = outer});
  auto *raw = ptr.get(); reg.addBrush(std::move(ptr));
  return raw;
}

CarpetBrush *makeCarpet(BrushRegistry &reg, std::string name, uint16_t centerId, uint16_t baseId, uint16_t count) {
  auto ptr = std::make_unique<CarpetBrush>(std::move(name), centerId, reg);
  ptr->addAlignedItem(EdgeType::Center, centerId, 10);
  for (uint16_t i = 0; i < count; ++i) ptr->addAlignedItem(kAllEdges[i], static_cast<uint16_t>(baseId + i), 10);
  auto *raw = ptr.get(); reg.addBrush(std::move(ptr));
  return raw;
}

struct ExtHarness {
  ClientDataService cd; BrushRegistry reg; ChunkedMap map; History::HistoryManager history;
  BrushSettingsService settings; PreviewService preview; BrushPreviewFactory previewFactory; BrushController ctrl;
  explicit ExtHarness(int brushSize = 0, int dim = 48) {
    map.createNew(static_cast<uint16_t>(dim), static_cast<uint16_t>(dim), 1098);
    settings.setStandardSize(brushSize); settings.setAutoBorder(true); reg.setClientDataService(&cd);
    ctrl.initialize(&map, &history, &cd); ctrl.setBrushRegistry(&reg); ctrl.setBrushSettingsService(&settings);
    ctrl.setPreviewService(&preview); ctrl.setPreviewFactory(&previewFactory);
  }
  void fillGrass(const GroundBrush *grass, int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    const DrawContext ctx{.clientData = &cd, .brushRegistry = &reg, .ownerBrushId = reg.getBrushId(grass)};
    for (int32_t y = y0; y <= y1; ++y)
      for (int32_t x = x0; x <= x1; ++x) grass->placeGroundTile(*map.getOrCreateTile({x, y, 7}), ctx);
    map.markChanged();
  }
  DrawContext makeCtx(const IBrush *b) {
    return {.brushSettings = &settings, .clientData = &cd, .brushRegistry = &reg,
            .ownerBrushId = reg.getBrushId(b), .experimentalConfig = &settings.getExperimentalAutoborder()};
  }
};

std::map<Position, Ids> captureAbsPreview(ExtHarness &h, Position cursor) {
  h.preview.updateCursor(cursor);
  h.preview.prepare();
  std::map<Position, Ids> expected;
  for (const auto &pt : h.preview.getPreviewTiles()) {
    const Position absPos{cursor.x + pt.relativePosition.x, cursor.y + pt.relativePosition.y,
                          static_cast<int16_t>(cursor.z + pt.relativePosition.z)};
    for (const auto &it : pt.items) expected[absPos].push_back(it.itemId);
  }
  return expected;
}

std::map<Position, Ids> requirePreviewMatchesCommit(ExtHarness &h, Position cursor, std::string_view label) {
  const auto expected = captureAbsPreview(h, cursor);
  require(!expected.empty() && h.ctrl.applyBrush(cursor), std::string(label).append(": preview/commit failed"));
  for (const auto &[pos, ids] : expected)
    require(tileIds(h.map.getTile(pos)) == ids, std::string(label).append(": preview/commit mismatch"));
  return expected;
}

void testConfigDefaultsAndSessionOnly() {
  auto isDefault = [](const AutoborderExperimentalConfig &c) {
    return !c.hasAnyEnabled() && !c.enable_border_art &&
           c.border_art_edge_style == BorderArtEdgeStyle::SharpJagged &&
           c.border_art_stamp_pattern == BorderArtStampPattern::MicroPatch &&
           c.border_art_allow_ground_core && c.border_art_auto_reroll &&
           !c.border_art_no_stacked_diagonals && !c.border_art_invert_inner_outer;
  };
  AutoborderExperimentalConfig def;
  require(isDefault(def), "Wave 9A AutoborderExperimentalConfig defaults mismatch");
  BrushSettingsService s1;
  s1.updateExperimentalAutoborder([](auto &exp) {
    exp.enable_border_art = exp.border_art_no_stacked_diagonals = exp.border_art_invert_inner_outer = true;
    exp.border_art_edge_style = BorderArtEdgeStyle::Clean45;
    exp.border_art_stamp_pattern = BorderArtStampPattern::BranchingVein;
    exp.border_art_allow_ground_core = exp.border_art_auto_reroll = false;
  });
  const auto &exp = s1.getExperimentalAutoborder();
  require(exp.hasAnyEnabled(), "hasAnyEnabled() must be true when enable_border_art is set");
  const auto tmpCfg = std::filesystem::temp_directory_path() / "tme_dual_grid_ext_cfg_test.toml";
  struct G { const std::filesystem::path &p; ~G() { std::error_code e; std::filesystem::remove(p, e); } } g{tmpCfg};
  { std::error_code e; std::filesystem::remove(tmpCfg, e); ConfigService w; w.setConfigPath(tmpCfg); s1.saveToConfig(w); }
  BrushSettingsService s2;
  { ConfigService r; r.setConfigPath(tmpCfg); require(r.load(), "ext tmp cfg load failed"); s2.loadFromConfig(r); }
  require(isDefault(s2.getExperimentalAutoborder()), "Wave 9A toggles must stay session-only across save/load");
  s1.resetExperimentalAutoborder();
  require(isDefault(exp), "resetExperimentalAutoborder() must restore all Wave 9A defaults");
}

void testNoStackedDiagonalsAndOverlapGroundProtection() {
  ExtHarness h(1);
  auto *grass = makeGround(h.reg, "sea_grass", 100, 10);
  auto *sea = makeGround(h.reg, "sea", 4608, 20, 4644, true);
  h.fillGrass(grass, 6, 6, 44, 44);
  h.settings.updateExperimentalAutoborder([](auto &exp) {
    exp.enable_border_art = exp.border_art_no_stacked_diagonals = true;
  });
  const auto &exp = h.settings.getExperimentalAutoborder(); ::TestHarness::setTestBrush(h.ctrl, sea);
  applyDiffs(h.map, planDualGridBorderArtFromVertices(
      h.map, *sea, std::vector<Position>{{10, 10, 7}, {11, 11, 7}, {12, 12, 7}, {13, 13, 7}}, exp, h.makeCtx(sea), 1u));
  applyDiffs(h.map, planDualGridBorderArtFromVertices(
      h.map, *sea, std::vector<Position>{{20, 10, 7}, {22, 12, 7}}, exp, h.makeCtx(sea), 1u));
  for (int32_t y = 7; y <= 16; ++y)
    for (int32_t x = 7; x <= 26; ++x)
      require(h.map.getTile({x, y, 7})->getItemCount() <= 1, "no_stacked_diagonals diag/saddle must keep <=1 border/tile");
  require(hasGroundId(h.map.getTile({10, 10, 7}), 4608), "diagonal sea must place sea ground core");
  h.preview.rerollSeed();
  for (const auto &[pos, _] : requirePreviewMatchesCommit(h, {30, 15, 7}, "sea DetailStamp no_stacked"))
    require(h.map.getTile(pos)->getItemCount() <= 1, "DetailStamp no_stacked must keep <=1 border/tile");
  const DrawContext seaCtx = h.makeCtx(sea);
  for (int32_t y = 24; y <= 26; ++y)
    for (int32_t x = 24; x <= 26; ++x) sea->placeGroundTile(*h.map.getOrCreateTile({x, y, 7}), seaCtx);
  h.map.markChanged();
  applyDiffs(h.map, planDualGridBorderArtFromVertices(h.map, *sea, std::vector<Position>{{24, 24, 7}}, exp, seaCtx, 1u));
  for (int32_t y = 24; y <= 26; ++y)
    for (int32_t x = 24; x <= 26; ++x)
      require(hasGroundId(h.map.getTile({x, y, 7}), 4608) && h.map.getTile({x, y, 7})->getItemCount() == 0,
              "overlapping sea border art must never place outer shore borders onto existing sea ground");
  require(hasGroundId(h.map.getTile({23, 23, 7}), 100) && h.map.getTile({23, 23, 7})->getItemCount() == 1,
          "adjacent grass outside sea block must still receive outer shore border");
}

void testLavaInnerBorderAndOuterInvertWithoutRimGround() {
  ExtHarness h(0);
  auto *grass = makeGround(h.reg, "lv_grass", 100, 10);
  auto *lava = makeGround(h.reg, "lava", 598, 20, 4808, false);
  const auto res = resolveDualGridBorderBlockEx(*lava);
  require(res.block != nullptr && res.isInner, "resolveDualGridBorderBlockEx must classify inner-only lava");
  h.fillGrass(grass, 6, 6, 44, 44);
  h.settings.updateExperimentalAutoborder([](auto &exp) {
    exp.enable_border_art = true; exp.border_art_edge_style = BorderArtEdgeStyle::Clean45;
  });
  const auto &exp = h.settings.getExperimentalAutoborder(); ::TestHarness::setTestBrush(h.ctrl, lava);
  const std::vector<Position> v2{{10, 10, 7}, {11, 10, 7}};
  applyDiffs(h.map, planDualGridBorderArtFromVertices(h.map, *lava, v2, exp, h.makeCtx(lava), 1u));
  require(hasGroundId(h.map.getTile({9, 8, 7}), 598) && sortedItemIds(h.map.getTile({9, 8, 7})) == Ids{4816} &&
              hasGroundId(h.map.getTile({10, 8, 7}), 598) && sortedItemIds(h.map.getTile({10, 8, 7})) == Ids{4808} &&
              hasGroundId(h.map.getTile({9, 9, 7}), 598) && sortedItemIds(h.map.getTile({9, 9, 7})) == Ids{4812} &&
              tileIds(h.map.getTile({10, 9, 7})) == Ids{598} && tileIds(h.map.getTile({10, 10, 7})) == Ids{598} &&
              tileIds(h.map.getTile({8, 8, 7})) == Ids{100} && tileIds(h.map.getTile({10, 7, 7})) == Ids{100},
          "lava auto-inversion must put DNW/N/CNW on lava rim, borderless lava on cores, and 0 borders outside");
  applyDiffs(h.map, planDualGridBorderArtFromVertices(h.map, *lava, std::vector<Position>{{10, 9, 7}}, exp, h.makeCtx(lava), 1u));
  require(tileIds(h.map.getTile({10, 9, 7})) == Ids{598}, "overlapping lava must keep interior lava borderless");

  // Hollow lava core (allow_ground_core=false) keeps interior cores Grass while rim keeps lava+border.
  {
    ExtHarness hh(0); auto *g2 = makeGround(hh.reg, "lvh_grass", 100, 10);
    auto *l2 = makeGround(hh.reg, "lvh_lava", 598, 20, 4808, false); hh.fillGrass(g2, 6, 6, 16, 16);
    hh.settings.updateExperimentalAutoborder([](auto &e2) {
      e2.enable_border_art = true; e2.border_art_edge_style = BorderArtEdgeStyle::Clean45; e2.border_art_allow_ground_core = false;
    });
    const auto &e2 = hh.settings.getExperimentalAutoborder();
    applyDiffs(hh.map, planDualGridBorderArtFromVertices(hh.map, *l2, v2, e2, hh.makeCtx(l2), 1u));
    require(tileIds(hh.map.getTile({10, 9, 7})) == Ids{100} && tileIds(hh.map.getTile({10, 10, 7})) == Ids{100} &&
                hasGroundId(hh.map.getTile({9, 8, 7}), 598) && hasItemId(hh.map.getTile({9, 8, 7}), 4816),
            "hollow lava must keep cores Grass while rim keeps lava ground + inverted border");
  }

  // Lava DetailStamp preview==commit + Undo/Redo + deterministic 12-tile Ctrl+Click erase.
  h.preview.rerollSeed();
  const auto lavaStamp = requirePreviewMatchesCommit(h, {20, 20, 7}, "lava DetailStamp");
  require(!h.history.undo(&h.map).empty(), "lava undo failed");
  for (const auto &[p, _] : lavaStamp) require(tileIds(h.map.getTile(p)) == Ids{100}, "lava undo must restore Grass");
  require(!h.history.redo(&h.map).empty(), "lava redo failed");
  for (const auto &[p, ids] : lavaStamp) require(tileIds(h.map.getTile(p)) == ids, "lava redo mismatch");

  const std::vector<Position> vErase{{30, 12, 7}};
  applyDiffs(h.map, planDualGridBorderArtFromVertices(h.map, *lava, vErase, exp, h.makeCtx(lava), 1u));
  require(hasGroundId(h.map.getTile({29, 10, 7}), 598) && h.ctrl.eraseBrush({30, 12, 7}, Modifiers::Ctrl) &&
              h.map.getTile({29, 10, 7}) == nullptr && tileIds(h.map.getTile({28, 9, 7})) == Ids{100},
          "lava Ctrl+Click erase must clear stamped lava tiles while preserving outside grass");

  // 2. Outer brush (sea, resolved.isInner == false) with Invert Inner/Outer = true:
  //    - allow_ground_core=false: ZERO sea ground anywhere (hollow inverted border ring over Grass).
  //    - allow_ground_core=true: interior hole & rim stay Grass 100; exterior rim-adjacent tiles get sea ground 4608!
  for (const bool allowCore : {false, true}) {
    ExtHarness ho(1); auto *go = makeGround(ho.reg, "inv_grass", 100, 10);
    auto *so = makeGround(ho.reg, "inv_sea", 4608, 20, 4644, true); ho.fillGrass(go, 6, 6, 36, 36);
    ho.settings.updateExperimentalAutoborder([allowCore](auto &eo) {
      eo.enable_border_art = true; eo.border_art_edge_style = BorderArtEdgeStyle::Clean45;
      eo.border_art_invert_inner_outer = true; eo.border_art_allow_ground_core = allowCore;
    });
    const auto &eo = ho.settings.getExperimentalAutoborder();
    ::TestHarness::setTestBrush(ho.ctrl, so);
    applyDiffs(ho.map, planDualGridBorderArtFromVertices(ho.map, *so, v2, eo, ho.makeCtx(so), 1u));
    // Rim tiles (9,8)=DNW(4652), (10,8)=N(4644), (9,9)=CNW(4648) MUST preserve Grass 100 (NEVER sea ground 4608!).
    // Interior hole tiles (10,9) & (10,10) MUST ALSO remain hollow Grass 100 in both modes!
    require(hasGroundId(ho.map.getTile({9, 8, 7}), 100) && sortedItemIds(ho.map.getTile({9, 8, 7})) == Ids{4652} &&
                hasGroundId(ho.map.getTile({10, 8, 7}), 100) && sortedItemIds(ho.map.getTile({10, 8, 7})) == Ids{4644} &&
                hasGroundId(ho.map.getTile({9, 9, 7}), 100) && sortedItemIds(ho.map.getTile({9, 9, 7})) == Ids{4648} &&
                tileIds(ho.map.getTile({10, 9, 7})) == Ids{100} && tileIds(ho.map.getTile({10, 10, 7})) == Ids{100},
            "inverted outer brush must keep both rim and interior hole free of sea ground");
    if (!allowCore) {
      for (int32_t y = 6; y <= 16; ++y)
        for (int32_t x = 6; x <= 16; ++x)
          require(!hasGroundId(ho.map.getTile({x, y, 7}), 4608),
                  "inverted outer brush with allow_ground_core=false must place ZERO sea ground anywhere");
    } else {
      for (const Position ext : {Position{10, 7, 7}, Position{10, 12, 7}, Position{7, 9, 7}, Position{13, 9, 7}})
        require(tileIds(ho.map.getTile(ext)) == Ids{4608},
                "inverted outer brush with allow_ground_core=true must place sea ground on N/S/W/E exterior rim tiles");
    }
    ho.preview.rerollSeed();
    const auto ds = requirePreviewMatchesCommit(ho, {26, 26, 7}, "inverted outer DetailStamp");
    int extGroundCount = 0;
    for (const auto &[p, _] : ds) {
      const Tile *t = ho.map.getTile(p);
      if (!allowCore) {
        require(!hasGroundId(t, 4608), "inverted outer DetailStamp hollow must place 0 sea grounds");
      } else {
        if (t->getItemCount() > 0) require(hasGroundId(t, 100), "inverted outer DetailStamp rim must never place sea ground");
        if (hasGroundId(t, 4608)) ++extGroundCount;
      }
    }
    if (allowCore) require(extGroundCount > 0, "inverted outer DetailStamp core=true must place exterior sea ground");
  }
}

void testMountain25DCliffAutoFallback() {
  ExtHarness h(0);
  auto *grass = makeGround(h.reg, "mt_grass", 100, 10);
  auto *dirt = makeGround(h.reg, "mt_dirt", 200, 15, 2100, true);
  auto mtPtr = std::make_unique<GroundBrush>("mountain", 919, h.reg);
  mtPtr->setZOrder(30); mtPtr->addGroundItem(919, 10);
  BorderBlock partialInner; partialInner.setTemplateId(9200);
  partialInner.addItem(EdgeType::E, 9201, 10); partialInner.addItem(EdgeType::S, 9202, 10);
  partialInner.addItem(EdgeType::DNE, 9209, 10); partialInner.addItem(EdgeType::DSW, 9210, 10);
  partialInner.addItem(EdgeType::DSE, 9211, 10);
  h.reg.registerBorderTemplate(9200, partialInner);
  mtPtr->addBorderRule({.block = partialInner, .outer = false});
  mtPtr->addBorderRule({.block = makeFullBlock(h.reg, 9300), .outer = true});
  auto *mountain = mtPtr.get(); h.reg.addBrush(std::move(mtPtr));

  require(is25DCliffGroundBrush(*mountain) && !is25DCliffGroundBrush(*grass) && !is25DCliffGroundBrush(*dirt),
          "is25DCliffGroundBrush must detect partial-inner/dual-rule mountain only");

  h.fillGrass(grass, 6, 6, 44, 44);
  h.settings.updateExperimentalAutoborder([](auto &exp) { exp.enable_border_art = true; });
  const auto &exp = h.settings.getExperimentalAutoborder();
  ::TestHarness::setTestBrush(h.ctrl, mountain);

  // 1. Deterministic 1-vertex mountain stamp + 16-tile Ctrl+Click erase clearing optionalBorder & all 4 outer corners.
  const std::vector<Position> v1{{15, 15, 7}};
  applyDiffs(h.map, planDualGridBorderArtFromVertices(h.map, *mountain, v1, exp, h.makeCtx(mountain), 1u));
  require(hasGroundId(h.map.getTile({14, 14, 7}), 919) && hasGroundId(h.map.getTile({15, 15, 7}), 919) &&
              hasItemId(h.map.getTile({15, 15, 7}), 9211) && hasGroundId(h.map.getTile({13, 13, 7}), 100) &&
              h.map.getTile({13, 13, 7})->getItemCount() > 0,
          "2.5D cliff must place 919 ground + 3D inner wall DSE + outer rim including corners");
  h.map.getTile({15, 15, 7})->setOptionalBorder(true);
  require(h.ctrl.eraseBrush({15, 15, 7}, Modifiers::Ctrl), "mountain 16-tile Ctrl+Click erase failed");
  for (int32_t y = 13; y <= 16; ++y)
    for (int32_t x = 13; x <= 16; ++x) {
      const Tile *t = h.map.getTile({x, y, 7});
      const bool inner = (x == 14 || x == 15) && (y == 14 || y == 15);
      require(inner ? (t == nullptr || (tileIds(t).empty() && !t->hasOptionalBorder()))
                    : (tileIds(t) == Ids{100} && !t->hasOptionalBorder()),
              "2.5D cliff 16-tile erase must clear inner cores, optionalBorder, and all 12 outer rim corners");
    }

  // 2. DetailStamp preview == commit + Undo/Redo.
  h.settings.setStandardSize(1);
  h.settings.updateExperimentalAutoborder([](auto &e) { e.border_art_stamp_pattern = BorderArtStampPattern::MicroPatch; });
  h.preview.rerollSeed();
  const auto mtStamp = requirePreviewMatchesCommit(h, {28, 28, 7}, "mountain DetailStamp");
  require(!h.history.undo(&h.map).empty(), "mountain DetailStamp undo failed");
  for (const auto &[p, _] : mtStamp) require(tileIds(h.map.getTile(p)) == Ids{100}, "mountain undo must restore Grass");
  require(!h.history.redo(&h.map).empty(), "mountain DetailStamp redo failed");
  for (const auto &[p, ids] : mtStamp) require(tileIds(h.map.getTile(p)) == ids, "mountain redo mismatch");

  // 3. AutoBorder (A) OFF on 2.5D cliff: preview == commit & zero rebuilt cliff borders outside placed 919 footprint.
  h.settings.setAutoBorder(false); h.preview.rerollSeed();
  const auto mtOff = requirePreviewMatchesCommit(h, {35, 35, 7}, "mountain DetailStamp AutoBorder OFF");
  for (const auto &[p, _] : mtOff)
    require(tileIds(h.map.getTile(p)) == Ids{919}, "2.5D cliff AutoBorder OFF must only place bare 919 ground");
  for (int32_t y = 32; y <= 38; ++y)
    for (int32_t x = 32; x <= 38; ++x)
      if (!mtOff.contains({x, y, 7}))
        require(tileIds(h.map.getTile({x, y, 7})) == Ids{100}, "2.5D cliff AutoBorder OFF must not rebuild exterior borders");
}

void testCarpetBrushDualGridArt() {
  ExtHarness h(0);
  auto *grass = makeGround(h.reg, "cp_grass", 100, 10);
  auto *gravel = makeCarpet(h.reg, "loose gravel", 7000, 7001, 12);
  auto *rectCarpet = makeCarpet(h.reg, "rect carpet", 7100, 7101, 8);
  require(supportsDualGridCarpet(*gravel) && !supportsDualGridCarpet(*rectCarpet),
          "supportsDualGridCarpet must require all 4 diagonal edges");
  h.fillGrass(grass, 6, 6, 38, 38);
  h.settings.updateExperimentalAutoborder([](auto &e) {
    e.enable_border_art = true; e.border_art_edge_style = BorderArtEdgeStyle::Clean45;
  });
  const auto &exp = h.settings.getExperimentalAutoborder(); ::TestHarness::setTestBrush(h.ctrl, gravel);
  auto stampG = [&](std::vector<Position> vs) {
    applyDiffs(h.map, planDualGridCarpetArtFromVertices(h.map, *gravel, vs, exp, h.makeCtx(gravel), 1u));
  };

  // 1. Exact vertex geometry: Center preserves Grass, overlap preserves Center, hollow=0 Center, Invert=exterior Center.
  stampG({{10, 10, 7}, {11, 10, 7}});
  require(hasGroundId(h.map.getTile({10, 9, 7}), 100) && sortedItemIds(h.map.getTile({10, 9, 7})) == Ids{7000},
          "Carpet core must place Center item preserving Grass ground underneath");
  stampG({{10, 8, 7}}); require(sortedItemIds(h.map.getTile({10, 9, 7})) == Ids{7000}, "overlap carpet Center");
  h.settings.updateExperimentalAutoborder([](auto &e) { e.border_art_allow_ground_core = false; });
  stampG({{18, 10, 7}, {19, 10, 7}});
  require(tileIds(h.map.getTile({18, 9, 7})) == Ids{100} && hasItemId(h.map.getTile({17, 9, 7}), 7012), "hollow carpet");
  h.settings.updateExperimentalAutoborder([](auto &e) {
    e.border_art_allow_ground_core = true; e.border_art_invert_inner_outer = true;
  });
  stampG({{26, 10, 7}, {27, 10, 7}});
  require(hasGroundId(h.map.getTile({25, 8, 7}), 100) && sortedItemIds(h.map.getTile({25, 8, 7})) == Ids{7009} &&
          tileIds(h.map.getTile({26, 9, 7})) == Ids{100} && tileIds(h.map.getTile({26, 10, 7})) == Ids{100}, "Inv Carpet rim/hole");
  for (const Position ext : {Position{26, 7, 7}, Position{26, 12, 7}, Position{23, 9, 7}, Position{29, 9, 7}})
    require(hasGroundId(h.map.getTile(ext), 100) && sortedItemIds(h.map.getTile(ext)) == Ids{7000}, "Inv Carpet ext core");
  h.settings.updateExperimentalAutoborder([](auto &e) { e.border_art_invert_inner_outer = false; });
  h.settings.setAutoBorder(false); h.preview.rerollSeed();
  const auto cpStamp = requirePreviewMatchesCommit(h, {15, 24, 7}, "Carpet DetailStamp AutoBorder OFF");
  require(!h.history.undo(&h.map).empty(), "Carpet undo failed");
  for (const auto &[p, _] : cpStamp) require(tileIds(h.map.getTile(p)) == Ids{100}, "Carpet undo must restore Grass");
  require(!h.history.redo(&h.map).empty(), "Carpet redo failed");
  for (const auto &[p, ids] : cpStamp) require(tileIds(h.map.getTile(p)) == ids, "Carpet redo mismatch");
  h.settings.updateExperimentalAutoborder([](auto &e) { e.border_art_auto_reroll = false; }); h.preview.rerollSeed();
  const auto dragExp = captureAbsPreview(h, {26, 24, 7});
  h.ctrl.beginStroke(0, false); h.ctrl.continueStroke({26, 24, 7}); h.ctrl.continueStroke({27, 24, 7});
  require(h.ctrl.endStroke(), "Carpet single-stamp drag failed");
  for (const auto &[p, ids] : dragExp) require(tileIds(h.map.getTile(p)) == ids, "Carpet drag stamp mismatch");
  for (int32_t y = 20; y <= 28; ++y) for (int32_t x = 22; x <= 32; ++x)
    if (!dragExp.contains({x, y, 7})) require(tileIds(h.map.getTile({x, y, 7})) == Ids{100}, "Carpet drag smeared");
  stampG({{15, 33, 7}});
  require(hasItemId(h.map.getTile({14, 32, 7}), 7012) && h.ctrl.eraseBrush({15, 33, 7}, Modifiers::Ctrl) &&
          tileIds(h.map.getTile({14, 32, 7})) == Ids{100}, "Carpet Ctrl+Click erase");
  h.settings.setAutoBorder(true); ::TestHarness::setTestBrush(h.ctrl, rectCarpet);
  require(h.ctrl.applyBrush({34, 34, 7}) && sortedItemIds(h.map.getTile({34, 34, 7})) == Ids{7100} &&
          tileIds(h.map.getTile({33, 33, 7})) == Ids{100}, "rect carpet fallback");
}

void testOverlappingPatchBorderFusion() {
  ExtHarness h(0);
  auto *grass = makeGround(h.reg, "fs_grass", 100, 10); auto *dirt = makeGround(h.reg, "fs_dirt", 200, 15, 2100, true);
  auto *sea = makeGround(h.reg, "fs_sea", 4608, 18, 4644, true); auto *lava = makeGround(h.reg, "fs_lava", 598, 20, 4808, false);
  h.fillGrass(grass, 4, 4, 42, 42);
  h.settings.updateExperimentalAutoborder([](auto &e) { e.enable_border_art = true; });
  const auto &exp = h.settings.getExperimentalAutoborder();
  auto stampG = [&](const GroundBrush *b, std::vector<Position> vs) {
    applyDiffs(h.map, planDualGridBorderArtFromVertices(h.map, *b, vs, exp, h.makeCtx(b), 1u));
  };

  // 1. Outer Clean45: CNW+CNE->N, N+W->DNW, DNW+DNE->solidGround (allowCore=true) & hollow Grass (allowCore=false).
  h.settings.updateExperimentalAutoborder([](auto &e) {
    e.border_art_edge_style = BorderArtEdgeStyle::Clean45; e.border_art_allow_ground_core = true;
  });
  stampG(dirt, {{10, 9, 7}}); stampG(dirt, {{11, 9, 7}});
  require(sortedItemIds(h.map.getTile({10, 10, 7})) == Ids{2100}, "Clean45 fusion CNW+CNE must yield N");
  stampG(dirt, {{9, 10, 7}, {9, 11, 7}});
  require(sortedItemIds(h.map.getTile({10, 10, 7})) == Ids{2108}, "Clean45 fusion N+W must yield DNW");
  stampG(dirt, {{11, 10, 7}});
  require(tileIds(h.map.getTile({10, 10, 7})) == Ids{200}, "Clean45 fusion DNW+DNE (core=true) must yield ground");
  h.settings.updateExperimentalAutoborder([](auto &e) { e.border_art_allow_ground_core = false; });
  stampG(dirt, {{15, 10, 7}}); stampG(dirt, {{16, 10, 7}});
  require(tileIds(h.map.getTile({15, 10, 7})) == Ids{100}, "Clean45 fusion DNW+DNE (core=false) must yield hollow Grass");

  // 2. Outer SharpJagged: DNW+DNE->{DNW,DNE}, +DSW->ground/hollow, DNW+CSE->{DNW,CSE}; 3. noStacked <= 1/tile.
  h.settings.updateExperimentalAutoborder([](auto &e) {
    e.border_art_edge_style = BorderArtEdgeStyle::SharpJagged; e.border_art_allow_ground_core = true;
  });
  stampG(dirt, {{20, 10, 7}}); stampG(dirt, {{21, 10, 7}});
  require(sortedItemIds(h.map.getTile({20, 10, 7})) == Ids{2108, 2109}, "SharpJagged DNW+DNE must yield {DNW,DNE}");
  stampG(dirt, {{20, 11, 7}});
  require(tileIds(h.map.getTile({20, 10, 7})) == Ids{200}, "SharpJagged {DNW,DNE}+DSW (core=true) must yield ground");
  h.settings.updateExperimentalAutoborder([](auto &e) { e.border_art_allow_ground_core = false; });
  stampG(dirt, {{23, 10, 7}}); stampG(dirt, {{24, 10, 7}}); stampG(dirt, {{23, 11, 7}});
  require(tileIds(h.map.getTile({23, 10, 7})) == Ids{100}, "SharpJagged {DNW,DNE}+DSW (core=false) must yield hollow Grass");
  stampG(dirt, {{27, 10, 7}}); stampG(dirt, {{28, 12, 7}});
  require(sortedItemIds(h.map.getTile({27, 10, 7})) == Ids{2107, 2108}, "SharpJagged DNW+CSE must yield {CSE,DNW}");

  h.settings.updateExperimentalAutoborder([](auto &e) {
    e.border_art_no_stacked_diagonals = true; e.border_art_allow_ground_core = true;
  });
  stampG(dirt, {{33, 10, 7}}); stampG(dirt, {{34, 10, 7}}); stampG(dirt, {{35, 12, 7}});
  for (int32_t y = 7; y <= 15; ++y)
    for (int32_t x = 30; x <= 38; ++x)
      require(h.map.getTile({x, y, 7})->getItemCount() <= 1, "noStacked fusion must keep <=1 border/tile everywhere");
  h.settings.updateExperimentalAutoborder([](auto &e) { e.border_art_no_stacked_diagonals = false; });

  // 4. Inverted outer (sea): N+E->CNE, N+S->open passage, DNW+DNE->N, exterior frame does NOT overwrite Hole A rim!
  h.settings.updateExperimentalAutoborder([](auto &e) {
    e.border_art_edge_style = BorderArtEdgeStyle::Clean45; e.border_art_invert_inner_outer = true;
    e.border_art_allow_ground_core = false;
  });
  stampG(sea, {{10, 24, 7}, {11, 24, 7}}); stampG(sea, {{9, 22, 7}, {9, 23, 7}});
  require(hasGroundId(h.map.getTile({10, 22, 7}), 100) && sortedItemIds(h.map.getTile({10, 22, 7})) == Ids{4649}, "Inv N+E->CNE");
  stampG(sea, {{18, 24, 7}, {19, 24, 7}}); stampG(sea, {{18, 21, 7}, {19, 21, 7}});
  require(tileIds(h.map.getTile({18, 22, 7})) == Ids{100}, "Inverted outer N+S fusion must open borderless passage");
  stampG(sea, {{28, 23, 7}}); stampG(sea, {{25, 23, 7}});
  require(sortedItemIds(h.map.getTile({26, 22, 7})) == Ids{4644}, "Inverted outer DNW+DNE fusion must yield N (4644)");
  h.settings.updateExperimentalAutoborder([](auto &e) { e.border_art_allow_ground_core = true; });
  stampG(sea, {{34, 24, 7}, {35, 24, 7}}); stampG(sea, {{34, 25, 7}, {35, 25, 7}});
  require(hasGroundId(h.map.getTile({34, 22, 7}), 100) && sortedItemIds(h.map.getTile({34, 22, 7})) == Ids{4644}, "Ext frame preserves rim");
  h.settings.updateExperimentalAutoborder([](auto &e) { e.border_art_invert_inner_outer = false; });

  // 5. Lava (align="inner"): N+E->CNE on lava 598, N+S->open lava 598 channel, overlapping DetailStamp preview==commit + Undo/Redo.
  stampG(lava, {{10, 34, 7}, {11, 34, 7}}); stampG(lava, {{9, 32, 7}, {9, 33, 7}});
  require(hasGroundId(h.map.getTile({10, 32, 7}), 598) && sortedItemIds(h.map.getTile({10, 32, 7})) == Ids{4813}, "Lava N+E->CNE");
  stampG(lava, {{18, 34, 7}, {19, 34, 7}}); stampG(lava, {{18, 31, 7}, {19, 31, 7}});
  require(tileIds(h.map.getTile({18, 32, 7})) == Ids{598}, "Lava N+S fusion must open borderless lava 598 channel");
  ::TestHarness::setTestBrush(h.ctrl, lava); h.preview.rerollSeed();
  requirePreviewMatchesCommit(h, {30, 34, 7}, "Lava overlap 1");
  std::map<Position, Ids> afterFirst;
  for (int32_t y = 26; y <= 40; ++y) for (int32_t x = 24; x <= 38; ++x) afterFirst[{x, y, 7}] = tileIds(h.map.getTile({x, y, 7}));
  const auto ov2 = requirePreviewMatchesCommit(h, {31, 34, 7}, "Lava overlap 2");
  require(!h.history.undo(&h.map).empty(), "Lava overlap 2 undo failed");
  for (const auto &[p, ids] : afterFirst) require(tileIds(h.map.getTile(p)) == ids, "Lava undo must restore exact 1st stamp");
  require(!h.history.redo(&h.map).empty(), "Lava overlap 2 redo failed");
  for (const auto &[p, ids] : ov2) require(tileIds(h.map.getTile(p)) == ids, "Lava redo must restore exact fused overlap");

  // 6. CarpetBrush (loose gravel) & 7. AutoBorder (A) fusion gating (ON fuses CNW+CNE->N; OFF overwrites cleanly).
  ExtHarness hc(0); auto *gc = makeGround(hc.reg, "fsc_grass", 100, 10);
  auto *cp = makeCarpet(hc.reg, "fsc_gravel", 7000, 7001, 12);
  auto *dc = makeGround(hc.reg, "fsc_dirt", 200, 15, 2100, true); hc.fillGrass(gc, 6, 6, 38, 38);
  hc.settings.updateExperimentalAutoborder([](auto &ec) {
    ec.enable_border_art = true; ec.border_art_edge_style = BorderArtEdgeStyle::Clean45;
  });
  const auto &ec = hc.settings.getExperimentalAutoborder();
  auto stampCp = [&](std::vector<Position> vs) {
    applyDiffs(hc.map, planDualGridCarpetArtFromVertices(hc.map, *cp, vs, ec, hc.makeCtx(cp), 1u));
  };
  stampCp({{10, 9, 7}}); stampCp({{11, 9, 7}});
  require(hasGroundId(hc.map.getTile({10, 10, 7}), 100) && sortedItemIds(hc.map.getTile({10, 10, 7})) == Ids{7001}, "Carpet CNW+CNE->N");
  stampCp({{18, 10, 7}}); stampCp({{19, 10, 7}});
  require(hasGroundId(hc.map.getTile({18, 10, 7}), 100) && sortedItemIds(hc.map.getTile({18, 10, 7})) == Ids{7000}, "Carpet DNW+DNE->Center");
  hc.settings.setAutoBorder(false); ::TestHarness::setTestBrush(hc.ctrl, dc);
  applyDiffs(hc.map, planDualGridBorderArtFromVertices(hc.map, *dc, std::vector<Position>{{10, 19, 7}}, ec, hc.makeCtx(dc), 1u));
  applyDiffs(hc.map, planDualGridBorderArtFromVertices(hc.map, *dc, std::vector<Position>{{11, 19, 7}}, ec, hc.makeCtx(dc), 1u));
  require(sortedItemIds(hc.map.getTile({10, 20, 7})) == Ids{2105}, "AutoBorder OFF must skip fusion (CNE 2105 overwrites CNW)");
  for (const bool ab : {true, false}) {
    hc.settings.setAutoBorder(ab); hc.preview.rerollSeed();
    const int32_t x = ab ? 22 : 30;
    requirePreviewMatchesCommit(hc, {x, 26, 7}, ab ? "AB=ON overlap 1" : "AB=OFF overlap 1");
    requirePreviewMatchesCommit(hc, {x + 1, 26, 7}, ab ? "AB=ON overlap 2" : "AB=OFF overlap 2");
  }
}

} // namespace

TME_TEST_MAIN(DualGridExtendedTests) {
  try {
    testConfigDefaultsAndSessionOnly(); testNoStackedDiagonalsAndOverlapGroundProtection();
    testLavaInnerBorderAndOuterInvertWithoutRimGround(); testMountain25DCliffAutoFallback();
    testCarpetBrushDualGridArt(); testOverlappingPatchBorderFusion();
    std::cout << "DualGridExtendedTests passed\n"; return 0;
  } catch (const std::exception &ex) { std::cerr << "DualGridExtendedTests failed: " << ex.what() << "\n"; return 1; }
}
