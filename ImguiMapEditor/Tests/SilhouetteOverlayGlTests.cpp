#include "Tests/CreaturePreviewGlCases.h"
#include "Tests/OverlayGlTestHelpers.h"
#include "Tests/PreviewOverlayGlCases.h"

#include "Application/Selection/UnifiedSilhouetteMask.h"
#include "Domain/ChunkedMap.h"
#include "Domain/CompositeTileOverrideProvider.h"
#include "Domain/ITileOverrideProvider.h"
#include "Domain/ItemType.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Overlays/OverlayAtlasBatch.h"
#include "Rendering/Overlays/SilhouetteMaskTexture.h"
#include "Rendering/Overlays/SilhouetteOverlayRenderer.h"
#include "Rendering/Selection/ISelectionDataProvider.h"
#include "Rendering/Selection/SelectionDataProviderAdapter.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/Selection/SelectionService.h"
#include "Services/ViewSettings.h"

#include <glm/gtc/matrix_transform.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace MapEditor;
using OverlayGlTests::GlGuard;
using OverlayGlTests::OffscreenFbo;
using OverlayGlTests::SolidSpriteSource;

void require(bool cond, std::string_view msg) {
  OverlayGlTests::requireCheck(cond, msg);
}

struct ForceDynamicProvider final : public Rendering::ISelectionDataProvider {
  const Services::Selection::SelectionService *svc = nullptr;
  explicit ForceDynamicProvider(const Services::Selection::SelectionService *s)
      : svc(s) {}
  bool hasSelection() const override { return svc && svc->hasSelection(); }
  uint64_t getSelectionRevision() const noexcept override {
    return 0u; // forces renderDynamic
  }
  size_t getSelectionCount() const override { return svc ? svc->size() : 0u; }
  bool hasSelectionAt(const Domain::Position &p) const override {
    return svc && svc->hasSelectionAt(p);
  }
  bool isGroundSelected(const Domain::Position &p) const override {
    return svc && svc->isGroundSelected(p);
  }
  bool isItemSelected(const Domain::Position &p, uint32_t i) const override {
    return svc && svc->isItemSelected(p, i);
  }
  bool isCreatureSelected(const Domain::Position &p) const override {
    return svc && svc->isCreatureSelected(p);
  }
  bool isSpawnSelected(const Domain::Position &p) const override {
    return svc && svc->isSpawnSelected(p);
  }
  bool hasSelectionInChunk(int32_t cx, int32_t cy, int32_t z) const override {
    return svc && svc->hasSelectionInChunk(cx, cy, z);
  }
  Domain::Position getMinBound() const override {
    return svc ? svc->getMinBound() : Domain::Position{};
  }
  Domain::Position getMaxBound() const override {
    return svc ? svc->getMaxBound() : Domain::Position{};
  }
  void forEachEntryOnFloor(int16_t f, const EntryCallback &cb) const override {
    if (svc && cb) {
      svc->forEachEntryOnFloor(
          f, [&](const auto &e) { cb(e.getPosition(), e.getType()); });
    }
  }
};

void testSilhouetteOverlayRendererWithSampler(
    const std::filesystem::path &shadersDir) {
  OffscreenFbo fbo(64, 64);
  fbo.clear(0.0f, 0.0f, 0.0f, 0.0f);

  // Build 64x64 packed GL_R8 mask:
  //   [16..47, 16..47] VISIBLE, outer ring has edge bits.
  //   [28..35, 28..35] OCCLUDED (0x02) -> must remain strictly alpha==0!
  std::vector<uint8_t> mask(64u * 64u, 0u);
  for (int y = 16; y <= 47; ++y) {
    for (int x = 16; x <= 47; ++x) {
      if (x >= 28 && x <= 35 && y >= 28 && y <= 35) {
        mask[y * 64 + x] = AppLogic::UnifiedMaskData::kBitOccluded;
      } else {
        uint8_t b = AppLogic::UnifiedMaskData::kBitVisible;
        if (y == 16) b |= AppLogic::UnifiedMaskData::kBitEdgeTop;
        if (y == 47) b |= AppLogic::UnifiedMaskData::kBitEdgeBot;
        if (x == 16) b |= AppLogic::UnifiedMaskData::kBitEdgeLeft;
        if (x == 47) b |= AppLogic::UnifiedMaskData::kBitEdgeRight;
        mask[y * 64 + x] = b;
      }
    }
  }

  // Simulate Dear ImGui v1.93.1 binding a dummy linear sampler object on unit 0.
  GLuint sampler = 0;
  glGenSamplers(1, &sampler);
  glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glSamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glBindSampler(0, sampler);

  Rendering::SilhouetteOverlayRenderer renderer;
  renderer.setShaderDirectory(shadersDir);
  require(renderer.ensureInitialized(), "SilhouetteOverlayRenderer init failed");
  require(glGetError() == GL_NO_ERROR,
          "GL error after SilhouetteOverlayRenderer::ensureInitialized");
  Rendering::SilhouetteMaskTexture maskTex;
  require(maskTex.uploadMask(64, 64, mask.data(), 1u), "uploadMask failed");
  require(maskTex.hasMask() && maskTex.width() == 64 && maskTex.height() == 64 &&
              maskTex.revision() == 1u,
          "SilhouetteMaskTexture metadata mismatch after upload");
  require(glGetError() == GL_NO_ERROR,
          "GL error after SilhouetteMaskTexture::uploadMask");

  Rendering::SilhouetteDrawParams dp;
  dp.quad_screen_px = {0.0f, 0.0f, 64.0f, 64.0f};
  dp.display_pos_px = {0.0f, 0.0f};
  dp.display_size_px = {64.0f, 64.0f};
  dp.fb_scale = {1.0f, 1.0f};
  dp.fb_size_px = {64, 64};
  dp.scissor_screen_px = {0, 0, 64, 64};
  dp.mask_origin_screen_px = {0.0f, 0.0f};
  dp.mask_world_min_px = {0.0f, 0.0f};
  dp.wash_color = {0.0f, 1.0f, 1.0f, 0.25f};
  dp.hatch_color = {0.0f, 1.0f, 1.0f, 0.5f};
  dp.halo_color = {0.0f, 0.0f, 0.0f, 0.85f};
  dp.core_color = {0.0f, 1.0f, 1.0f, 1.0f};
  dp.halo_width_px = 3.0f;
  dp.core_width_px = 1.5f;
  renderer.draw(maskTex, dp);
  glDeleteSamplers(1, &sampler);
  require(glGetError() == GL_NO_ERROR,
          "GL error after SilhouetteOverlayRenderer::draw");

  const auto px = fbo.readRgba();
  auto alphaAt = [&](int x, int y_top) {
    const int y_gl = 63 - y_top;
    return px[(y_gl * 64 + x) * 4 + 3];
  };
  require(alphaAt(32, 32) == 0u, "Occluded pixel must remain completely transparent");
  require(alphaAt(22, 22) > 0u, "Visible pixel must receive wash/hatch");
  require(alphaAt(16, 32) > 200u, "Shoreline edge pixel must receive outline core");

  // Verify Porter-Duff source-over preserves opaque FBO alpha == 255.
  fbo.clear(0.1f, 0.2f, 0.3f, 1.0f);
  renderer.draw(maskTex, dp);
  const auto pxOpaque = fbo.readRgba();
  auto opaqueAlphaAt = [&](int x, int y_top) {
    const int y_gl = 63 - y_top;
    return pxOpaque[(y_gl * 64 + x) * 4 + 3];
  };
  require(opaqueAlphaAt(22, 22) == 255u && opaqueAlphaAt(16, 32) == 255u,
          "Porter-Duff blend must preserve opaque FBO alpha == 255");
}

void testOverlayAtlasBatchAndTerrainSelectionParity(
    const std::filesystem::path &shadersDir) {
  auto src = std::make_shared<SolidSpriteSource>();
  src->add(10, 40, 200, 60);
  src->add(11, 220, 60, 40);
  Services::SpriteManager sm(src, true);
  require(sm.initializeAsync(1), "SpriteManager::initializeAsync failed");
  const auto *r1 = sm.preloadSprite(10);
  const auto *r2 = sm.preloadSprite(11);
  sm.syncLUTWithAtlas();
  require(r1 && r2, "preloadSprite failed");

  OffscreenFbo fbo(64, 32);
  fbo.clear(0.0f, 0.0f, 0.0f, 1.0f);
  GLuint sampler = 0;
  glGenSamplers(1, &sampler);
  glBindSampler(0, sampler);

  Rendering::OverlayAtlasBatch batch;
  batch.setShaderDirectory(shadersDir);
  require(batch.ensureInitialized(), "OverlayAtlasBatch init failed");
  std::array<Rendering::SpriteInstance, 2> inst{};
  inst[0].x = 0; inst[0].y = 0; inst[0].w = 32; inst[0].h = 32;
  inst[0].u_min = r1->u_min; inst[0].v_min = r1->v_min; inst[0].u_max = r1->u_max; inst[0].v_max = r1->v_max;
  inst[0].r = inst[0].g = inst[0].b = inst[0].a = 1.0f;
  inst[0].atlas_layer = static_cast<float>(r1->atlas_index);
  inst[1].x = 32; inst[1].y = 0; inst[1].w = 32; inst[1].h = 32;
  inst[1].u_min = r2->u_min; inst[1].v_min = r2->v_min; inst[1].u_max = r2->u_max; inst[1].v_max = r2->v_max;
  inst[1].r = inst[1].g = inst[1].b = inst[1].a = 1.0f;
  inst[1].atlas_layer = static_cast<float>(r2->atlas_index);
  batch.uploadInstances(inst);
  const glm::mat4 mvp = glm::ortho(0.0f, 64.0f, 32.0f, 0.0f, -1.0f, 1.0f);
  batch.drawRange(sm.getAtlasManager(), mvp, {0, 0, 64, 32}, {0, 0}, {1, 1},
                  {64, 32}, 0u, batch.getInstanceCount());
  glDeleteSamplers(1, &sampler);
  require(glGetError() == GL_NO_ERROR,
          "GL error after OverlayAtlasBatch::drawRange");
  const auto px = fbo.readRgba();
  require(px[(16 * 64 + 16) * 4 + 1] > 180u && px[(16 * 64 + 48) * 4 + 0] > 180u,
          "OverlayAtlasBatch must render both atlas sprites in 1 draw call");

  // Verify drawRange(first_instance > 0) offset binding and reset back to 0.
  fbo.clear(0.0f, 0.0f, 0.0f, 1.0f);
  batch.drawRange(sm.getAtlasManager(), mvp, {0, 0, 64, 32}, {0, 0}, {1, 1},
                  {64, 32}, 1u, 1u);
  require(glGetError() == GL_NO_ERROR,
          "GL error after OverlayAtlasBatch::drawRange(1, 1)");
  const auto pxSlice1 = fbo.readRgba();
  require(pxSlice1[(16 * 64 + 16) * 4 + 0] < 10u &&
              pxSlice1[(16 * 64 + 16) * 4 + 1] < 10u &&
              pxSlice1[(16 * 64 + 48) * 4 + 0] > 180u,
          "drawRange(1, 1) must render only inst[1] at (32, 0)");

  fbo.clear(0.0f, 0.0f, 0.0f, 1.0f);
  batch.drawRange(sm.getAtlasManager(), mvp, {0, 0, 64, 32}, {0, 0}, {1, 1},
                  {64, 32}, 0u, 1u);
  require(glGetError() == GL_NO_ERROR,
          "GL error after OverlayAtlasBatch::drawRange(0, 1)");
  const auto pxSlice0 = fbo.readRgba();
  require(pxSlice0[(16 * 64 + 16) * 4 + 1] > 180u &&
              pxSlice0[(16 * 64 + 48) * 4 + 0] < 10u &&
              pxSlice0[(16 * 64 + 48) * 4 + 1] < 10u,
          "drawRange(0, 1) after non-zero slice must reset offset to 0 and render only inst[0]");

  // TerrainPass GPU MDI cached selection vs ForceDynamic parity check.
  Services::ClientDataService cd;
  Domain::ItemDefinition gdef;
  gdef.server_id = 100; gdef.client_id = 100; gdef.group = Domain::ItemGroup::Ground;
  gdef.sprite_ids = {10};
  cd.getMutableItemDefinitionStore().setItems({gdef});
  sm.optimizeItemSprites(cd.getMutableItemDefinitionStore().getItemTypes(), false);

  Domain::ChunkedMap map;
  map.createNew(64, 64, 1098);
  for (int32_t y = 0; y < 8; ++y) {
    for (int32_t x = 0; x < 8; ++x) {
      map.getOrCreateTile({x, y, 7})
          ->emplaceGround(100, cd.getItemTypeByServerId(100));
    }
  }

  Services::Selection::SelectionService sel;
  sel.selectGround(&map, {2, 2, 7});
  sel.selectGround(&map, {3, 2, 7});
  Rendering::SelectionDataProviderAdapter cachedProv(&sel);
  ForceDynamicProvider dynProv(&sel);
  Services::ViewSettings vs;
  vs.show_all_floors = false;
  vs.show_spawns = false;

  Rendering::MapRenderer renderer(&cd, &sm);
  renderer.setShaderDirectory(shadersDir);
  require(renderer.initialize(), "MapRenderer init failed");
  renderer.setViewSettings(&vs);
  renderer.setFloor(7);
  renderer.setCameraPosition(4.0f, 4.0f);
  renderer.setZoom(1.0f);
  Rendering::AnimationTicks ticks{};

  GLuint rfbo = 0;
  glGenFramebuffers(1, &rfbo);
  auto readRendererRgba = [&](std::vector<uint8_t> &dst) {
    glFinish();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, rfbo);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, renderer.getTextureId(), 0);
    glReadPixels(0, 0, 256, 256, GL_RGBA, GL_UNSIGNED_BYTE, dst.data());
  };

  Rendering::RenderState stateCached(nullptr, shadersDir);
  Rendering::RenderState stateDyn(nullptr, shadersDir);
  renderer.setSelectionProvider(&cachedProv);
  renderer.render(map, stateCached, 256, 256, ticks);
  std::vector<uint8_t> imgCached(256u * 256u * 4u);
  readRendererRgba(imgCached);

  renderer.setSelectionProvider(&dynProv);
  renderer.render(map, stateDyn, 256, 256, ticks);
  std::vector<uint8_t> imgDyn(256u * 256u * 4u);
  readRendererRgba(imgDyn);

  auto checkPx = [&](const std::vector<uint8_t> &img, int x, int y_top) {
    const int y_gl = 255 - y_top;
    const size_t idx = (static_cast<size_t>(y_gl) * 256u + x) * 4u;
    return std::array<uint8_t, 4>{img[idx], img[idx + 1], img[idx + 2],
                                  img[idx + 3]};
  };
  const auto unselPx = checkPx(imgCached, 144, 144);
  require(unselPx[0] < 80 && unselPx[1] > 170 && unselPx[2] < 100,
          "Unselected tile (4,4) must be bright green, got " +
              std::to_string(unselPx[0]) + "," + std::to_string(unselPx[1]) +
              "," + std::to_string(unselPx[2]));
  const auto selPx = checkPx(imgCached, 80, 80);
  require(selPx[0] < 50 && selPx[1] >= 70 && selPx[1] <= 130 && selPx[2] < 60,
          "Selected tile (2,2) must be darkened green, got " +
              std::to_string(selPx[0]) + "," + std::to_string(selPx[1]) + "," +
              std::to_string(selPx[2]));

  auto countDiffPixels = [](const std::vector<uint8_t> &a,
                            const std::vector<uint8_t> &b) {
    size_t d = 0;
    for (size_t i = 0; i < a.size(); i += 4) {
      if (std::abs(int(a[i]) - int(b[i])) > 1 ||
          std::abs(int(a[i + 1]) - int(b[i + 1])) > 1 ||
          std::abs(int(a[i + 2]) - int(b[i + 2])) > 1) {
        ++d;
      }
    }
    return d;
  };
  const size_t diff = countDiffPixels(imgCached, imgDyn);
  require(diff == 0u,
          "Cached MDI selection must match ForceDynamic pixels (diff=" +
              std::to_string(diff) + ")");

  // Modern mode (classic selection shade OFF): selected tile (2,2) must stay
  // un-darkened (1.0x natural brightness) with 100% renderCached == ForceDynamic
  // parity, even when toggled live on an already-cached RenderState!
  renderer.setClassicSelectionShade(false);
  require(!renderer.isClassicSelectionShadeEnabled(),
          "setClassicSelectionShade(false) must disable Classic shading");

  renderer.setSelectionProvider(&cachedProv);
  renderer.render(map, stateCached, 256, 256, ticks);
  std::vector<uint8_t> imgModernCached(256u * 256u * 4u);
  readRendererRgba(imgModernCached);

  renderer.setSelectionProvider(&dynProv);
  renderer.render(map, stateDyn, 256, 256, ticks);
  std::vector<uint8_t> imgModernDyn(256u * 256u * 4u);
  readRendererRgba(imgModernDyn);

  const auto modernSelPx = checkPx(imgModernCached, 80, 80);
  const auto modernUnselPx = checkPx(imgModernCached, 144, 144);
  require(modernSelPx[0] < 80 && modernSelPx[1] > 170 && modernSelPx[2] < 100,
          "Modern mode selected tile (2,2) must stay un-darkened 1.0x bright "
          "green, got " +
              std::to_string(modernSelPx[0]) + "," +
              std::to_string(modernSelPx[1]) + "," +
              std::to_string(modernSelPx[2]));
  require(std::abs(int(modernSelPx[0]) - int(modernUnselPx[0])) <= 1 &&
              std::abs(int(modernSelPx[1]) - int(modernUnselPx[1])) <= 1 &&
              std::abs(int(modernSelPx[2]) - int(modernUnselPx[2])) <= 1,
          "Modern mode selected tile (2,2) must match unselected (4,4) brightness");

  const size_t diffModern = countDiffPixels(imgModernCached, imgModernDyn);
  require(diffModern == 0u,
          "Modern mode cached MDI must match ForceDynamic pixels (diff=" +
              std::to_string(diffModern) + ")");

  // Switching back to Classic shading immediately re-applies 0.5x darkening.
  renderer.setClassicSelectionShade(true);
  renderer.setSelectionProvider(&cachedProv);
  renderer.render(map, stateCached, 256, 256, ticks);
  std::vector<uint8_t> imgRestoredClassic(256u * 256u * 4u);
  readRendererRgba(imgRestoredClassic);
  const auto restoredSelPx = checkPx(imgRestoredClassic, 80, 80);
  require(restoredSelPx[1] >= 70 && restoredSelPx[1] <= 130,
          "Re-enabling Classic shade must restore 0.5x darkening on tile (2,2)");

  glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
  glDeleteFramebuffers(1, &rfbo);
}

struct MockTileOverrideProvider final : public Domain::ITileOverrideProvider {
  struct Entry {
    Domain::Position pos{};
    Domain::TileOverrideView view{};
  };
  std::vector<Entry> entries;

  bool hasOverridesInChunk(int32_t cx, int32_t cy,
                           int16_t floor_z) const noexcept override {
    for (const auto &e : entries) {
      if ((e.pos.x >> 5) == cx && (e.pos.y >> 5) == cy && e.pos.z == floor_z) {
        return true;
      }
    }
    return false;
  }

  const Domain::Tile *findOverrideTile(int32_t x, int32_t y,
                                       int16_t z) const noexcept override {
    const auto v = resolveOverride(x, y, z);
    return (v.kind == Domain::TileOverrideKind::Replace) ? v.tile : nullptr;
  }

  Domain::TileOverrideView resolveOverride(int32_t x, int32_t y,
                                           int16_t z) const noexcept override {
    for (const auto &e : entries) {
      if (e.pos.x == x && e.pos.y == y && e.pos.z == z) {
        return e.view;
      }
    }
    return {};
  }

  void collectOverrideChunks(
      int32_t min_cx, int32_t min_cy, int32_t max_cx, int32_t max_cy,
      int16_t floor_z,
      std::vector<std::pair<int32_t, int32_t>> &out_chunks) const override {
    for (const auto &e : entries) {
      if (e.pos.z != floor_z) {
        continue;
      }
      const int32_t cx = e.pos.x >> 5;
      const int32_t cy = e.pos.y >> 5;
      if (cx >= min_cx && cx <= max_cx && cy >= min_cy && cy <= max_cy) {
        out_chunks.emplace_back(cx, cy);
      }
    }
  }
};

void testWysiwygTileOverrideRendering(const std::filesystem::path &shadersDir) {
  auto src = std::make_shared<SolidSpriteSource>();
  src->add(10, 20, 220, 30);   // Green ground
  src->add(20, 240, 20, 20);   // Red ground
  src->add(30, 20, 40, 240);   // Blue item
  src->add(40, 240, 240, 240); // White item / ground
  Services::SpriteManager sm(src, true);
  require(sm.initializeAsync(1), "SpriteManager::initializeAsync failed");
  require(sm.preloadSprite(10) && sm.preloadSprite(20) &&
              sm.preloadSprite(30) && sm.preloadSprite(40),
          "preloadSprite failed in override test");
  sm.syncLUTWithAtlas();

  Services::ClientDataService cd;
  Domain::ItemDefinition greenG{};
  greenG.server_id = 100; greenG.client_id = 100; greenG.group = Domain::ItemGroup::Ground;
  greenG.sprite_ids = {10};
  Domain::ItemDefinition redG{};
  redG.server_id = 101; redG.client_id = 101; redG.group = Domain::ItemGroup::Ground;
  redG.sprite_ids = {20};
  Domain::ItemDefinition blueItem{};
  blueItem.server_id = 200; blueItem.client_id = 200; blueItem.group = Domain::ItemGroup::None;
  blueItem.sprite_ids = {30};
  Domain::ItemDefinition whiteItem{};
  whiteItem.server_id = 201; whiteItem.client_id = 201; whiteItem.group = Domain::ItemGroup::None;
  whiteItem.sprite_ids = {40};
  Domain::ItemDefinition whiteG{};
  whiteG.server_id = 102; whiteG.client_id = 102; whiteG.group = Domain::ItemGroup::Ground;
  whiteG.sprite_ids = {40};
  cd.getMutableItemDefinitionStore().setItems(
      {greenG, redG, whiteG, blueItem, whiteItem});
  sm.optimizeItemSprites(cd.getMutableItemDefinitionStore().getItemTypes(), false);

  Domain::ChunkedMap map;
  map.createNew(128, 128, 1098);
  for (int32_t y = 0; y < 8; ++y) {
    for (int32_t x = 0; x < 8; ++x) {
      map.getOrCreateTile({x, y, 7})
          ->emplaceGround(100, cd.getItemTypeByServerId(100));
    }
  }
  require(map.getChunk(1, 1, 7) == nullptr,
          "Chunk (1,1) must be unallocated empty void for virtual-chunk test");

  Services::ViewSettings vs;
  vs.show_all_floors = false;
  vs.show_spawns = false;

  Rendering::MapRenderer renderer(&cd, &sm);
  renderer.setShaderDirectory(shadersDir);
  require(renderer.initialize(), "MapRenderer init failed in override test");
  renderer.setViewSettings(&vs);
  renderer.setFloor(7);
  renderer.setZoom(1.0f);
  Rendering::RenderState state(nullptr, shadersDir);
  Rendering::AnimationTicks ticks{};

  GLuint rfbo = 0;
  glGenFramebuffers(1, &rfbo);
  std::vector<uint8_t> img(256u * 256u * 4u);
  auto renderAndSample = [&](float camX, float camY, int pxX, int pxYTop) {
    renderer.setCameraPosition(camX, camY);
    renderer.render(map, state, 256, 256, ticks);
    glFinish();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, rfbo);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, renderer.getTextureId(), 0);
    glReadPixels(0, 0, 256, 256, GL_RGBA, GL_UNSIGNED_BYTE, img.data());
    const int y_gl = 255 - pxYTop;
    const size_t idx = (static_cast<size_t>(y_gl) * 256u + pxX) * 4u;
    return std::array<uint8_t, 4>{img[idx], img[idx + 1], img[idx + 2],
                                  img[idx + 3]};
  };
  auto sampleCurrent = [&](int pxX, int pxYTop) {
    const int y_gl = 255 - pxYTop;
    const size_t idx = (static_cast<size_t>(y_gl) * 256u + pxX) * 4u;
    return std::array<uint8_t, 4>{img[idx], img[idx + 1], img[idx + 2],
                                  img[idx + 3]};
  };

  // 1) Virtual-only chunk rendering in completely empty void (chunk 1,1).
  Domain::Tile voidRedTile(Domain::Position{34, 34, 7});
  voidRedTile.emplaceGround(101, cd.getItemTypeByServerId(101));
  MockTileOverrideProvider voidProv;
  voidProv.entries.push_back(
      {{34, 34, 7},
       Domain::TileOverrideView{.kind = Domain::TileOverrideKind::Replace,
                                .tile = &voidRedTile}});
  renderer.setTileOverrideProvider(&voidProv);
  const auto voidRedPx = renderAndSample(34.0f, 34.0f, 144, 144);
  const auto voidEmptyPx = sampleCurrent(176, 144);
  require(voidRedPx[0] > 200 && voidRedPx[1] < 60 && voidRedPx[2] < 60,
          "Virtual-only chunk tile (34,34) in empty void must render bright red");
  require(voidEmptyPx[0] < 60 && voidEmptyPx[1] < 60 && voidEmptyPx[2] < 60,
          "Adjacent void tile (35,34) must remain map background");

  // 2) Delete + translucent underlay_ground + per-slot mask + tint_invalid.
  Domain::Item underlayGreen(100);
  underlayGreen.setType(cd.getItemTypeByServerId(100));

  Domain::Tile blendGroundTile(Domain::Position{4, 4, 7});
  blendGroundTile.emplaceGround(101, cd.getItemTypeByServerId(101));

  Domain::Tile perSlotTile(Domain::Position{5, 4, 7});
  perSlotTile.emplaceGround(100, cd.getItemTypeByServerId(100));
  auto itBlue = std::make_unique<Domain::Item>(200);
  itBlue->setType(cd.getItemTypeByServerId(200));
  perSlotTile.addItemDirect(std::move(itBlue));
  auto itWhite = std::make_unique<Domain::Item>(201);
  itWhite->setType(cd.getItemTypeByServerId(201));
  perSlotTile.addItemDirect(std::move(itWhite));

  Domain::Tile invalidTile(Domain::Position{6, 4, 7});
  invalidTile.emplaceGround(102, cd.getItemTypeByServerId(102));

  MockTileOverrideProvider mixProv;
  mixProv.entries.push_back(
      {{2, 2, 7},
       Domain::TileOverrideView{.kind = Domain::TileOverrideKind::Delete}});
  mixProv.entries.push_back(
      {{4, 4, 7},
       Domain::TileOverrideView{.kind = Domain::TileOverrideKind::Replace,
                                .tile = &blendGroundTile,
                                .underlay_ground = &underlayGreen,
                                .translucent_alpha = 0.50f,
                                .ground_translucent = true}});
  mixProv.entries.push_back(
      {{5, 4, 7},
       Domain::TileOverrideView{.kind = Domain::TileOverrideKind::Replace,
                                .tile = &perSlotTile,
                                .translucent_alpha = 0.50f,
                                .translucent_item_mask = (uint64_t{1} << 1)}});
  mixProv.entries.push_back(
      {{6, 4, 7},
       Domain::TileOverrideView{.kind = Domain::TileOverrideKind::Replace,
                                .tile = &invalidTile,
                                .translucent_alpha = 1.0f,
                                .ground_translucent = true,
                                .tint_invalid = true}});

  // Prime static GPU chunk VBOs first, then apply overrides live!
  renderer.setTileOverrideProvider(nullptr);
  const auto baselineTile22 = renderAndSample(4.0f, 4.0f, 80, 80);
  require(baselineTile22[1] > 180, "Baseline cached tile (2,2) must be green");

  renderer.setTileOverrideProvider(&mixProv);
  const auto deletedPx = renderAndSample(4.0f, 4.0f, 80, 80);
  const auto untouchedPx = sampleCurrent(112, 80);
  const auto blendGroundPx = sampleCurrent(144, 144);
  const auto perSlotPx = sampleCurrent(176, 144);
  const auto invalidPx = sampleCurrent(208, 144);
  require(deletedPx[1] < 60 && untouchedPx[1] > 180,
          "TileOverrideKind::Delete must erase (2,2) while keeping (3,2) green");
  require(blendGroundPx[0] >= 95 && blendGroundPx[0] <= 165 &&
              blendGroundPx[1] >= 95 && blendGroundPx[1] <= 165,
          "Translucent red over underlay_ground green must blend ~50/50");
  require(perSlotPx[2] > 200 && perSlotPx[0] >= 95 && perSlotPx[0] <= 165,
          "Opaque slot 0 blue must stay 1.0x under 50% translucent slot 1 white");
  require(invalidPx[0] > 200 && invalidPx[1] < 120 && invalidPx[2] < 120,
          "tint_invalid must tint flagged white ground crimson even at 1.0x");

  // 3) CompositeTileOverrideProvider: primary Delete beats secondary Replace.
  Domain::Tile secRedTile(Domain::Position{2, 2, 7});
  secRedTile.emplaceGround(101, cd.getItemTypeByServerId(101));
  Domain::Tile secRedTile32(Domain::Position{3, 2, 7});
  secRedTile32.emplaceGround(101, cd.getItemTypeByServerId(101));
  MockTileOverrideProvider secProv;
  secProv.entries.push_back(
      {{2, 2, 7},
       Domain::TileOverrideView{.kind = Domain::TileOverrideKind::Replace,
                                .tile = &secRedTile}});
  secProv.entries.push_back(
      {{3, 2, 7},
       Domain::TileOverrideView{.kind = Domain::TileOverrideKind::Replace,
                                .tile = &secRedTile32}});
  Domain::CompositeTileOverrideProvider composite(&mixProv, &secProv);
  renderer.setTileOverrideProvider(&composite);
  const auto compDelPx = renderAndSample(4.0f, 4.0f, 80, 80);
  const auto compSecPx = sampleCurrent(112, 80);
  require(compDelPx[0] < 60 && compDelPx[1] < 60,
          "Composite primary Delete must override secondary Replace at (2,2)");
  require(compSecPx[0] > 200 && compSecPx[1] < 60,
          "Composite secondary Replace must pass through at (3,2)");

  // 4) Unbinding overrides restores untouched cached GPU chunk VBO identically!
  renderer.setTileOverrideProvider(nullptr);
  const auto restoredPx = renderAndSample(4.0f, 4.0f, 80, 80);
  require(restoredPx[1] > 180 && restoredPx[0] < 60,
          "Clearing overrides must immediately restore untouched cached VBO");

  glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
  glDeleteFramebuffers(1, &rfbo);
}

} // namespace

int main() {
  try {
    GlGuard guard("SilhouetteOverlayGlTests");
    const auto shadersDir =
        std::filesystem::path(SILHOUETTE_GL_SOURCE_DIR) / "shaders";
    testSilhouetteOverlayRendererWithSampler(shadersDir);
    testOverlayAtlasBatchAndTerrainSelectionParity(shadersDir);
    testWysiwygTileOverrideRendering(shadersDir);
    PreviewOverlayGlCases::runAll(shadersDir);
    CreaturePreviewGlCases::runAll(shadersDir);
    std::cout << "SilhouetteOverlayGlTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "SilhouetteOverlayGlTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
