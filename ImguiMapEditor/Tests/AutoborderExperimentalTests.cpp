#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/OptionalBorderBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Brushes/AutoborderFootprintOps.h"
#include "Brushes/Core/AutoborderExperimentalConfig.h"
#include "Services/Autoborder/AutoborderScratch.h"
#include "Services/BrushSettingsService.h"
#include "Services/ConfigService.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include "Services/Preview/BrushPreviewFactory.h"
#include "Services/Preview/PreviewService.h"
#include "UI/Helpers/BrushToolOptionsModel.h"
#include "Tests/TestEntry.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <queue>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Brushes;
using namespace MapEditor::Domain;
using namespace MapEditor::Services;
using namespace MapEditor::Services::Autoborder;
using namespace MapEditor::Services::Preview;

void require(bool cond, std::string_view msg) {
  if (!cond) throw std::runtime_error(std::string(msg));
}

std::vector<uint32_t> tileIds(const Tile *tile) {
  std::vector<uint32_t> ids; if (!tile) return ids;
  if (const auto *g = tile->getGround()) ids.push_back(g->getServerId());
  for (const auto &it : tile->getItems()) if (it) ids.push_back(it->getServerId());
  return ids;
}

bool hasItemId(const Tile *tile, uint16_t id) {
  if (!tile) return false;
  for (const auto &it : tile->getItems()) if (it && it->getServerId() == id) return true;
  return false;
}

GroundBrush *makeGroundBrush(BrushRegistry &reg, std::string name, uint16_t groundId,
                             int zOrder, uint16_t borderBase = 0, bool outer = true,
                             bool includeDiagonals = true, std::string targetName = {}) {
  auto ptr = std::make_unique<GroundBrush>(std::move(name), groundId, reg);
  ptr->setZOrder(zOrder);
  ptr->addGroundItem(groundId, 10);
  if (borderBase != 0) {
    BorderBlock blk;
    blk.setTemplateId(borderBase);
    static constexpr EdgeType kEdges[12] = {
        EdgeType::N, EdgeType::E, EdgeType::S, EdgeType::W,
        EdgeType::CNW, EdgeType::CNE, EdgeType::CSW, EdgeType::CSE,
        EdgeType::DNW, EdgeType::DNE, EdgeType::DSW, EdgeType::DSE};
    const uint16_t count = includeDiagonals ? 12u : 8u;
    for (uint16_t i = 0; i < count; ++i) blk.addItem(kEdges[i], borderBase + i, 1);
    reg.registerBorderTemplate(borderBase, blk);
    ptr->addBorderRule({.block = blk, .outer = outer, .targetName = std::move(targetName)});
  }
  auto *raw = ptr.get();
  reg.addBrush(std::move(ptr));
  return raw;
}

void placeGround(ChunkedMap &map, BrushRegistry &reg, const GroundBrush *b, Position p) {
  b->placeGroundTile(*map.getOrCreateTile(p), {.brushRegistry = &reg, .ownerBrushId = reg.getBrushId(b)});
}

bool isSingle4ConnectedComponent(const std::vector<Position> &positions) {
  if (positions.empty()) return true;
  std::unordered_set<Position> all(positions.begin(), positions.end());
  std::unordered_set<Position> visited;
  std::queue<Position> q;
  q.push(positions.front());
  visited.insert(positions.front());
  while (!q.empty()) {
    const Position p = q.front(); q.pop();
    for (const auto &[dx, dy] : std::initializer_list<std::pair<int32_t, int32_t>>{{0, -1}, {0, 1}, {-1, 0}, {1, 0}}) {
      const Position n{p.x + dx, p.y + dy, p.z};
      if (all.contains(n) && visited.insert(n).second) q.push(n);
    }
  }
  return visited.size() == all.size();
}

struct TestHarness {
  BrushRegistry reg;
  ChunkedMap map;
  History::HistoryManager history;
  BrushSettingsService settings;
  PreviewService preview;
  BrushPreviewFactory previewFactory;
  BrushController ctrl;

  TestHarness(int dim = 48, int brushSize = 0) {
    map.createNew(static_cast<uint16_t>(dim), static_cast<uint16_t>(dim), 1098);
    settings.setStandardSize(brushSize); settings.setAutoBorder(true);
    ctrl.initialize(&map, &history, nullptr);
    ctrl.setBrushRegistry(&reg); ctrl.setBrushSettingsService(&settings);
    ctrl.setPreviewService(&preview); ctrl.setPreviewFactory(&previewFactory);
  }
};

void requirePreviewMatchesCommit(TestHarness &h, Position cursor, std::string_view label) {
  h.preview.updateCursor(cursor);
  h.preview.prepare();
  std::map<Position, std::vector<uint32_t>> predicted;
  for (const auto &pt : h.preview.getPreviewTiles()) {
    const Position absPos{cursor.x + pt.relativePosition.x, cursor.y + pt.relativePosition.y,
                          static_cast<int16_t>(cursor.z + pt.relativePosition.z)};
    for (const auto &it : pt.items) predicted[absPos].push_back(it.itemId);
  }
  require(!predicted.empty() && h.ctrl.applyBrush(cursor), std::string(label).append(": preview/commit failed"));
  for (const auto &[pos, expectedIds] : predicted)
    require(tileIds(h.map.getTile(pos)) == expectedIds, std::string(label).append(": preview/commit mismatch"));
}

template <typename Pred>
bool anyTile(const std::vector<PreviewTileData> &tiles, Pred &&pred) {
  return std::any_of(tiles.begin(), tiles.end(), std::forward<Pred>(pred));
}

void testStrictRmeParityDefaultsAndSessionOnly() {
  AutoborderExperimentalConfig defaultCfg;
  require(!defaultCfg.hasAnyEnabled() && defaultCfg.z_order_mode == ZOrderOverrideMode::StrictRmeParity &&
              defaultCfg.edge_feathering_auto_reroll && !defaultCfg.enable_edge_feathering &&
              !defaultCfg.enable_border_art,
          "AutoborderExperimentalConfig must default to Strict RME Parity with edge_feathering_auto_reroll=true");

  BrushSettingsService s1;
  const uint64_t rev0 = s1.getRevision();
  // Mutual exclusion between Organic Feathering and 45-Deg Border Art.
  s1.updateExperimentalAutoborder([](auto &e) { e.setEdgeFeatheringEnabled(true); });
  const auto &exp = s1.getExperimentalAutoborder();
  require(s1.getRevision() > rev0 && exp.enable_edge_feathering && !exp.enable_border_art,
          "setEdgeFeatheringEnabled(true) must bump revision and clear border art");
  const uint64_t rev1 = s1.getRevision();
  s1.updateExperimentalAutoborder([](auto &e) { e.setEdgeFeatheringEnabled(true); });
  require(s1.getRevision() == rev1, "no-op experimental update must not bump revision");
  s1.updateExperimentalAutoborder([](auto &e) { e.setBorderArtEnabled(true); });
  require(exp.enable_border_art && !exp.enable_edge_feathering, "setBorderArtEnabled(true) must clear feathering");
  s1.updateExperimentalAutoborder([](auto &e) { e.setEdgeFeatheringEnabled(true); });
  require(exp.enable_edge_feathering && !exp.enable_border_art, "re-enabling feathering must clear border art");

  s1.updateExperimentalAutoborder([](auto &e) {
    e.z_order_mode = ZOrderOverrideMode::ForceActiveBrushOnTop;
    e.edge_feathering_auto_reroll = false;
  });
  require(exp.hasAnyEnabled(), "hasAnyEnabled() must return true when experimental toggles are active");

  const auto tmpCfgPath = std::filesystem::temp_directory_path() / "tme_exp_session_test.toml";
  struct Guard {
    const std::filesystem::path &p;
    ~Guard() { std::error_code ec; std::filesystem::remove(p, ec); }
  } guard{tmpCfgPath};
  std::error_code cfgEc;
  std::filesystem::remove(tmpCfgPath, cfgEc);
  {
    ConfigService writer;
    writer.setConfigPath(tmpCfgPath);
    s1.saveToConfig(writer);
  }
  BrushSettingsService s2;
  {
    ConfigService reader;
    reader.setConfigPath(tmpCfgPath);
    require(reader.load(), "exp session temp config must load from disk");
    s2.loadFromConfig(reader);
  }
  require(!s2.getExperimentalAutoborder().hasAnyEnabled() && s2.getExperimentalAutoborder().edge_feathering_auto_reroll,
          "experimental toggles must remain session-only across config save/load");

  s1.resetExperimentalAutoborder();
  require(!exp.hasAnyEnabled() && exp.edge_feathering_auto_reroll,
          "resetExperimentalAutoborder() must clear experimental flags and restore defaults");
}

void testZOrderOverride() {
  TestHarness h(48, 0);
  auto *dirt = makeGroundBrush(h.reg, "zo_dirt", 100, 1000, 1100, true);
  auto *grass = makeGroundBrush(h.reg, "zo_grass", 200, 3500, 2100, true);

  // ForceActiveBrushOnTop: lower-Z dirt (1000) painted N of higher-Z grass (3500) borders ON grass.
  placeGround(h.map, h.reg, grass, {10, 10, 7});
  h.map.markChanged();
  h.settings.updateExperimentalAutoborder(
      [](auto &e) { e.z_order_mode = ZOrderOverrideMode::ForceActiveBrushOnTop; });
  ::TestHarness::setTestBrush(h.ctrl, dirt);
  requirePreviewMatchesCommit(h, {10, 9, 7}, "ForceActiveBrushOnTop");
  require(hasItemId(h.map.getTile({10, 10, 7}), 1100) && !hasItemId(h.map.getTile({10, 9, 7}), 2102),
          "ForceActiveBrushOnTop must put lower-Z dirt border on grass and suppress grass border on dirt");

  // ForceActiveBrushUnderneath: higher-Z grass painted N of lower-Z dirt tucks under dirt.
  placeGround(h.map, h.reg, dirt, {20, 10, 7});
  h.map.markChanged();
  h.settings.updateExperimentalAutoborder(
      [](auto &e) { e.z_order_mode = ZOrderOverrideMode::ForceActiveBrushUnderneath; });
  ::TestHarness::setTestBrush(h.ctrl, grass);
  requirePreviewMatchesCommit(h, {20, 9, 7}, "ForceActiveBrushUnderneath");
  require(hasItemId(h.map.getTile({20, 9, 7}), 1102) && !hasItemId(h.map.getTile({20, 10, 7}), 2100),
          "ForceActiveBrushUnderneath must let dirt border over active grass");
}

void testWavyOrganicFeathering() {
  const std::vector<Position> single{{10, 10, 7}};
  require(applyOrganicFeathering(single, 77u, 0.9f, 2) == single,
          "1x1 footprint must remain unchanged");

  // Small brushes (2x2 & 3x3): visibly feather, >=2 tiles, 4-connected, deterministic, seed-varied.
  auto makeRect = [](int32_t x0, int32_t y0, int32_t w, int32_t h) {
    std::vector<Position> out;
    for (int32_t y = y0; y < y0 + h; ++y)
      for (int32_t x = x0; x < x0 + w; ++x) out.emplace_back(x, y, 7);
    return out;
  };
  for (const int32_t dim : {2, 3}) {
    const auto fp = makeRect(10, 10, dim, dim);
    std::vector<Position> first;
    bool varied = false;
    for (uint32_t seed = 1u; seed <= 12u; ++seed) {
      const auto survived = applyOrganicFeathering(fp, seed, 0.65f, 2);
      require(survived == applyOrganicFeathering(fp, seed, 0.65f, 2) &&
                  survived.size() >= 2 && survived.size() < fp.size() &&
                  isSingle4ConnectedComponent(survived),
              "small brush feathering (2x2/3x3) must visibly feather into a connected cluster");
      if (seed == 1u) first = survived;
      else if (survived != first) varied = true;
    }
    require(varied, "small brush feathering must vary across seeds");
  }

  // Large brush (13x13 = 169 tiles): wavy/jagged asymmetric silhouette, 4-connected, zero pinholes.
  const auto fp13 = makeRect(14, 14, 13, 13);
  const Position center13{20, 20, 7};
  std::vector<Position> first13;
  bool varied13 = false;
  for (uint32_t seed = 1u; seed <= 8u; ++seed) {
    const auto survived = applyOrganicFeathering(fp13, seed, 0.65f, 2);
    require(survived == applyOrganicFeathering(fp13, seed, 0.65f, 2) &&
                survived.size() >= 20 && survived.size() < fp13.size() &&
                isSingle4ConnectedComponent(survived),
            "13x13 wavy feathering must be deterministic, eroded, and 4-connected");
    if (seed == 1u) first13 = survived;
    else if (survived != first13) varied13 = true;

    std::unordered_set<Position> keepSet(survived.begin(), survived.end());
    require(keepSet.contains(center13), "13x13 wavy feathering must preserve centerTile");

    double minOuterR = std::numeric_limits<double>::max(), maxOuterR = 0.0;
    for (const auto &p : fp13) {
      const int n4 = (keepSet.contains({p.x, p.y - 1, 7}) ? 1 : 0) + (keepSet.contains({p.x, p.y + 1, 7}) ? 1 : 0) +
                     (keepSet.contains({p.x - 1, p.y, 7}) ? 1 : 0) + (keepSet.contains({p.x + 1, p.y, 7}) ? 1 : 0);
      if (!keepSet.contains(p)) {
        require(n4 < 4, "13x13 wavy feathering must leave zero 1-tile internal pinholes");
      } else if (n4 < 4) {
        const double r = std::hypot(double(p.x - center13.x), double(p.y - center13.y));
        minOuterR = std::min(minOuterR, r); maxOuterR = std::max(maxOuterR, r);
      }
    }
    require((maxOuterR - minOuterR) >= 0.75,
            "13x13 wavy feathering must produce varied coastline radii (coves & headlands)");
  }
  require(varied13, "13x13 wavy feathering must vary across seeds");

  // Finding #3 & edge cases: NaN/Inf/0 no-op, smooth 0.002 ramp, max 1.0, 1x5 strip, disc, negative coords.
  require(applyOrganicFeathering(fp13, 3u, std::numeric_limits<float>::quiet_NaN(), 2) == fp13 &&
              applyOrganicFeathering(fp13, 3u, std::numeric_limits<float>::infinity(), 2) == fp13 &&
              applyOrganicFeathering(fp13, 3u, 0.0f, 2) == fp13,
          "NaN/Inf/0 feathering strength must leave footprint unchanged");
  const auto low13 = applyOrganicFeathering(fp13, 3u, 0.002f, 2);
  const auto max13 = applyOrganicFeathering(fp13, 3u, 1.0f, 2);
  require(low13.size() >= 161 && isSingle4ConnectedComponent(low13) &&
              !max13.empty() && max13.size() < fp13.size() && isSingle4ConnectedComponent(max13),
          "tiny strength (0.002) must keep >=95% tiles and max strength (1.0) must erode cleanly");
  const auto strip1x5 = applyOrganicFeathering(makeRect(10, 10, 1, 5), 5u, 0.65f, 2);
  require(!strip1x5.empty() && isSingle4ConnectedComponent(strip1x5), "1x5 strip must stay 4-connected");
  std::vector<Position> disc;
  for (int32_t dy = -4; dy <= 4; ++dy)
    for (int32_t dx = -4; dx <= 4; ++dx)
      if (dx * dx + dy * dy <= 16) disc.emplace_back(20 + dx, 20 + dy, 7);
  const auto discOut = applyOrganicFeathering(disc, 5u, 0.65f, 2);
  const auto negFp = makeRect(-20, -15, 7, 7);
  const auto negOut = applyOrganicFeathering(negFp, 5u, 0.65f, 2);
  require(!discOut.empty() && discOut.size() < disc.size() && isSingle4ConnectedComponent(discOut) &&
              std::find(discOut.begin(), discOut.end(), Position{20, 20, 7}) != discOut.end() &&
              negOut == applyOrganicFeathering(negFp, 5u, 0.65f, 2) && negOut.size() < negFp.size() &&
              isSingle4ConnectedComponent(negOut) &&
              std::find(negOut.begin(), negOut.end(), Position{-17, -12, 7}) != negOut.end(),
          "circular disc and negative-coord feathering must stay deterministic, connected, and center-preserving");

  // Preview == commit parity + rerollSeed() on BOTH 3x3 (size=1) and 13x13 (size=6).
  for (const int brushSz : {1, 6}) {
    TestHarness h(48, brushSz);
    auto *g = makeGroundBrush(h.reg, "f_ground", 500, 10, 5100, true);
    h.settings.updateExperimentalAutoborder([](auto &exp) {
      exp.enable_edge_feathering = true; exp.edge_feathering_strength = 0.65f; exp.edge_feathering_scale = 2;
    });
    ::TestHarness::setTestBrush(h.ctrl, g);

    h.preview.rerollSeed(); const auto s1 = h.preview.getCurrentSeed();
    h.preview.rerollSeed(); const auto s2 = h.preview.getCurrentSeed();
    require(s1 && s2 && *s1 != *s2, "PreviewService::rerollSeed() must advance deterministic seed");
    requirePreviewMatchesCommit(h, {20, 20, 7}, "wavy feathering");
  }
}

void testCurvedNarrowGeometryDefaultOn() {
  TestHarness h(48, 0);
  auto *gBase = makeGroundBrush(h.reg, "ng_base", 100, 10);
  auto *gHigh = makeGroundBrush(h.reg, "ng_high", 300, 30, 3100, true);
  auto *gNoDiag = makeGroundBrush(h.reg, "ng_nodiag", 400, 30, 6100, true, /*includeDiagonals=*/false);
  const AutoborderExperimentalConfig defaultCfg;

  auto checkCase = [&](Position center, std::initializer_list<Position> highs,
                       std::vector<uint16_t> expectedDiags, std::vector<uint16_t> forbiddenStraights,
                       std::string_view label) {
    placeGround(h.map, h.reg, gBase, center);
    for (const auto &p : highs) placeGround(h.map, h.reg, gHigh, p);
    for (const AutoborderExperimentalConfig *cfgPtr :
         std::initializer_list<const AutoborderExperimentalConfig *>{nullptr, &defaultCfg}) {
      DrawContext ctx{.brushRegistry = &h.reg, .experimentalConfig = cfgPtr};
      gBase->rebuildTile(h.map, center, ctx);
      for (uint16_t d : expectedDiags)
        require(hasItemId(h.map.getTile(center), d), std::string(label).append(" missing default-on curved diagonal"));
      for (uint16_t s : forbiddenStraights)
        require(!hasItemId(h.map.getTile(center), s), std::string(label).append(" must not emit boxy straight"));
    }
  };

  checkCase({5, 5, 7}, {{4, 5, 7}, {5, 6, 7}, {6, 5, 7}}, {3110, 3111}, {3101, 3102, 3103}, "U(W|S|E)");
  checkCase({11, 5, 7}, {{11, 4, 7}, {10, 5, 7}, {12, 5, 7}}, {3108, 3109}, {3100, 3101, 3103}, "U(N|W|E)");
  checkCase({17, 5, 7}, {{17, 4, 7}, {16, 5, 7}, {17, 6, 7}}, {3108, 3110}, {3100, 3102, 3103}, "U(N|W|S)");
  checkCase({23, 5, 7}, {{23, 4, 7}, {24, 5, 7}, {23, 6, 7}}, {3109, 3111}, {3100, 3101, 3102}, "U(N|E|S)");
  checkCase({29, 5, 7}, {{29, 4, 7}, {29, 6, 7}, {28, 5, 7}, {30, 5, 7}},
            {3108, 3109, 3110, 3111}, {3100, 3101, 3102, 3103}, "Island(N|S|E|W)");

  // Diagonal-less block falls back cleanly to standard straight borders.
  placeGround(h.map, h.reg, gBase, {35, 5, 7});
  placeGround(h.map, h.reg, gNoDiag, {34, 5, 7});
  placeGround(h.map, h.reg, gNoDiag, {35, 6, 7});
  placeGround(h.map, h.reg, gNoDiag, {36, 5, 7});
  gBase->rebuildTile(h.map, {35, 5, 7}, DrawContext{.brushRegistry = &h.reg});
  require(hasItemId(h.map.getTile({35, 5, 7}), 6101) && hasItemId(h.map.getTile({35, 5, 7}), 6102) &&
              hasItemId(h.map.getTile({35, 5, 7}), 6103),
          "diagonal-less border block must fall back cleanly to straight borders");
}

void testOrganicFeatheringAutoRerollAndSeedHistoryZX() {
  // 1. Organic Feathering auto_reroll: click & drag advance seed when true, stay fixed when false.
  {
    TestHarness h(48, 2);
    auto *g = makeGroundBrush(h.reg, "ar_ground", 500, 10, 5100, true);
    h.settings.updateExperimentalAutoborder([](auto &exp) {
      exp.setEdgeFeatheringEnabled(true); exp.edge_feathering_strength = 0.65f;
      exp.edge_feathering_auto_reroll = true;
    });
    ::TestHarness::setTestBrush(h.ctrl, g); h.preview.rerollSeed();

    const auto s0 = h.preview.getCurrentSeed();
    require(h.ctrl.applyBrush({12, 12, 7}), "feathering click commit failed");
    const auto s1 = h.preview.getCurrentSeed();
    require(s0 && s1 && *s1 != *s0, "feathering auto_reroll=true must advance seed on single click");

    h.ctrl.beginStroke(0, false); h.ctrl.continueStroke({26, 12, 7}); h.ctrl.continueStroke({28, 12, 7});
    require(h.ctrl.endStroke(), "feathering drag commit failed");
    const auto s2 = h.preview.getCurrentSeed();
    require(s2 && *s2 != *s1, "feathering auto_reroll=true must advance seed on drag endStroke");

    h.settings.setAutoBorder(false);
    require(h.ctrl.applyBrush({12, 34, 7}) && h.preview.getCurrentSeed() == s2,
            "AutoBorder OFF must not advance feathering seed even when auto_reroll=true");
    h.settings.setAutoBorder(true);

    h.settings.updateExperimentalAutoborder([](auto &exp) { exp.edge_feathering_auto_reroll = false; });
    require(h.ctrl.applyBrush({12, 26, 7}) && h.preview.getCurrentSeed() == s2,
            "feathering auto_reroll=false must keep seed fixed after click");
    h.ctrl.beginStroke(0, false); h.ctrl.continueStroke({26, 26, 7}); h.ctrl.continueStroke({28, 26, 7});
    require(h.ctrl.endStroke() && h.preview.getCurrentSeed() == s2,
            "feathering auto_reroll=false must keep seed fixed after drag");
  }

  // 2. Inactive mode guard: stepPreviewSeed returns false when neither Feathering nor Border Art is enabled.
  {
    TestHarness h(48, 2);
    auto *g = makeGroundBrush(h.reg, "inact_g", 500, 10, 5100, true);
    ::TestHarness::setTestBrush(h.ctrl, g);
    require(!h.ctrl.isSeedSteppingActive() && !h.ctrl.canStepPreviewSeedBack() &&
                !h.ctrl.stepPreviewSeed(1) && !h.ctrl.stepPreviewSeed(-1),
            "stepPreviewSeed/canStepPreviewSeedBack must return false when inactive");
  }

  // 3. Z/X seed history stepping for BOTH Organic Feathering and 45-Deg Border Art (incl. redo truncation & 64 cap).
  for (const bool borderArt : {false, true}) {
    TestHarness h(48, 2);
    auto *g = makeGroundBrush(h.reg, "zx_g", 500, 10, 5100, true);
    h.settings.updateExperimentalAutoborder([borderArt](auto &exp) {
      if (borderArt) { exp.setBorderArtEnabled(true); exp.border_art_auto_reroll = false; }
      else { exp.setEdgeFeatheringEnabled(true); exp.edge_feathering_strength = 0.65f; exp.edge_feathering_auto_reroll = false; }
    });
    ::TestHarness::setTestBrush(h.ctrl, g);

    require(h.ctrl.isSeedSteppingActive() && !h.preview.canStepSeedBack() &&
                !h.ctrl.canStepPreviewSeedBack() && !h.preview.stepSeedHistory(-1) &&
                h.ctrl.stepPreviewSeed(-1),
            "at history index 0: PreviewService/canStepBack false while BrushController consumes Z");

    require(h.ctrl.stepPreviewSeed(1), "X step 1 failed");
    const auto seed1 = h.preview.getCurrentSeed();
    require(seed1.has_value() && h.preview.canStepSeedBack() && h.ctrl.canStepPreviewSeedBack(),
            "step 1 must push seed and enable Z back");
    h.preview.updateCursor({20, 20, 7});
    h.preview.prepare();
    std::map<Position, std::vector<uint32_t>> prev1;
    for (const auto &pt : h.preview.getPreviewTiles())
      for (const auto &it : pt.items) prev1[{20 + pt.relativePosition.x, 20 + pt.relativePosition.y, 7}].push_back(it.itemId);

    require(h.ctrl.stepPreviewSeed(1), "X step 2 failed");
    const auto seed2 = h.preview.getCurrentSeed();
    require(seed2 && *seed2 != *seed1, "X at tip must generate a new seed");

    require(h.ctrl.stepPreviewSeed(-1) && h.preview.getCurrentSeed() == seed1, "Z must restore exact previous seed");
    requirePreviewMatchesCommit(h, {20, 20, 7}, "Z step-back commit");
    for (const auto &[pos, ids] : prev1)
      require(tileIds(h.map.getTile(pos)) == ids, "Z step-back commit must match original seed1 preview 100%");

    require(h.ctrl.stepPreviewSeed(1) && h.preview.getCurrentSeed() == seed2,
            "X must walk forward through existing history before generating a new seed");
    require(h.ctrl.stepPreviewSeed(1), "X at tip must generate seed3");
    const auto seed3 = h.preview.getCurrentSeed();
    require(seed3 && *seed3 != *seed2, "seed3 must be newly generated");

    // rerollSeed() while stepped back truncates redo branch (seed3 is discarded).
    require(h.preview.stepSeedHistory(-1) && h.preview.getCurrentSeed() == seed2, "step back to seed2 failed");
    h.preview.rerollSeed();
    const auto seed4 = h.preview.getCurrentSeed();
    require(seed4 && *seed4 != *seed3 && *seed4 != *seed2, "rerollSeed must branch with a fresh seed");
    require(h.preview.stepSeedHistory(1) && h.preview.getCurrentSeed() != seed3,
            "rerollSeed must truncate old redo branch");

    // History caps cleanly at 64 entries (max 63 backward steps).
    for (int i = 0; i < 80; ++i) require(h.preview.stepSeedHistory(1), "forward history fill failed");
    int backSteps = 0;
    while (h.preview.stepSeedHistory(-1)) ++backSteps;
    require(backSteps == 63 && !h.preview.canStepSeedBack(), "seed history must cap at 64 entries (63 back steps)");
  }
}

} // namespace

#include "AutoborderExperimentalAuditTests.h"
#include "PreviewFootprintAndOptionalBorderTests.h"
#include "PreviewOcclusionTests.h"
#include "AutoborderEdgeCases.h"
#include "AutoborderFeatureCases.h"

TME_TEST_MAIN(AutoborderExperimentalTests) {
  try {
    testStrictRmeParityDefaultsAndSessionOnly();
    testZOrderOverride();
    testWavyOrganicFeathering();
    testCurvedNarrowGeometryDefaultOn();
    testOrganicFeatheringAutoRerollAndSeedHistoryZX();
    runAutoborderExperimentalAuditTests();
    runPreviewOcclusionTests();
    runPreviewFootprintAndOptionalBorderTests();
    runAutoborderFeatureCases();
    runAutoborderEdgeCases();
    std::cout << "AutoborderExperimentalTests passed\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "AutoborderExperimentalTests failed: " << ex.what() << "\n";
    return 1;
  }
}
