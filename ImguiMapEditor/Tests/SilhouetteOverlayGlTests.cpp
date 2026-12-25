#include <glad/glad.h>
#include <GLFW/glfw3.h>

#include "Application/Selection/UnifiedSilhouetteMask.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/FluidColorMap.h"
#include "Domain/ItemType.h"
#include "IO/ISpriteSource.h"
#include "Presentation/Overlays/PreviewOverlay.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Overlays/OverlayAtlasBatch.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include "Rendering/Overlays/SilhouetteOverlayRenderer.h"
#include "Rendering/Resources/ShaderLoader.h"
#include "Rendering/Selection/ISelectionDataProvider.h"
#include "Rendering/Selection/SelectionDataProviderAdapter.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/Selection/SelectionService.h"
#include "Services/ViewSettings.h"
#include "Tests/TestImGuiHarness.h"
#include "Tests/TestTempDir.h"
#include <fstream>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

using namespace MapEditor;

void require(bool cond, const std::string &msg) {
  if (!cond) throw std::runtime_error(msg);
}

struct GlGuard {
  GLFWwindow *win = nullptr;
  GlGuard() {
    if (!glfwInit()) throw std::runtime_error("glfwInit failed");
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 5);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    win = glfwCreateWindow(128, 128, "SilhouetteOverlayGlTests", nullptr, nullptr);
    if (!win) {
      glfwDefaultWindowHints();
      glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
      win = glfwCreateWindow(128, 128, "SilhouetteOverlayGlTests", nullptr, nullptr);
    }
    if (!win) {
      glfwTerminate();
      throw std::runtime_error("glfwCreateWindow failed");
    }
    glfwMakeContextCurrent(win);
    if (!gladLoadGLLoader(reinterpret_cast<GLADloadproc>(glfwGetProcAddress))) {
      glfwDestroyWindow(win);
      glfwTerminate();
      throw std::runtime_error("gladLoadGLLoader failed");
    }
  }
  ~GlGuard() {
    if (win) glfwDestroyWindow(win);
    glfwTerminate();
  }
};

struct OffscreenFbo {
  GLuint fbo = 0, tex = 0;
  int w = 0, h = 0;
  OffscreenFbo(int width, int height) : w(width), h(height) {
    glGenFramebuffers(1, &fbo);
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
  }
  ~OffscreenFbo() {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (tex) glDeleteTextures(1, &tex);
    if (fbo) glDeleteFramebuffers(1, &fbo);
  }
  void clear(float r, float g, float b, float a) const {
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, w, h);
    glClearColor(r, g, b, a);
    glClear(GL_COLOR_BUFFER_BIT);
  }
  std::vector<uint8_t> readRgba() const {
    std::vector<uint8_t> buf(static_cast<size_t>(w) * h * 4u);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, buf.data());
    return buf;
  }
};

struct SolidSpriteSource final : public IO::ISpriteSource {
  std::unordered_map<uint32_t, IO::DecodedSprite> sprites;
  uint32_t max_id = 0;
  void add(uint32_t id, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    IO::DecodedSprite sp; sp.width = 32; sp.height = 32;
    sp.rgba_data.resize(32u * 32u * 4u);
    for (size_t i = 0; i < 32u * 32u; ++i) {
      sp.rgba_data[i * 4 + 0] = r; sp.rgba_data[i * 4 + 1] = g;
      sp.rgba_data[i * 4 + 2] = b; sp.rgba_data[i * 4 + 3] = a;
    }
    sprites[id] = std::move(sp);
    max_id = std::max(max_id, id);
  }
  uint32_t getSpriteCount() const override { return max_id; }
  uint32_t getSignature() const override { return 0xABCDu; }
  bool isTransparent() const override { return true; }
  std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t) const override { return {32u, 32u}; }
  std::optional<IO::DecodedSprite> loadDecodedSprite(uint32_t id) override {
    auto it = sprites.find(id);
    return it == sprites.end() ? std::nullopt : std::optional<IO::DecodedSprite>(it->second);
  }
};

struct ForceDynamicProvider final : public Rendering::ISelectionDataProvider {
  const Services::Selection::SelectionService *svc = nullptr;
  explicit ForceDynamicProvider(const Services::Selection::SelectionService *s) : svc(s) {}
  bool hasSelection() const override { return svc && svc->hasSelection(); }
  uint64_t getSelectionRevision() const noexcept override { return 0u; } // forces renderDynamic
  size_t getSelectionCount() const override { return svc ? svc->size() : 0u; }
  bool hasSelectionAt(const Domain::Position &p) const override { return svc && svc->hasSelectionAt(p); }
  bool isGroundSelected(const Domain::Position &p) const override { return svc && svc->isGroundSelected(p); }
  bool isItemSelected(const Domain::Position &p, uint32_t i) const override { return svc && svc->isItemSelected(p, i); }
  bool isCreatureSelected(const Domain::Position &p) const override { return svc && svc->isCreatureSelected(p); }
  bool isSpawnSelected(const Domain::Position &p) const override { return svc && svc->isSpawnSelected(p); }
  bool hasSelectionInChunk(int32_t cx, int32_t cy, int32_t z) const override { return svc && svc->hasSelectionInChunk(cx, cy, z); }
  Domain::Position getMinBound() const override { return svc ? svc->getMinBound() : Domain::Position{}; }
  Domain::Position getMaxBound() const override { return svc ? svc->getMaxBound() : Domain::Position{}; }
  void forEachEntryOnFloor(int16_t f, const EntryCallback &cb) const override {
    if (svc && cb) svc->forEachEntryOnFloor(f, [&](const auto &e) { cb(e.getPosition(), e.getType()); });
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
  require(glGetError() == GL_NO_ERROR, "GL error after SilhouetteOverlayRenderer::ensureInitialized");
  require(renderer.uploadMask(64, 64, mask.data(), 1u), "uploadMask failed");
  require(glGetError() == GL_NO_ERROR, "GL error after SilhouetteOverlayRenderer::uploadMask");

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
  require(glGetError() == GL_NO_ERROR, "GL error after SilhouetteOverlayRenderer::draw");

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
  Rendering::SpriteInstance inst[2]{};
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
  batch.drawRange(sm.getAtlasManager(), mvp, {0, 0, 64, 32}, {0, 0}, {1, 1}, {64, 32}, 1u, 1u);
  require(glGetError() == GL_NO_ERROR, "GL error after OverlayAtlasBatch::drawRange(1, 1)");
  const auto pxSlice1 = fbo.readRgba();
  require(pxSlice1[(16 * 64 + 16) * 4 + 0] < 10u &&
              pxSlice1[(16 * 64 + 16) * 4 + 1] < 10u &&
              pxSlice1[(16 * 64 + 48) * 4 + 0] > 180u,
          "drawRange(1, 1) must render only inst[1] at (32, 0)");

  fbo.clear(0.0f, 0.0f, 0.0f, 1.0f);
  batch.drawRange(sm.getAtlasManager(), mvp, {0, 0, 64, 32}, {0, 0}, {1, 1}, {64, 32}, 0u, 1u);
  require(glGetError() == GL_NO_ERROR, "GL error after OverlayAtlasBatch::drawRange(0, 1)");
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
  for (int32_t y = 0; y < 8; ++y)
    for (int32_t x = 0; x < 8; ++x)
      map.getOrCreateTile({x, y, 7})->emplaceGround(100, cd.getItemTypeByServerId(100));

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

  Rendering::RenderState stateCached, stateDyn;
  renderer.setSelectionProvider(&cachedProv);
  renderer.render(map, stateCached, 256, 256, ticks);
  glFinish();
  std::vector<uint8_t> imgCached(256u * 256u * 4u);
  GLuint rfbo = 0;
  glGenFramebuffers(1, &rfbo);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, rfbo);
  glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, renderer.getTextureId(), 0);
  glReadPixels(0, 0, 256, 256, GL_RGBA, GL_UNSIGNED_BYTE, imgCached.data());

  renderer.setSelectionProvider(&dynProv);
  renderer.render(map, stateDyn, 256, 256, ticks);
  glFinish();
  std::vector<uint8_t> imgDyn(256u * 256u * 4u);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, rfbo);
  glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, renderer.getTextureId(), 0);
  glReadPixels(0, 0, 256, 256, GL_RGBA, GL_UNSIGNED_BYTE, imgDyn.data());
  glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
  glDeleteFramebuffers(1, &rfbo);

  auto checkPx = [&](const std::vector<uint8_t> &img, int x, int y_top) {
    const int y_gl = 255 - y_top;
    const size_t idx = (static_cast<size_t>(y_gl) * 256u + x) * 4u;
    return std::array<uint8_t, 4>{img[idx], img[idx + 1], img[idx + 2], img[idx + 3]};
  };
  const auto unselPx = checkPx(imgCached, 144, 144);
  require(unselPx[0] < 80 && unselPx[1] > 170 && unselPx[2] < 100,
          "Unselected tile (4,4) must be bright green, got " +
              std::to_string(unselPx[0]) + "," + std::to_string(unselPx[1]) + "," +
              std::to_string(unselPx[2]));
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
              " c0=" + std::to_string(imgCached[0]) + "," + std::to_string(imgCached[1]) + "," +
              std::to_string(imgCached[2]) + "," + std::to_string(imgCached[3]) +
              " d0=" + std::to_string(imgDyn[0]) + "," + std::to_string(imgDyn[1]) + "," +
              std::to_string(imgDyn[2]) + "," + std::to_string(imgDyn[3]) +
              " cMid=" + std::to_string(imgCached[(96 * 256 + 96) * 4]) + "," +
              std::to_string(imgCached[(96 * 256 + 96) * 4 + 1]) +
              " dMid=" + std::to_string(imgDyn[(96 * 256 + 96) * 4]) + "," +
              std::to_string(imgDyn[(96 * 256 + 96) * 4 + 1]) + ")");
}

void testPreviewOverlayDrawLayer3FluidAndKindStrictCreature(
    const std::filesystem::path &shadersDir) {
  TestHarness::ScopedHeadlessImGui imgui;

  auto src = std::make_shared<SolidSpriteSource>();
  src->add(100, 90, 90, 90);    // Ground preview sprite
  src->add(200, 10, 10, 10);    // Fluid index 0 (LIQUID_NONE)
  src->add(201, 20, 20, 220);   // Fluid index 1 (LIQUID_WATER)
  src->add(202, 220, 20, 20);   // Fluid index 2 (LIQUID_BLOOD)
  src->add(203, 140, 80, 20);   // Fluid index 3
  src->add(204, 20, 200, 20);   // Fluid index 4
  src->add(205, 220, 220, 20);  // Fluid index 5
  src->add(206, 240, 240, 240); // Fluid index 6
  src->add(207, 180, 20, 200);  // Fluid index 7
  src->add(300, 250, 40, 40);   // Colliding Monster outfit sprite
  src->add(301, 40, 250, 120);  // Colliding NPC outfit sprite

  Services::ClientDataService cd;
  Domain::ItemDefinition groundDef{};
  groundDef.server_id = 100;
  groundDef.client_id = 100;
  groundDef.group = Domain::ItemGroup::Ground;
  groundDef.sprite_ids = {100};

  // Layer-3 OnTop fluid container whose draw_offset=(8,8) at (6,6,7) overlaps (5,5,7).
  Domain::ItemDefinition fluidOnTop{};
  fluidOnTop.server_id = 500;
  fluidOnTop.client_id = 500;
  fluidOnTop.group = Domain::ItemGroup::Fluid;
  fluidOnTop.flags = Domain::ItemFlag::OnTop;
  fluidOnTop.pattern_x = 4;
  fluidOnTop.pattern_y = 2;
  fluidOnTop.draw_offset_x = 8;
  fluidOnTop.draw_offset_y = 8;
  fluidOnTop.sprite_ids = {200, 201, 202, 203, 204, 205, 206, 207};
  cd.getMutableItemDefinitionStore().setItems({groundDef, fluidOnTop});

  // Register colliding Monster & NPC "Armenius" with distinct lookTypes/sprites.
  TestHarness::ScopedTempDir tmp("tme_preview_draw_parity");
  const auto monXml = tmp.path / "monsters.xml";
  const auto npcXml = tmp.path / "npcs.xml";
  {
    std::ofstream out(monXml, std::ios::binary);
    out << R"(<monsters><monster name="Armenius" looktype="10"/></monsters>)";
  }
  {
    std::ofstream out(npcXml, std::ios::binary);
    out << R"(<npcs><npc name="Armenius" looktype="20"/></npcs>)";
  }
  require(cd.loadCreatureData(monXml) && cd.loadCreatureData(npcXml),
          "Failed to load colliding creature XMLs for PreviewOverlayDraw test");

  auto makeOutfit = [](uint16_t id, uint32_t spriteId) {
    IO::ClientItem o{};
    o.id = id;
    o.width = 1;
    o.height = 1;
    o.layers = 1;
    o.pattern_x = 4;
    o.pattern_y = 1;
    o.pattern_z = 1;
    o.frames = 1;
    o.sprite_ids = {spriteId, spriteId, spriteId, spriteId};
    return o;
  };
  cd.registerOutfitData(makeOutfit(10, 300));
  cd.registerOutfitData(makeOutfit(20, 301));

  Domain::ChunkedMap map;
  map.createNew(32, 32, 1098);
  auto *occTile = map.getOrCreateTile({6, 6, 7});
  auto fluidItem = std::make_unique<Domain::Item>(500, Domain::LIQUID_BLOOD);
  fluidItem->setType(cd.getItemTypeByServerId(500));
  occTile->addItemDirect(std::move(fluidItem));

  Rendering::OverlaySpriteCache spriteCache(src);
  const auto noneTexId = static_cast<ImTextureID>(
      static_cast<uintptr_t>(spriteCache.getTextureOrPlaceholder(200).id()));
  const auto bloodTexId = static_cast<ImTextureID>(
      static_cast<uintptr_t>(spriteCache.getTextureOrPlaceholder(202).id()));
  const auto monTexId = static_cast<ImTextureID>(
      static_cast<uintptr_t>(spriteCache.getTextureOrPlaceholder(300).id()));
  const auto npcTexId = static_cast<ImTextureID>(
      static_cast<uintptr_t>(spriteCache.getTextureOrPlaceholder(301).id()));
  require(noneTexId != bloodTexId && monTexId != npcTexId,
          "Precondition: distinct sprites must allocate distinct GL texture IDs");

  // 1) Layer-3 OnTop fluid occluder must render BLOOD sprite (explicit_subtype), not LIQUID_NONE.
  Presentation::PreviewOverlay overlay;
  overlay.setShaderDirectory(shadersDir);
  std::vector<Services::Preview::PreviewTileData> tiles;
  Services::Preview::PreviewTileData prevTile(0, 0, 0);
  prevTile.addItem(100);
  tiles.push_back(std::move(prevTile));

  bool sawBloodTex = false;
  bool sawNoneTex = false;
  TestHarness::runImGuiFrame([&] {
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(512.0f, 512.0f));
    ImGui::Begin("PreviewDrawFluidTest");
    ImDrawList *dl = ImGui::GetWindowDrawList();
    const int cmdStart =
        (dl->CmdBuffer.Size > 0 && dl->CmdBuffer.back().ElemCount == 0u)
            ? dl->CmdBuffer.Size - 1
            : dl->CmdBuffer.Size;
    overlay.render(Presentation::PreviewRenderRequest{
        .drawList = dl,
        .clientData = &cd,
        .spriteManager = nullptr,
        .spriteCache = &spriteCache,
        .tiles = &tiles,
        .anchorWorldPos = {5, 5, 7},
        .cameraPos = glm::vec2(5.0f, 5.0f),
        .viewportPos = glm::vec2(0.0f, 0.0f),
        .viewportSize = glm::vec2(512.0f, 512.0f),
        .zoom = 1.0f,
        .style = Services::Preview::PreviewStyle::Ghost,
        .map = &map,
        .currentFloor = 7,
        .previewRevision = 1u,
        .providerId = 1u,
    });
    for (int i = cmdStart; i < dl->CmdBuffer.Size; ++i) {
      const ImDrawCmd &cmd = dl->CmdBuffer[i];
      if (cmd.UserCallback != nullptr || cmd.ElemCount == 0u) continue;
      const ImTextureID tid = cmd.GetTexID();
      if (tid == bloodTexId) sawBloodTex = true;
      if (tid == noneTexId) sawNoneTex = true;
    }
    ImGui::End();
  });
  require(sawBloodTex && !sawNoneTex,
          "PreviewOverlayDraw Layer-3 OnTop fluid occluder must honor explicit_subtype (LIQUID_BLOOD, not LIQUID_NONE)");

  // 2) Kind-strict creature_is_npc outfit fallback in PreviewOverlayAtlas/Draw.
  Services::SpriteManager spriteMgr(src, true);
  require(spriteMgr.initializeAsync(1), "SpriteManager::initializeAsync failed");

  auto runCreatureFallback = [&](bool isNpc, uint64_t rev, bool &outSawNpc,
                                 bool &outSawMon) {
    std::vector<Services::Preview::PreviewTileData> cTiles;
    Services::Preview::PreviewTileData cPrev(0, 0, 0);
    cPrev.creature_name = "Armenius";
    cPrev.creature_is_npc = isNpc;
    cPrev.creature_direction = 2;
    cTiles.push_back(std::move(cPrev));

    outSawNpc = false;
    outSawMon = false;
    TestHarness::runImGuiFrame([&] {
      ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
      ImGui::SetNextWindowSize(ImVec2(512.0f, 512.0f));
      ImGui::Begin("PreviewDrawCreatureKindTest");
      ImDrawList *dl = ImGui::GetWindowDrawList();
      const int cmdStart =
          (dl->CmdBuffer.Size > 0 && dl->CmdBuffer.back().ElemCount == 0u)
              ? dl->CmdBuffer.Size - 1
              : dl->CmdBuffer.Size;
      overlay.render(Presentation::PreviewRenderRequest{
          .drawList = dl,
          .clientData = &cd,
          .spriteManager = &spriteMgr,
          .spriteCache = &spriteCache,
          .tiles = &cTiles,
          .anchorWorldPos = {15, 15, 7},
          .cameraPos = glm::vec2(15.0f, 15.0f),
          .viewportPos = glm::vec2(0.0f, 0.0f),
          .viewportSize = glm::vec2(512.0f, 512.0f),
          .zoom = 1.0f,
          .style = Services::Preview::PreviewStyle::Ghost,
          .map = &map,
          .currentFloor = 7,
          .previewRevision = rev,
          .providerId = isNpc ? 2u : 3u,
      });
      for (int i = cmdStart; i < dl->CmdBuffer.Size; ++i) {
        const ImDrawCmd &cmd = dl->CmdBuffer[i];
        if (cmd.UserCallback != nullptr || cmd.ElemCount == 0u) continue;
        const ImTextureID tid = cmd.GetTexID();
        if (tid == npcTexId) outSawNpc = true;
        if (tid == monTexId) outSawMon = true;
      }
      ImGui::End();
    });
  };

  bool sawNpcTex = false;
  bool sawMonTex = false;
  runCreatureFallback(true, 2u, sawNpcTex, sawMonTex);
  require(sawNpcTex && !sawMonTex,
          "PreviewOverlay creature fallback (is_npc=true) must use NPC outfit sprite");
  runCreatureFallback(false, 3u, sawNpcTex, sawMonTex);
  require(sawMonTex && !sawNpcTex,
          "PreviewOverlay creature fallback (is_npc=false) must use Monster outfit sprite");
  require(glGetError() == GL_NO_ERROR,
          "GL error in PreviewOverlayDraw Layer-3 fluid & creature_is_npc test");
}

void testPreviewOverlayAtlasLayer3FluidOccluder(
    const std::filesystem::path &shadersDir) {
  TestHarness::ScopedHeadlessImGui imgui(ImVec2(128.0f, 128.0f));

  auto src = std::make_shared<SolidSpriteSource>();
  src->add(100, 90, 90, 90);    // Ground preview sprite
  src->add(200, 10, 10, 10);    // Fluid index 0 (LIQUID_NONE)
  src->add(201, 20, 20, 220);   // Fluid index 1 (LIQUID_WATER)
  src->add(202, 220, 20, 20);   // Fluid index 2 (LIQUID_BLOOD)
  src->add(203, 140, 80, 20);
  src->add(204, 20, 200, 20);
  src->add(205, 220, 220, 20);
  src->add(206, 240, 240, 240);
  src->add(207, 180, 20, 200);

  Services::ClientDataService cd;
  Domain::ItemDefinition groundDef{};
  groundDef.server_id = 100;
  groundDef.client_id = 100;
  groundDef.group = Domain::ItemGroup::Ground;
  groundDef.sprite_ids = {100};

  Domain::ItemDefinition fluidOnTop{};
  fluidOnTop.server_id = 500;
  fluidOnTop.client_id = 500;
  fluidOnTop.group = Domain::ItemGroup::Fluid;
  fluidOnTop.flags = Domain::ItemFlag::OnTop;
  fluidOnTop.pattern_x = 4;
  fluidOnTop.pattern_y = 2;
  fluidOnTop.draw_offset_x = 8;
  fluidOnTop.draw_offset_y = 8;
  fluidOnTop.sprite_ids = {200, 201, 202, 203, 204, 205, 206, 207};
  cd.getMutableItemDefinitionStore().setItems({groundDef, fluidOnTop});

  Services::SpriteManager spriteMgr(src, true);
  require(spriteMgr.initializeAsync(1), "SpriteManager::initializeAsync failed");
  require(spriteMgr.preloadSprite(100) != nullptr &&
              spriteMgr.preloadSprite(200) != nullptr &&
              spriteMgr.preloadSprite(202) != nullptr,
          "Failed to preload fluid occluder sprites into SpriteManager atlas");
  spriteMgr.syncLUTWithAtlas();

  Domain::ChunkedMap map;
  map.createNew(32, 32, 1098);
  auto *occTile = map.getOrCreateTile({6, 6, 7});
  auto fluidItem = std::make_unique<Domain::Item>(500, Domain::LIQUID_BLOOD);
  fluidItem->setType(cd.getItemTypeByServerId(500));
  occTile->addItemDirect(std::move(fluidItem));

  Rendering::OverlaySpriteCache spriteCache(src);
  Presentation::PreviewOverlay overlay;
  overlay.setShaderDirectory(shadersDir);

  std::vector<Services::Preview::PreviewTileData> tiles;
  Services::Preview::PreviewTileData prevTile(0, 0, 0);
  prevTile.addItem(100);
  tiles.push_back(std::move(prevTile));

  // Issue two atlas preview renders in the SAME ImGui frame to simultaneously
  // verify Layer-3 explicit_subtype fluid occlusion on the GPU atlas path and
  // deque-backed ImDrawList callback payload stability across multiple calls.
  TestHarness::runImGuiFrame([&] {
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    overlay.render(Presentation::PreviewRenderRequest{
        .drawList = dl,
        .clientData = &cd,
        .spriteManager = &spriteMgr,
        .spriteCache = &spriteCache,
        .tiles = &tiles,
        .anchorWorldPos = {5, 5, 7},
        .cameraPos = glm::vec2(5.0f, 5.0f),
        .viewportPos = glm::vec2(0.0f, 0.0f),
        .viewportSize = glm::vec2(128.0f, 128.0f),
        .zoom = 1.0f,
        .style = Services::Preview::PreviewStyle::Ghost,
        .map = &map,
        .currentFloor = 7,
        .previewRevision = 10u,
        .providerId = 4u,
    });
    overlay.render(Presentation::PreviewRenderRequest{
        .drawList = dl,
        .clientData = &cd,
        .spriteManager = &spriteMgr,
        .spriteCache = &spriteCache,
        .tiles = &tiles,
        .anchorWorldPos = {5, 5, 7},
        .cameraPos = glm::vec2(7.0f, 5.0f),
        .viewportPos = glm::vec2(0.0f, 0.0f),
        .viewportSize = glm::vec2(128.0f, 128.0f),
        .zoom = 1.0f,
        .style = Services::Preview::PreviewStyle::Ghost,
        .map = &map,
        .currentFloor = 7,
        .previewRevision = 10u,
        .providerId = 4u,
    });
  });

  OffscreenFbo fbo(128, 128);
  fbo.clear(0.0f, 0.0f, 0.0f, 1.0f);
  ImDrawData *dd = ImGui::GetDrawData();
  require(dd != nullptr, "Expected ImDrawData after ImGui::Render()");
  size_t atlasCallbacks = 0;
  for (int i = 0; i < dd->CmdListsCount; ++i) {
    const ImDrawList *cmdList = dd->CmdLists[i];
    for (int j = 0; j < cmdList->CmdBuffer.Size; ++j) {
      const ImDrawCmd &cmd = cmdList->CmdBuffer[j];
      if (cmd.UserCallback != nullptr &&
          cmd.UserCallback != ImDrawCallback_ResetRenderState) {
        cmd.UserCallback(cmdList, &cmd);
        ++atlasCallbacks;
      }
    }
  }
  require(atlasCallbacks >= 2u,
          "Expected >= 2 GPU atlas callbacks for two PreviewOverlay::render calls");
  require(glGetError() == GL_NO_ERROR,
          "GL error after executing PreviewOverlayAtlasRenderer callbacks");

  const auto px = fbo.readRgba();
  auto sampleTop = [&](int x, int y_top) {
    const int y_gl = 127 - y_top;
    const size_t idx = (static_cast<size_t>(y_gl) * 128u + x) * 4u;
    return std::array<uint8_t, 4>{px[idx], px[idx + 1], px[idx + 2], px[idx + 3]};
  };
  // Call 1 places tile (5,5) at [64..96, 64..96]; SE fluid occluder overlaps [88..96, 88..96].
  const auto occ1 = sampleTop(92, 92);
  require(occ1[0] > 180u && occ1[1] < 50u && occ1[2] < 50u,
          "Atlas Layer-3 OnTop fluid occluder must render LIQUID_BLOOD (red), got " +
              std::to_string(occ1[0]) + "," + std::to_string(occ1[1]) + "," +
              std::to_string(occ1[2]));
  // Call 2 shifts camera +2 tiles right -> tile (5,5) at [0..32, 64..96], occluder at [24..32, 88..96].
  const auto occ2 = sampleTop(28, 92);
  require(occ2[0] > 180u && occ2[1] < 50u && occ2[2] < 50u,
          "Second PreviewOverlay::render in same ImGui frame must keep intact callback payload");
}

} // namespace

int main() {
  try {
    GlGuard guard;
    const auto shadersDir =
        std::filesystem::path(SILHOUETTE_GL_SOURCE_DIR) / "shaders";
    MapEditor::Rendering::ShaderLoader::setShaderDirectory(shadersDir);
    testSilhouetteOverlayRendererWithSampler(shadersDir);
    testOverlayAtlasBatchAndTerrainSelectionParity(shadersDir);
    testPreviewOverlayDrawLayer3FluidAndKindStrictCreature(shadersDir);
    testPreviewOverlayAtlasLayer3FluidOccluder(shadersDir);
    std::cout << "SilhouetteOverlayGlTests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "SilhouetteOverlayGlTests FAILED: " << ex.what() << "\n";
    return 1;
  }
}
