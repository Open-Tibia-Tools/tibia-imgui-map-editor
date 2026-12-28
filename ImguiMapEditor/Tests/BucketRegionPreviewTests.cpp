#include "Application/Selection/BucketRegionPreview.h"
#include "Application/Selection/TilePartCollector.h"
#include "BucketFillTestHelpers.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/EraserBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Core/HighlightSettings.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/SelectionSettings.h"
#include "Presentation/Overlays/SelectionOverlay.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/AppSettings.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/ConfigService.h"
#include "Services/Selection/SelectionService.h"
#include "Services/SettingsRegistry.h"
#include <chrono>
#include <cmath>
#include <filesystem>
#include <imgui.h>
#include <iostream>
#include <memory>
#include <vector>

namespace {

using namespace BucketFillTestHelpers;
using namespace MapEditor;
using namespace MapEditor::Services;

void testLegacyBucketPreviewKeysIgnoredAndHighlightIntegration() {
  const auto uniq = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto tmpPath =
      std::filesystem::temp_directory_path() /
      ("tme_bucket_preview_prefs_" + std::to_string(uniq) + ".toml");
  {
    ConfigService legacyW;
    legacyW.setConfigPath(tmpPath);
    legacyW.set("selection.bucket_preview_outline", false);
    legacyW.set("selection.bucket_preview_color", "#3366CC99");
    legacyW.set("selection.bucket_preview_hatch", false);
    legacyW.set("selection.bucket_preview_hatch_opacity", 999);
    legacyW.set("selection.bucket_preview_wash", true);
    legacyW.set("selection.bucket_preview_wash_opacity", -5);
    check(legacyW.save(), "save legacy bucket_preview_* keys");

    ConfigService legacyR;
    legacyR.setConfigPath(tmpPath);
    check(legacyR.load(), "load legacy bucket_preview_* keys");

    SelectionSettings sel;
    sel.hover_highlight = false;
    SettingsRegistry::loadSelectionSettings(legacyR, sel);
    check(sel.hover_highlight && sel.compensated && sel.border_is_ground,
          "Retired bucket_preview_* TOML keys must be silently ignored");

    AppSettings app;
    app.highlight.mode = Core::HighlightMode::Classic;
    app.highlight.modern_pulse = false;
    app.loadFromConfig(legacyR);
    check(app.highlight.mode == Core::HighlightMode::Modern &&
              app.highlight.modern_pulse &&
              Core::formatHighlightHexRgb(app.highlight.modern_color) ==
                  "#FFC444",
          "HighlightSettings must load clean defaults alongside legacy TOML");
  }
  {
    ConfigService w;
    w.setConfigPath(tmpPath);
    AppSettings savedApp;
    savedApp.highlight.mode = Core::HighlightMode::Modern;
    savedApp.highlight.modern_color = Core::kModernHighlightPresets[1].rgb;
    savedApp.highlight.modern_pulse = false;
    savedApp.saveToConfig(w);
    check(w.save(), "save HighlightSettings");

    ConfigService r;
    r.setConfigPath(tmpPath);
    check(r.load(), "load HighlightSettings");
    AppSettings reloaded;
    reloaded.loadFromConfig(r);
    check(reloaded.highlight.mode == Core::HighlightMode::Modern &&
              !reloaded.highlight.modern_pulse &&
              Core::formatHighlightHexRgb(reloaded.highlight.modern_color) ==
                  "#38D9FF",
          "HighlightSettings TOML round-trip mismatch");
  }
  std::error_code ec;
  std::filesystem::remove(tmpPath, ec);
}

void testOverlaySpriteCacheAndHeadlessRender() {
  Rendering::OverlaySpriteCache emptyCache(std::shared_ptr<IO::SprReader>{});
  check(emptyCache.tryGetTexture(0) == nullptr &&
            emptyCache.tryGetTexture(12345) == nullptr,
        "tryGetTexture must return nullptr when sprite source is null");

  struct PvCam final : Domain::ICoordinateTransformer {
    Domain::Position screenToTile(const glm::vec2 &p) const override {
      return {static_cast<int32_t>(p.x / 32.0f),
              static_cast<int32_t>(p.y / 32.0f), 7};
    }
    glm::vec2 tileToScreen(const Domain::Position &p) const override {
      return {static_cast<float>(p.x) * 32.0f, static_cast<float>(p.y) * 32.0f};
    }
    glm::vec2 getViewportPos() const override { return {0.0f, 0.0f}; }
    glm::vec2 getViewportSize() const override { return {400.0f, 400.0f}; }
    glm::vec2 getCameraPosition() const override { return {6.0f, 6.0f}; }
    float getZoom() const override { return 1.0f; }
    int getCurrentFloor() const override { return 7; }
  };

  ScopedHeadlessImGui imgui;
  Rendering::SelectionOverlay selOverlay;
  AppLogic::BucketPreviewData pv;
  pv.valid = true;
  pv.revision = 1u;
  pv.origin = {4, 4, 7};
  pv.fallback_tiles = {{4, 4, 7}, {5, 4, 7}};
  PvCam cam;
  ImGui::NewFrame();
  ImGui::Begin("bpv_test");
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const int v0 = dl->VtxBuffer.Size;
  selOverlay.renderBucketPreview(dl, cam, pv, IM_COL32(74, 232, 216, 245),
                                 IM_COL32(74, 232, 216, 64),
                                 IM_COL32(74, 232, 216, 32), true);
  check(dl->VtxBuffer.Size > v0, "renderBucketPreview must emit vertices");
  bool sawWash = false;
  bool sawHatch = false;
  bool sawOutline = false;
  for (int i = v0; i < dl->VtxBuffer.Size; ++i) {
    const uint32_t a = (dl->VtxBuffer[i].col >> IM_COL32_A_SHIFT) & 0xFFu;
    if (a == 32u) {
      sawWash = true;
    } else if (a == 64u) {
      sawHatch = true;
    } else if (a == 245u) {
      sawOutline = true;
    }
  }
  check(sawWash && sawHatch && sawOutline,
        "renderBucketPreview must emit wash, hatch, and outline layers");
  const int vNone = dl->VtxBuffer.Size;
  selOverlay.renderBucketPreview(dl, cam, pv, IM_COL32(74, 232, 216, 245), 0u,
                                 0u, false);
  check(dl->VtxBuffer.Size == vNone,
        "renderBucketPreview must emit nothing when all layers are OFF");

  AppLogic::BucketPreviewData silPv;
  silPv.valid = true;
  silPv.use_sprite_silhouettes = true;
  silPv.revision = 2u;
  silPv.origin = {4, 4, 7};
  silPv.unified_mask.origin = {4, 4, 7};
  silPv.unified_mask.width = 4;
  silPv.unified_mask.height = 4;
  silPv.unified_mask.step = 8;
  silPv.unified_mask.packed_r8.assign(16,
                                      AppLogic::UnifiedMaskData::kBitVisible);
  const int vSil0 = dl->VtxBuffer.Size;
  selOverlay.renderBucketPreview(dl, cam, silPv, IM_COL32(74, 232, 216, 245),
                                 0u, IM_COL32(74, 232, 216, 48), false);
  bool sawSilWash = false;
  for (int i = vSil0; i < dl->VtxBuffer.Size; ++i) {
    if (((dl->VtxBuffer[i].col >> IM_COL32_A_SHIFT) & 0xFFu) == 48u) {
      sawSilWash = true;
    }
  }
  check(sawSilWash, "CPU silhouette fallback must render wash_color spans");

  // HighlightSettings overload drives Classic/Modern & EraseFill cleanly.
  Core::HighlightSettings modernSettings;
  modernSettings.mode = Core::HighlightMode::Modern;
  modernSettings.modern_color = Core::kModernHighlightPresets[1].rgb;
  modernSettings.modern_pulse = false;
  const int vModern0 = dl->VtxBuffer.Size;
  selOverlay.renderBucketPreview(dl, cam, pv, &modernSettings);
  check(dl->VtxBuffer.Size > vModern0,
        "HighlightSettings overload must emit Modern bucket preview vertices");

  pv.visual_kind = Services::Map::Fill::BucketVisualKind::EraseFill;
  const int vErase0 = dl->VtxBuffer.Size;
  selOverlay.renderBucketPreview(dl, cam, pv, &modernSettings);
  check(dl->VtxBuffer.Size > vErase0,
        "HighlightSettings overload must emit Modern EraseFill vertices");
  ImGui::End();
  ImGui::EndFrame();
}

void testRegionReuseViewportCutoffAndSearchRangeCache() {
  // O(1) reuse inside uncapped region & live selection mask.
  {
    BrushRegistry reg;
    auto g1 = std::make_unique<GroundBrush>("g1", 100, reg);
    g1->addGroundItem(100, 10);
    auto g2 = std::make_unique<GroundBrush>("g2", 101, reg);
    g2->addGroundItem(101, 10);
    auto g3 = std::make_unique<GroundBrush>("g3", 102, reg);
    g3->addGroundItem(102, 10);
    auto *g2p = g2.get();
    reg.addBrush(std::move(g1));
    reg.addBrush(std::move(g2));
    reg.addBrush(std::move(g3));

    ChunkedMap map;
    map.createNew(145, 145, 1098);
    for (int32_t y = 140; y <= 144; ++y) {
      for (int32_t x = 2; x <= 7; ++x) {
        map.getOrCreateTile({x, y, 7})->emplaceGround(102, nullptr);
      }
    }
    BrushSettingsService settings;
    settings.setAutoBorder(false);
    Services::Selection::SelectionService sel;
    AppLogic::BucketRegionPreviewCache cache;
    AppLogic::BucketPreviewRequest req;
    req.map = &map;
    req.registry = &reg;
    req.brush_settings = &settings;
    req.brush = g2p;
    req.cursor_pos = {3, 142, 7};
    req.viewport_bounds = {0, 130, 20, 144};
    AppLogic::BucketRegionPreview::update(req, cache);
    const uint64_t revUncap = cache.preview.revision;
    const Position ancUncap = cache.preview.origin;
    req.cursor_pos = {6, 143, 7};
    AppLogic::BucketRegionPreview::update(req, cache);
    check(cache.preview.revision == revUncap &&
              cache.preview.origin == ancUncap,
          "Uncapped region reuse must keep origin and revision stable");

    sel.selectGround(&map, {2, 140, 7});
    sel.selectGround(&map, {3, 140, 7});
    const auto mask = sel.getPositions();
    req.selection_mask = mask;
    req.selection_revision = sel.getRevision();
    req.cursor_pos = {2, 140, 7};
    AppLogic::BucketRegionPreview::update(req, cache);
    const uint64_t revMask = cache.preview.revision;
    const Position ancMask = cache.preview.origin;
    req.cursor_pos = {3, 140, 7};
    AppLogic::BucketRegionPreview::update(req, cache);
    check(cache.preview.revision == revMask && cache.preview.origin == ancMask,
          "Live selection mask reuse must keep origin and revision stable");
  }

  // Carpet, Wall, Doodad, Eraser reuse + 410x410 viewport + void-to-border transition.
  BrushRegistry reg;
  ClientDataService cd;
  std::vector<ItemDefinition> defs;
  auto addDef = [&](uint16_t id, const char *name, ItemGroup grp,
                    bool isBorder = false) {
    ItemDefinition d;
    d.server_id = id;
    d.client_id = id;
    d.name = name;
    d.group = grp;
    if (isBorder) {
      d.flags = ItemFlag::AlwaysOnBottom;
      d.always_on_top_order = 1;
    }
    defs.push_back(std::move(d));
  };
  addDef(4526, "grass", ItemGroup::Ground);
  addDef(4542, "grass", ItemGroup::None, true);
  addDef(101, "earth", ItemGroup::Ground);
  addDef(231, "sand", ItemGroup::Ground);
  cd.getMutableItemDefinitionStore().setItems(std::move(defs));

  BorderBlock gBlk;
  gBlk.addItem(EdgeType::N, 4542, 10);
  reg.registerBorderTemplate(2, gBlk);

  auto grassPtr = std::make_unique<GroundBrush>("grass", 4526, reg);
  grassPtr->addGroundItem(4526, 10);
  grassPtr->addBorderRule({.block = *reg.getBorderTemplate(2), .outer = true});
  auto *grass = grassPtr.get();
  reg.addBrush(std::move(grassPtr));
  auto sandPtr = std::make_unique<GroundBrush>("sand", 231, reg);
  sandPtr->addGroundItem(231, 10);
  auto *sand = sandPtr.get();
  reg.addBrush(std::move(sandPtr));
  auto wallPtr = std::make_unique<WallBrush>("rg_wall", 1000, reg);
  registerBasicWall(*wallPtr);
  auto *wall = wallPtr.get();
  reg.addBrush(std::move(wallPtr));
  auto wb2 = std::make_unique<WallBrush>("rg_wb2", 2000, reg);
  registerBasicWall(*wb2);
  auto *wb2P = wb2.get();
  reg.addBrush(std::move(wb2));
  auto ca = std::make_unique<CarpetBrush>("rg_ca", 3100, reg);
  ca->addAlignedItem(EdgeType::Center, 3100, 10);
  auto *caP = ca.get();
  reg.addBrush(std::move(ca));
  auto cb = std::make_unique<CarpetBrush>("rg_cb", 3200, reg);
  cb->addAlignedItem(EdgeType::Center, 3200, 10);
  auto *cbP = cb.get();
  reg.addBrush(std::move(cb));
  auto dd = std::make_unique<DoodadBrush>("rg_dd", 7000, reg, true);
  dd->setThickness(1.0f);
  DoodadAlternative ddAlt;
  ddAlt.addSingleItem(SingleItem{.itemId = 7000, .chance = 10});
  dd->addAlternative(std::move(ddAlt));
  auto *ddP = dd.get();
  reg.addBrush(std::move(dd));
  EraserBrush eraser;

  ChunkedMap map;
  map.createNew(12, 12, 1098);
  for (int32_t x = 2; x <= 4; ++x) {
    auto *t = map.getOrCreateTile({x, 2, 7});
    t->emplaceGround(101, nullptr);
    t->addItemDirect(makeOwned(reg, *caP, 3100));
    auto *tw = map.getOrCreateTile({x, 5, 7});
    tw->emplaceGround(101, nullptr);
    tw->addItemDirect(makeOwned(reg, *wall, 1000));
    auto *te = map.getOrCreateTile({x, 8, 7});
    te->emplaceGround(101, nullptr);
    te->addItemDirect(std::make_unique<Item>(7001));
  }
  BrushSettingsService settings;
  settings.setAutoBorder(false);

  auto verifyReuse = [&](const IBrush *b, const Position &p0, const Position &p1,
                         const char *msg) {
    AppLogic::BucketRegionPreviewCache cache;
    AppLogic::BucketPreviewRequest req;
    req.map = &map;
    req.registry = &reg;
    req.brush_settings = &settings;
    req.client_data = &cd;
    req.brush = b;
    req.cursor_pos = p0;
    req.viewport_bounds = {0, 0, 11, 11};
    AppLogic::BucketRegionPreview::update(req, cache);
    const uint64_t rev = cache.preview.revision;
    req.cursor_pos = p1;
    AppLogic::BucketRegionPreview::update(req, cache);
    check(cache.preview.valid && cache.preview.revision == rev, msg);
  };
  verifyReuse(cbP, {2, 2, 7}, {4, 2, 7},
              "Uniform Carpet patch hover must reuse cache");
  verifyReuse(wb2P, {2, 5, 7}, {3, 5, 7},
              "Wall chain hover must reuse cache");
  verifyReuse(ddP, {2, 8, 7}, {4, 8, 7},
              "Doodad room floor hover must reuse cache");
  verifyReuse(&eraser, {2, 8, 7}, {4, 8, 7},
              "Eraser component hover must reuse cache");

  // 65k-item computeSearchRange clamps at cap & invalidates on clearCache().
  {
    ClientDataService bigCd;
    Services::SpriteManager bigSm(
        std::make_shared<FakeDimSpriteSource>(500000u, 256u), true);
    std::vector<ItemDefinition> bigDefs(65000);
    for (size_t i = 0; i < bigDefs.size(); ++i) {
      bigDefs[i].server_id = static_cast<uint16_t>(i & 0xFFFFu);
      bigDefs[i].width = 2;
      bigDefs[i].height = 2;
      bigDefs[i].sprite_ids = {static_cast<uint32_t>(i + 1)};
    }
    bigCd.getMutableItemDefinitionStore().setItems(std::move(bigDefs));
    AppLogic::TilePartCollector::SearchRangeCache cache{};
    const int range = AppLogic::TilePartCollector::computeSearchRange(
        &bigCd, &bigSm, 8, &cache);
    check(range == 8, "65k-item computeSearchRange must clamp to max range 8");

    std::vector<ItemDefinition> smallDefs(1);
    smallDefs[0].server_id = 100;
    smallDefs[0].width = 1;
    smallDefs[0].height = 1;
    smallDefs[0].sprite_ids = {1u};
    ClientDataService smallCd;
    smallCd.getMutableItemDefinitionStore().setItems(std::move(smallDefs));
    auto toggleSrc = std::make_shared<FakeDimSpriteSource>(1u, 32u);
    Services::SpriteManager toggleSm(toggleSrc, true);
    AppLogic::TilePartCollector::SearchRangeCache genCache{};
    const int r1 = AppLogic::TilePartCollector::computeSearchRange(
        &smallCd, &toggleSm, 16, &genCache);
    toggleSrc->dim = 256u;
    toggleSm.clearCache();
    const int r2 = AppLogic::TilePartCollector::computeSearchRange(
        &smallCd, &toggleSm, 16, &genCache);
    check(r2 > r1,
          "computeSearchRange must invalidate when SpriteManager::clearCache() bumps generation");
  }

  // Full-viewport 410x410 continent has no +-128 cutoff and 0 rebuilds on sweep.
  {
    ChunkedMap hugeMap;
    hugeMap.createNew(410, 410, 1098);
    for (int32_t y = 60; y <= 340; ++y) {
      for (int32_t x = 60; x <= 340; ++x) {
        hugeMap.getOrCreateTile({x, y, 7})->emplaceGround(4526, nullptr);
      }
    }
    AppLogic::BucketRegionPreviewCache zCache;
    AppLogic::BucketPreviewRequest zReq;
    zReq.map = &hugeMap;
    zReq.registry = &reg;
    zReq.brush_settings = &settings;
    zReq.client_data = &cd;
    zReq.brush = sand;
    zReq.cursor_pos = {200, 200, 7};
    zReq.viewport_bounds = {0, 0, 400, 400};
    AppLogic::BucketRegionPreview::update(zReq, zCache);
    const size_t expectedFull = 281u * 281u;
    check(zCache.preview.valid && !zCache.preview.viewport_clipped &&
              zCache.preview.total_matched_count == expectedFull,
          "Zoom-out viewport preview must cover full 281x281 continent");
    const uint64_t zRev = zCache.preview.revision;
    zReq.cursor_pos = {330, 330, 7};
    AppLogic::BucketRegionPreview::update(zReq, zCache);
    check(zCache.preview.revision == zRev,
          "Moving 130+ tiles inside cached viewport must cause 0 rebuilds");
  }

  // Moving from empty void onto void tile with switchable border re-resolves seed.
  {
    ChunkedMap voidMap;
    voidMap.createNew(12, 12, 1098);
    voidMap.getOrCreateTile({3, 3, 7})->emplaceGround(4526, nullptr);
    voidMap.getOrCreateTile({4, 3, 7})->addItemDirect(
        std::make_unique<Item>(4542));
    AppLogic::BucketRegionPreviewCache eCache;
    AppLogic::BucketPreviewRequest eReq;
    eReq.map = &voidMap;
    eReq.registry = &reg;
    eReq.brush_settings = &settings;
    eReq.client_data = &cd;
    eReq.brush = sand;
    eReq.cursor_pos = {6, 3, 7};
    eReq.viewport_bounds = {0, 0, 11, 11};
    AppLogic::BucketRegionPreview::update(eReq, eCache);
    check(eCache.preview.valid && eCache.region.has_synthetic_void_tiles,
          "Empty void seed preview must mark synthetic void tiles");
    const uint64_t revVoid = eCache.preview.revision;
    eReq.cursor_pos = {4, 3, 7};
    AppLogic::BucketRegionPreview::update(eReq, eCache);
    check(eCache.preview.revision > revVoid &&
              eCache.region.source_ground_brush == grass,
          "Moving from void onto border-on-void must re-resolve Priority-3 border");
  }
}

} // namespace

int main() {
  try {
    testLegacyBucketPreviewKeysIgnoredAndHighlightIntegration();
    testOverlaySpriteCacheAndHeadlessRender();
    testRegionReuseViewportCutoffAndSearchRangeCache();
    std::cout << "BucketRegionPreviewTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "BucketRegionPreviewTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
