#include <glad/glad.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ItemType.h"
#include "Domain/MinimapColorTable.h"
#include "IO/ISpriteSource.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Map/TileRenderer.h"
#include "Rendering/Minimap/ChunkedMapMinimapSource.h"
#include "Rendering/Minimap/MinimapRenderer.h"
#include "Rendering/Passes/TeleportPreviewRenderer.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/ChunkRenderingStrategy.h"
#include "Services/ViewSettings.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace MapEditor;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

struct GlContextGuard {
  GLFWwindow *window = nullptr;
  explicit GlContextGuard(int major = 3, int minor = 3) {
    if (!glfwInit()) {
      throw std::runtime_error("glfwInit failed");
    }
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, major);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, minor);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    window = glfwCreateWindow(64, 64, "MinimapGlTests", nullptr, nullptr);
    if (!window) {
      glfwTerminate();
      throw std::runtime_error("glfwCreateWindow failed");
    }
    glfwMakeContextCurrent(window);
    if (!gladLoadGLLoader(reinterpret_cast<GLADloadproc>(glfwGetProcAddress))) {
      glfwDestroyWindow(window);
      glfwTerminate();
      throw std::runtime_error("gladLoadGLLoader failed");
    }
  }
  ~GlContextGuard() {
    if (window) {
      glfwDestroyWindow(window);
    }
    glfwTerminate();
  }
};

struct DummySpriteSource final : IO::ISpriteSource {
  uint32_t getSpriteCount() const override { return 1; }
  uint32_t getSignature() const override { return 1; }
  bool isTransparent() const override { return false; }
  std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t) const override {
    return {32, 32};
  }
  std::optional<IO::DecodedSprite> loadDecodedSprite(uint32_t) override {
    return std::nullopt;
  }
};

struct OffscreenFbo {
  GLuint fbo = 0;
  GLuint tex = 0;
  int w = 0, h = 0;
  OffscreenFbo(int width, int height) : w(width), h(height) {
    glGenFramebuffers(1, &fbo);
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                 nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                           tex, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
  }
  ~OffscreenFbo() {
    glDeleteTextures(1, &tex);
    glDeleteFramebuffers(1, &fbo);
  }
  std::vector<uint8_t> readPixels() const {
    std::vector<uint8_t> out(static_cast<size_t>(w) * h * 4u);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, out.data());
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return out;
  }
};

void checkPixelRgb(const std::vector<uint8_t> &rgba, int w, int x, int y,
                   uint8_t er, uint8_t eg, uint8_t eb, int tol,
                   const std::string &label) {
  const size_t idx = (static_cast<size_t>(y) * w + x) * 4u;
  const int dr = std::abs(static_cast<int>(rgba[idx + 0]) - er);
  const int dg = std::abs(static_cast<int>(rgba[idx + 1]) - eg);
  const int db = std::abs(static_cast<int>(rgba[idx + 2]) - eb);
  require(dr <= tol && dg <= tol && db <= tol,
          label + " got=(" + std::to_string(rgba[idx + 0]) + "," +
              std::to_string(rgba[idx + 1]) + "," +
              std::to_string(rgba[idx + 2]) + ") expected=(" +
              std::to_string(er) + "," + std::to_string(eg) + "," +
              std::to_string(eb) + ")");
}

void testMinimapRendererAndParity() {
  const auto shadersDir =
      std::filesystem::path(MINIMAP_GL_SOURCE_DIR) / "shaders";

  Domain::ItemType c_red, c_green, c_blue;
  c_red.server_id = 100;
  c_red.group = Domain::ItemGroup::Ground;
  c_red.minimap_color = 180; // bright red cube index
  c_green.server_id = 101;
  c_green.group = Domain::ItemGroup::Ground;
  c_green.minimap_color = 30; // bright green cube index
  c_blue.server_id = 102;
  c_blue.group = Domain::ItemGroup::Ground;
  c_blue.minimap_color = 5; // bright blue cube index

  Domain::ChunkedMap map;
  map.getOrCreateTile(10, 10, 7)->emplaceGround(100, &c_red);
  map.getOrCreateTile(20, 20, 7)->emplaceGround(101, &c_green);
  map.getOrCreateTile(12, 12, 6)->emplaceGround(102, &c_blue);
  map.getOrCreateTile(14, 14, 7)->emplaceGround(101, &c_green);

  // Chunk far away for overview LOD test
  for (int dy = 0; dy < 16; ++dy) {
    for (int dx = 0; dx < 16; ++dx) {
      map.getOrCreateTile(32000 + dx, 32000 + dy, 7)->emplaceGround(100, &c_red);
    }
  }

  {
    GlContextGuard gl(3, 3);
    Rendering::ChunkedMapMinimapSource src(&map, nullptr);
    Rendering::MinimapRenderer renderer;
    renderer.setShaderDirectory(shadersDir);
    renderer.setDataSource(&src);
    renderer.setFloor(7);
    renderer.setShowAllFloors(false);
    renderer.setZoomStep(8); // 1:1
    renderer.setViewCenter(16.0, 16.0);
    renderer.update(64, 64);

    std::vector<uint8_t> rgba;
    int w = 0, h = 0;
    require(renderer.captureCleanRgba(rgba, w, h) && w == 64 && h == 64,
            "captureCleanRgba failed");

    uint8_t rr = 0, rg = 0, rb = 0, gr = 0, gg = 0, gb = 0, br = 0, bg = 0,
            bb = 0;
    Domain::MinimapColorTable::getRGB(180, rr, rg, rb);
    Domain::MinimapColorTable::getRGB(30, gr, gg, gb);
    Domain::MinimapColorTable::getRGB(5, br, bg, bb);

    // 1. Verify top-down orientation (NW (10,10) -> (26,26), SE (20,20) -> (36,36))
    checkPixelRgb(rgba, w, 26, 26, rr, rg, rb, 1, "NW tile orientation/color");
    checkPixelRgb(rgba, w, 36, 36, gr, gg, gb, 1, "SE tile orientation/color");

    // 2. Verify incremental chunk version update without full rebuild
    map.getOrCreateTile(10, 10, 7)->emplaceGround(102, &c_blue, 1, true);
    require(renderer.captureCleanRgba(rgba, w, h), "capture after edit failed");
    checkPixelRgb(rgba, w, 26, 26, br, bg, bb, 1, "Dirty chunk update color");

    // 3. Verify multi-floor shading (floor 6 viewing floor 7 dimmed by 0.45 black)
    // and strict opaque alpha=255 so light-theme ImGui background never bleeds through.
    renderer.setFloor(6);
    renderer.setShowAllFloors(true);
    require(renderer.captureCleanRgba(rgba, w, h), "multi-floor capture failed");
    checkPixelRgb(rgba, w, 28, 28, br, bg, bb, 1,
                  "Floor 6 top tile full bright");
    checkPixelRgb(rgba, w, 30, 30,
                  static_cast<uint8_t>(std::lround(gr * 0.55f)),
                  static_cast<uint8_t>(std::lround(gg * 0.55f)),
                  static_cast<uint8_t>(std::lround(gb * 0.55f)), 2,
                  "Floor 7 under floor 6 dimmed");
    checkPixelRgb(rgba, w, 0, 0, 0, 0, 0, 0, "Void background pure black");
    require(rgba[(static_cast<size_t>(30) * w + 30) * 4u + 3u] == 255,
            "Shaded tile FBO alpha must remain 255");
    require(rgba[3u] == 255, "Void background FBO alpha must remain 255");

    // 4. Verify coarse Overview LOD at zoom step 0 (1:16)
    renderer.setFloor(7);
    renderer.setShowAllFloors(false);
    renderer.setZoomStep(0);
    renderer.setViewCenter(32000.0, 32000.0);
    require(renderer.captureCleanRgba(rgba, w, h), "overview capture failed");
    require(renderer.getCachedOverviewPageCount() >= 1,
            "Expected overview LOD page cached");
    checkPixelRgb(rgba, w, 32, 32, rr, rg, rb, 1, "Overview LOD chunk color");

    // 4b. Verify MinimapRenderer::renderViewTo reuses caches with ZERO camera/state mutation
    const double saved_cx = renderer.getCenterX();
    const double saved_cy = renderer.getCenterY();
    const int16_t saved_floor = renderer.getFloor();
    const int saved_zoom = renderer.getZoomStep();
    const bool saved_all = renderer.isShowAllFloors();
    const uint32_t saved_tex = renderer.getTextureId();

    Rendering::RenderTarget tp_target;
    Rendering::ChunkedMapMinimapSource tp_src(&map, nullptr);
    require(renderer.renderViewTo(
                tp_target, 480, 352,
                Rendering::MinimapRenderer::RenderViewParams{
                    .data_source = &tp_src,
                    .center_x = 20.5,
                    .center_y = 20.5,
                    .floor = 7,
                    .zoom_step = 12, // 4 px/tile
                    .show_all_floors = false,
                    .floor_visibility_mode =
                        Core::FloorVisibilityMode::ClientVisible,
                    .allow_dirty_refresh = true,
                }) &&
                tp_target.isValid() && tp_target.getTextureId() != saved_tex,
            "renderViewTo must render into external RenderTarget");
    require(renderer.getCenterX() == saved_cx &&
                renderer.getCenterY() == saved_cy &&
                renderer.getFloor() == saved_floor &&
                renderer.getZoomStep() == saved_zoom &&
                renderer.isShowAllFloors() == saved_all &&
                renderer.getTextureId() == saved_tex,
            "renderViewTo must NOT mutate MinimapRenderer camera, zoom, floor, or target");

    std::vector<uint8_t> tp_rgba(480u * 352u * 4u);
    glBindTexture(GL_TEXTURE_2D, tp_target.getTextureId());
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, tp_rgba.data());
    glBindTexture(GL_TEXTURE_2D, 0);
    // Center tile (20,20,7) is green (index 30) and sits at exact screen center (240, 176)
    checkPixelRgb(tp_rgba, 480, 240, 176, gr, gg, gb, 1,
                  "renderViewTo center tile (20.5, 20.5) exact alignment");

    renderer.releaseGpuResources();
  }
  std::cout << "[PASS] GL 3.3 MinimapRenderer orientation, dirty sync, shade, overview LOD & renderViewTo\n";

  // 5. Shift+E (show_as_minimap) bit-exact renderCached vs renderDynamic parity (GL 4.5 matching SpriteBatch/MDI)
  GlContextGuard gl_parity(4, 5);
  auto dummy_src = std::make_shared<DummySpriteSource>();
  Services::SpriteManager sprite_mgr(dummy_src, false);
  require(sprite_mgr.initializeAsync(1),
          "SpriteManager::initializeAsync failed");
  sprite_mgr.syncLUTWithAtlas();

  Rendering::SpriteBatch batch(shadersDir);
  require(batch.initialize(), "SpriteBatch::initialize failed");

  Services::ViewSettings settings;
  settings.show_as_minimap = true;
  settings.show_all_floors = false;

  Rendering::TileRenderer tile_renderer(batch, sprite_mgr, nullptr, &settings);
  Rendering::ChunkRenderingStrategy strategy(tile_renderer, batch, sprite_mgr);
  Rendering::RenderState state(nullptr, shadersDir);
  Rendering::AnimationTicks ticks{};

  const Domain::Chunk *chunk = map.getChunk(0, 0, 7);
  require(chunk != nullptr, "Missing chunk for show_as_minimap parity test");
  const uint64_t view_key =
      Rendering::ChunkRenderingStrategy::computeViewKey(settings, false);
  require((view_key & (1ULL << 12)) != 0,
          "show_as_minimap bit 12 missing from computeViewKey");

  constexpr int FW = 768, FH = 768;
  OffscreenFbo fbo_cached(FW, FH);
  OffscreenFbo fbo_dynamic(FW, FH);
  const glm::mat4 mvp = glm::ortho(0.0f, static_cast<float>(FW),
                                   static_cast<float>(FH), 0.0f, -1.0f, 1.0f);
  std::vector<uint32_t> missing;
  int rendered = 0;

  glBindFramebuffer(GL_FRAMEBUFFER, fbo_cached.fbo);
  glViewport(0, 0, FW, FH);
  glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT);
  batch.beginTileBatch(mvp, sprite_mgr.getAtlasManager(),
                       sprite_mgr.getSpriteLUT());
  Rendering::ChunkRenderingStrategy::Context ctx_c(
      state, ticks, missing, rendered, 7, 0.0f, *chunk, view_key, false);
  strategy.renderCached(*chunk, ctx_c);
  batch.endTileBatch();
  glFinish();

  glBindFramebuffer(GL_FRAMEBUFFER, fbo_dynamic.fbo);
  glViewport(0, 0, FW, FH);
  glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT);
  batch.begin(mvp);
  Rendering::ChunkRenderingStrategy::Context ctx_d(
      state, ticks, missing, rendered, 7, 0.0f, *chunk, view_key, false);
  strategy.renderDynamic(*chunk, ctx_d);
  batch.end(sprite_mgr.getAtlasManager());
  glFinish();

  const auto px_c = fbo_cached.readPixels();
  const auto px_d = fbo_dynamic.readPixels();
  size_t non_black = 0;
  size_t diffs = 0;
  for (size_t i = 0; i < px_c.size(); i += 4) {
    if (px_c[i] != 0 || px_c[i + 1] != 0 || px_c[i + 2] != 0) {
      ++non_black;
    }
    if (px_c[i] != px_d[i] || px_c[i + 1] != px_d[i + 1] ||
        px_c[i + 2] != px_d[i + 2] || px_c[i + 3] != px_d[i + 3]) {
      ++diffs;
    }
  }
  require(non_black > 500, "show_as_minimap rendered empty image");
  require(diffs == 0,
          "show_as_minimap cached vs dynamic parity failed, diffs=" +
              std::to_string(diffs));
  std::cout << "[PASS] show_as_minimap cached vs dynamic bit-exact parity\n";

  // 6. TeleportPreviewRenderer::renderMinimapPreview caching + zoom step invalidation
  {
    Rendering::MinimapRenderer mm_renderer;
    mm_renderer.setShaderDirectory(shadersDir);
    Rendering::TeleportPreviewRenderer tp_renderer(batch, sprite_mgr, nullptr);
    const auto t1 = tp_renderer.renderMinimapPreview(
        7u, map, nullptr, mm_renderer, {20, 20, 7}, 12, false,
        Core::FloorVisibilityMode::ClientVisible, 480, 352);
    require(t1.isValid() && t1.width_px == 480 && t1.height_px == 352 &&
                t1.uv0_x == 0.0f && t1.uv0_y == 0.0f &&
                t1.uv1_x == 1.0f && t1.uv1_y == 1.0f &&
                tp_renderer.getMinimapRenderCount() == 1u,
            "TeleportPreviewRenderer::renderMinimapPreview initial render failed");
    const auto t2 = tp_renderer.renderMinimapPreview(
        7u, map, nullptr, mm_renderer, {20, 20, 7}, 12, false,
        Core::FloorVisibilityMode::ClientVisible, 480, 352);
    require(t2.texture_id == t1.texture_id &&
                tp_renderer.getMinimapRenderCount() == 1u,
            "TeleportPreviewRenderer::renderMinimapPreview must hit cache on identical key");
    (void)tp_renderer.renderMinimapPreview(
        7u, map, nullptr, mm_renderer, {20, 20, 7}, 14, false,
        Core::FloorVisibilityMode::ClientVisible, 480, 352);
    require(tp_renderer.getMinimapRenderCount() == 2u,
            "TeleportPreviewRenderer::renderMinimapPreview must re-render on zoom change");
    tp_renderer.releaseGpuResources();
    mm_renderer.releaseGpuResources();
  }
  std::cout << "[PASS] TeleportPreviewRenderer Minimap FBO caching & zoom invalidation\n";
}

} // namespace

int main() {
  try {
    testMinimapRendererAndParity();
    std::cout << "All MinimapGlTests passed.\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "[FAIL] " << e.what() << "\n";
    return 1;
  }
}
