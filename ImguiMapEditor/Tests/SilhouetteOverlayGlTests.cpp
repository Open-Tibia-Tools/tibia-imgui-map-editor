#include "Tests/CreaturePreviewGlCases.h"
#include "Tests/OverlayGlTestHelpers.h"
#include "Tests/PreviewOverlayGlCases.h"

#include "Application/Selection/UnifiedSilhouetteMask.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ItemType.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Overlays/OverlayAtlasBatch.h"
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
  require(renderer.uploadMask(64, 64, mask.data(), 1u), "uploadMask failed");
  require(glGetError() == GL_NO_ERROR,
          "GL error after SilhouetteOverlayRenderer::uploadMask");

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
  renderer.draw(dp);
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
  renderer.draw(dp);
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

  Rendering::RenderState stateCached(nullptr, shadersDir);
  Rendering::RenderState stateDyn(nullptr, shadersDir);
  renderer.setSelectionProvider(&cachedProv);
  renderer.render(map, stateCached, 256, 256, ticks);
  glFinish();
  std::vector<uint8_t> imgCached(256u * 256u * 4u);
  GLuint rfbo = 0;
  glGenFramebuffers(1, &rfbo);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, rfbo);
  glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                         GL_TEXTURE_2D, renderer.getTextureId(), 0);
  glReadPixels(0, 0, 256, 256, GL_RGBA, GL_UNSIGNED_BYTE, imgCached.data());

  renderer.setSelectionProvider(&dynProv);
  renderer.render(map, stateDyn, 256, 256, ticks);
  glFinish();
  std::vector<uint8_t> imgDyn(256u * 256u * 4u);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, rfbo);
  glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                         GL_TEXTURE_2D, renderer.getTextureId(), 0);
  glReadPixels(0, 0, 256, 256, GL_RGBA, GL_UNSIGNED_BYTE, imgDyn.data());
  glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
  glDeleteFramebuffers(1, &rfbo);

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

  size_t diff = 0;
  for (size_t i = 0; i < imgCached.size(); i += 4) {
    if (std::abs(int(imgCached[i]) - int(imgDyn[i])) > 1 ||
        std::abs(int(imgCached[i + 1]) - int(imgDyn[i + 1])) > 1 ||
        std::abs(int(imgCached[i + 2]) - int(imgDyn[i + 2])) > 1) {
      ++diff;
    }
  }
  require(diff == 0u,
          "Cached MDI selection must match ForceDynamic pixels (diff=" +
              std::to_string(diff) +
              " c0=" + std::to_string(imgCached[0]) + "," +
              std::to_string(imgCached[1]) + "," + std::to_string(imgCached[2]) +
              "," + std::to_string(imgCached[3]) +
              " d0=" + std::to_string(imgDyn[0]) + "," +
              std::to_string(imgDyn[1]) + "," + std::to_string(imgDyn[2]) + "," +
              std::to_string(imgDyn[3]) +
              " cMid=" + std::to_string(imgCached[(96 * 256 + 96) * 4]) + "," +
              std::to_string(imgCached[(96 * 256 + 96) * 4 + 1]) +
              " dMid=" + std::to_string(imgDyn[(96 * 256 + 96) * 4]) + "," +
              std::to_string(imgDyn[(96 * 256 + 96) * 4 + 1]) + ")");
}

} // namespace

int main() {
  try {
    GlGuard guard("SilhouetteOverlayGlTests");
    const auto shadersDir =
        std::filesystem::path(SILHOUETTE_GL_SOURCE_DIR) / "shaders";
    testSilhouetteOverlayRendererWithSampler(shadersDir);
    testOverlayAtlasBatchAndTerrainSelectionParity(shadersDir);
    PreviewOverlayGlCases::runAll(shadersDir);
    CreaturePreviewGlCases::runAll(shadersDir);
    std::cout << "SilhouetteOverlayGlTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "SilhouetteOverlayGlTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
