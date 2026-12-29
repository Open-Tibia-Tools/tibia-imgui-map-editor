#include "Tests/SdlGlTestGuard.h"

#include "Core/Config.h"
#include "Core/FloorVisibilityMode.h"
#include "Domain/ChunkedMap.h"
#include "Domain/GamePreviewState.h"
#include "Domain/ItemType.h"
#include "Domain/MinimapColorTable.h"
#include "IO/ISpriteSource.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Core/RenderTarget.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Minimap/ChunkedMapMinimapSource.h"
#include "Rendering/Minimap/MinimapRenderer.h"
#include "Rendering/Passes/IngamePreviewRenderer.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/StoragePaths.h"
#include "Services/ViewSettings.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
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
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

constexpr std::array<float, 4> kTestScales = {1.0f, 1.25f, 1.5f, 2.0f};

int expectedPhys(int logical, float scale) {
  return std::max(
      1, static_cast<int>(std::lround(static_cast<double>(logical) * scale)));
}

std::pair<int, int> queryTextureSize(GLuint tex_id) {
  require(tex_id != 0, "Expected non-zero OpenGL texture handle");
  GLint w = 0;
  GLint h = 0;
  glBindTexture(GL_TEXTURE_2D, tex_id);
  glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
  glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
  glBindTexture(GL_TEXTURE_2D, 0);
  return {w, h};
}

std::vector<uint8_t> readTextureTopDown(GLuint tex_id, int w, int h) {
  std::vector<uint8_t> raw(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
  GLuint fbo = 0;
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                         GL_TEXTURE_2D, tex_id, 0);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, raw.data());
  glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
  glDeleteFramebuffers(1, &fbo);

  std::vector<uint8_t> out(raw.size());
  const size_t row_bytes = static_cast<size_t>(w) * 4u;
  for (int y = 0; y < h; ++y) {
    std::copy_n(raw.data() + static_cast<size_t>(h - 1 - y) * row_bytes,
                row_bytes, out.data() + static_cast<size_t>(y) * row_bytes);
  }
  return out;
}

std::array<uint8_t, 3> sampleRgb(const std::vector<uint8_t> &rgba, int w, int h,
                                 int x, int y) {
  const int cx = std::clamp(x, 0, w - 1);
  const int cy = std::clamp(y, 0, h - 1);
  const size_t idx = (static_cast<size_t>(cy) * w + cx) * 4u;
  return {rgba[idx + 0], rgba[idx + 1], rgba[idx + 2]};
}

bool nearColor(const std::array<uint8_t, 3> &px, uint8_t r, uint8_t g,
               uint8_t b, int tol = 4) {
  return std::abs(int(px[0]) - int(r)) <= tol &&
         std::abs(int(px[1]) - int(g)) <= tol &&
         std::abs(int(px[2]) - int(b)) <= tol;
}

class SyntheticSpriteSource final : public IO::ISpriteSource {
public:
  struct Entry {
    uint8_t r = 0, g = 0, b = 0, a = 255;
  };
  void add(uint32_t id, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    entries_[id] = Entry{r, g, b, a};
    max_id_ = std::max(max_id_, id);
  }
  uint32_t getSpriteCount() const override { return max_id_; }
  uint32_t getSignature() const override { return 0x48494450u; }
  bool isTransparent() const override { return true; }
  std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t) const override {
    return {32, 32};
  }
  std::optional<IO::DecodedSprite> loadDecodedSprite(uint32_t id) override {
    auto it = entries_.find(id);
    if (it == entries_.end()) {
      return std::nullopt;
    }
    IO::DecodedSprite s;
    s.width = 32;
    s.height = 32;
    s.rgba_data.resize(32u * 32u * 4u);
    for (size_t i = 0; i < 32u * 32u; ++i) {
      s.rgba_data[i * 4 + 0] = it->second.r;
      s.rgba_data[i * 4 + 1] = it->second.g;
      s.rgba_data[i * 4 + 2] = it->second.b;
      s.rgba_data[i * 4 + 3] = it->second.a;
    }
    return s;
  }

private:
  std::unordered_map<uint32_t, Entry> entries_;
  uint32_t max_id_ = 0;
};

void testRenderTargetHidpi() {
  Rendering::RenderTarget target;
  require(!target.resize(0, 100, 100.0f, 100.0f),
          "RenderTarget::resize must reject zero physical width");
  require(!target.resize(100, 100, 0.0f, 100.0f),
          "RenderTarget::resize must reject zero logical width");

  constexpr int kLogW = 400;
  constexpr int kLogH = 300;
  const glm::mat4 expected_proj =
      glm::ortho(0.0f, static_cast<float>(kLogW), static_cast<float>(kLogH),
                 0.0f, -1.0f, 1.0f);

  require(target.resize(kLogW, kLogH), "2-arg RenderTarget::resize failed");
  require(target.getWidth() == kLogW && target.getHeight() == kLogH,
          "2-arg RenderTarget physical size mismatch");
  require(target.getLogicalWidth() == static_cast<float>(kLogW) &&
              target.getLogicalHeight() == static_cast<float>(kLogH),
          "2-arg RenderTarget logical size mismatch");

  for (float scale : kTestScales) {
    const int phys_w = expectedPhys(kLogW, scale);
    const int phys_h = expectedPhys(kLogH, scale);
    require(target.resize(phys_w, phys_h, static_cast<float>(kLogW),
                          static_cast<float>(kLogH)),
            "4-arg RenderTarget::resize failed");
    require(target.isValid(), "RenderTarget should be valid");
    require(target.getWidth() == phys_w && target.getHeight() == phys_h,
            "RenderTarget physical dims mismatch");
    require(target.getLogicalWidth() == static_cast<float>(kLogW) &&
                target.getLogicalHeight() == static_cast<float>(kLogH),
            "RenderTarget logical dims mismatch");

    const auto [tex_w, tex_h] = queryTextureSize(target.getTextureId());
    require(tex_w == phys_w && tex_h == phys_h,
            "RenderTarget GPU texture size mismatch");

    target.bind();
    std::array<GLint, 4> vp = {0, 0, 0, 0};
    glGetIntegerv(GL_VIEWPORT, vp.data());
    target.unbind();
    require(vp[2] == phys_w && vp[3] == phys_h,
            "RenderTarget::bind must set glViewport to physical pixels");

    const glm::mat4 &proj = target.getProjection();
    for (int c = 0; c < 4; ++c) {
      for (int r = 0; r < 4; ++r) {
        require(std::abs(proj[c][r] - expected_proj[c][r]) < 1e-5f,
                "RenderTarget logical orthographic projection must remain invariant across HiDPI scales");
      }
    }
  }

  // Changing only logical dimensions with same physical dims must still update projection.
  const int p_w = target.getWidth();
  const int p_h = target.getHeight();
  require(target.resize(p_w, p_h, 200.0f, 150.0f),
          "RenderTarget logical-only resize failed");
  const glm::vec4 ndc_corner =
      target.getProjection() * glm::vec4(200.0f, 150.0f, 0.0f, 1.0f);
  require(std::abs(ndc_corner.x - 1.0f) < 1e-5f &&
              std::abs(ndc_corner.y + 1.0f) < 1e-5f,
          "Logical-only RenderTarget resize must update projection");

  require(glGetError() == GL_NO_ERROR, "GL error in testRenderTargetHidpi");
  std::cout << "[PASS] RenderTarget HiDPI resize (1.0x/1.25x/1.5x/2.0x)\n";
}

void testMapRendererHidpi(const std::filesystem::path &shader_dir) {
  auto src = std::make_shared<SyntheticSpriteSource>();
  src->add(10, 40, 140, 220); // blue ground
  src->add(11, 230, 50, 50);  // red tile at (10,10)
  src->add(12, 40, 220, 70);  // green tile at (12,10)

  Services::SpriteManager sm(src, true);
  require(sm.initializeAsync(1), "SpriteManager::initializeAsync failed");
  for (uint32_t id : {10u, 11u, 12u}) {
    require(sm.preloadSprite(id) != nullptr, "preloadSprite failed");
  }
  sm.syncLUTWithAtlas();

  Domain::ItemType blue_g, red_g, green_g;
  blue_g.server_id = 100; blue_g.client_id = 100; blue_g.group = Domain::ItemGroup::Ground; blue_g.sprite_ids = {10};
  red_g.server_id = 101; red_g.client_id = 101; red_g.group = Domain::ItemGroup::Ground; red_g.sprite_ids = {11};
  green_g.server_id = 102; green_g.client_id = 102; green_g.group = Domain::ItemGroup::Ground; green_g.sprite_ids = {12};

  Domain::ChunkedMap map;
  for (int y = 5; y <= 15; ++y) {
    for (int x = 5; x <= 15; ++x) {
      map.getOrCreateTile(x, y, 7)->emplaceGround(100, &blue_g);
    }
  }
  map.getTile(10, 10, 7)->emplaceGround(101, &red_g, 1, true);
  map.getTile(12, 10, 7)->emplaceGround(102, &green_g, 1, true);

  Rendering::MapRenderer renderer(nullptr, &sm);
  renderer.setShaderDirectory(shader_dir);
  require(renderer.initialize(), "MapRenderer::initialize failed");

  Services::ViewSettings vs;
  vs.show_all_floors = false;
  vs.show_shade = false;
  vs.show_spawns = false;
  vs.show_creatures = false;
  vs.show_tooltips = false;
  vs.show_wall_outline = false;
  vs.map_lighting_enabled = false;
  vs.zoom = 1.0f;
  vs.current_floor = 7;
  renderer.setViewSettings(&vs);
  renderer.setCameraPosition(10.5f, 10.5f);
  renderer.setZoom(1.0f);
  renderer.setFloor(7);

  Rendering::RenderState state(nullptr, shader_dir);
  Rendering::AnimationTicks ticks{};

  constexpr int kLogW = 320;
  constexpr int kLogH = 240;

  for (float scale : kTestScales) {
    renderer.setFramebufferScale(scale, scale);
    renderer.render(map, state, kLogW, kLogH, ticks);
    glFinish();

    require(renderer.getCamera().getViewportWidth() == kLogW &&
                renderer.getCamera().getViewportHeight() == kLogH,
            "MapRenderer logical ViewCamera size must stay unchanged");

    const int phys_w = expectedPhys(kLogW, scale);
    const int phys_h = expectedPhys(kLogH, scale);
    const auto [tex_w, tex_h] = queryTextureSize(renderer.getTextureId());
    require(tex_w == phys_w && tex_h == phys_h,
            "MapRenderer FBO texture size mismatch at scale " +
                std::to_string(scale));

    const auto rgba = readTextureTopDown(renderer.getTextureId(), phys_w, phys_h);
    const int cx_px = static_cast<int>(std::lround(160.0 * scale));
    const int cy_px = static_cast<int>(std::lround(120.0 * scale));
    const int east_px = static_cast<int>(std::lround((160.0 + 64.0) * scale));
    const auto center_c = sampleRgb(rgba, phys_w, phys_h, cx_px, cy_px);
    const auto east_c = sampleRgb(rgba, phys_w, phys_h, east_px, cy_px);
    require(nearColor(center_c, 230, 50, 50),
            "MapRenderer center red tile shifted/misaligned at scale " +
                std::to_string(scale));
    require(nearColor(east_c, 40, 220, 70),
            "MapRenderer +2 tile green tile shifted/misaligned at scale " +
                std::to_string(scale));
  }

  glUseProgram(0);
  require(glGetError() == GL_NO_ERROR, "GL error in testMapRendererHidpi");
  std::cout << "[PASS] MapRenderer HiDPI FBO sizing & logical camera parity (1.0x/1.25x/1.5x/2.0x)\n";
}

void testMinimapRendererHidpi(const std::filesystem::path &shader_dir) {
  Domain::ItemType red_g, green_g;
  red_g.server_id = 100; red_g.group = Domain::ItemGroup::Ground; red_g.minimap_color = 180;
  green_g.server_id = 101; green_g.group = Domain::ItemGroup::Ground; green_g.minimap_color = 30;

  Domain::ChunkedMap map;
  map.getOrCreateTile(10, 10, 7)->emplaceGround(100, &red_g);
  map.getOrCreateTile(20, 10, 7)->emplaceGround(101, &green_g);

  uint8_t rr = 0, rg = 0, rb = 0, gr = 0, gg = 0, gb = 0;
  Domain::MinimapColorTable::getRGB(180, rr, rg, rb);
  Domain::MinimapColorTable::getRGB(30, gr, gg, gb);

  Rendering::ChunkedMapMinimapSource src(&map, nullptr);
  Rendering::MinimapRenderer mm;
  mm.setShaderDirectory(shader_dir);
  mm.setDataSource(&src);
  mm.setFloor(7);
  mm.setShowAllFloors(false);
  mm.setZoomStep(8); // 1.0 tile/pixel
  mm.setViewCenter(10.0, 10.0);

  constexpr int kLogW = 200;
  constexpr int kLogH = 150;

  auto checkGl = [](const char *step) {
    if (const GLenum err = glGetError(); err != GL_NO_ERROR) {
      throw std::runtime_error(std::string("GL error at ") + step + ": " +
                               std::to_string(err));
    }
  };

  for (float scale : kTestScales) {
    checkGl("loop start");
    const int phys_w = expectedPhys(kLogW, scale);
    const int phys_h = expectedPhys(kLogH, scale);

    mm.setFramebufferScale(scale, scale);
    mm.update(kLogW, kLogH);
    checkGl("mm.update");

    const auto [tex_w, tex_h] = queryTextureSize(mm.getTextureId());
    checkGl("queryTextureSize(mm)");
    require(tex_w == phys_w && tex_h == phys_h,
            "MinimapRenderer::update FBO size mismatch at scale " +
                std::to_string(scale));

    // Logical screenToWorld & worldToScreen must remain independent of fb_scale.
    int32_t wx = 0, wy = 0;
    mm.screenToWorld(100.0, 75.0, wx, wy);
    require(wx == 10 && wy == 10,
            "MinimapRenderer::screenToWorld center must stay in logical coords");
    float sx = 0.0f, sy = 0.0f;
    mm.worldToScreen(20.5, 10.5, sx, sy);
    require(std::abs(sx - 110.5f) < 0.01f && std::abs(sy - 75.5f) < 0.01f,
            "MinimapRenderer::worldToScreen must stay in logical coords");

    std::vector<uint8_t> rgba;
    int cap_w = 0, cap_h = 0;
    require(mm.captureCleanRgba(rgba, cap_w, cap_h),
            "MinimapRenderer::captureCleanRgba failed");
    checkGl("mm.captureCleanRgba");
    require(cap_w == phys_w && cap_h == phys_h,
            "MinimapRenderer::captureCleanRgba dimensions must match physical FBO");

    const auto center_c = sampleRgb(
        rgba, phys_w, phys_h,
        static_cast<int>(std::floor(100.5 * scale)),
        static_cast<int>(std::floor(75.5 * scale)));
    const auto east_c = sampleRgb(
        rgba, phys_w, phys_h,
        static_cast<int>(std::floor(110.5 * scale)),
        static_cast<int>(std::floor(75.5 * scale)));
    require(nearColor(center_c, rr, rg, rb, 2),
            "MinimapRenderer::update center color mismatch at scale " +
                std::to_string(scale));
    require(nearColor(east_c, gr, gg, gb, 2),
            "MinimapRenderer::update east color mismatch at scale " +
                std::to_string(scale));

    Rendering::RenderTarget ext_target;
    require(mm.renderViewTo(
                ext_target, kLogW, kLogH,
                Rendering::MinimapRenderer::RenderViewParams{
                    .data_source = &src,
                    .center_x = 10.0,
                    .center_y = 10.0,
                    .floor = 7,
                    .zoom_step = 8,
                    .show_all_floors = false,
                    .floor_visibility_mode =
                        Core::FloorVisibilityMode::ClientVisible,
                    .allow_dirty_refresh = true,
                }),
            "MinimapRenderer::renderViewTo failed");
    checkGl("mm.renderViewTo");
    require(ext_target.getWidth() == phys_w && ext_target.getHeight() == phys_h,
            "MinimapRenderer::renderViewTo RenderTarget physical dims mismatch");
    const auto [ext_tw, ext_th] = queryTextureSize(ext_target.getTextureId());
    checkGl("queryTextureSize(ext_target)");
    require(ext_tw == phys_w && ext_th == phys_h,
            "MinimapRenderer::renderViewTo GPU texture size mismatch");
  }

  mm.releaseGpuResources();
  checkGl("mm.releaseGpuResources");
  std::cout << "[PASS] MinimapRenderer HiDPI update + renderViewTo + logical coords (1.0x/1.25x/1.5x/2.0x)\n";
}

void testIngamePreviewRendererHidpi(const std::filesystem::path &shader_dir) {
  auto src = std::make_shared<SyntheticSpriteSource>();
  src->add(10, 190, 190, 190); // gray ground
  src->add(11, 235, 40, 40);   // red center
  src->add(12, 40, 210, 60);   // green east tile

  Services::SpriteManager sm(src, true);
  require(sm.initializeAsync(1), "SpriteManager::initializeAsync failed");
  for (uint32_t id : {10u, 11u, 12u}) {
    require(sm.preloadSprite(id) != nullptr, "preloadSprite failed");
  }
  sm.syncLUTWithAtlas();

  Domain::ItemType gray_g, red_g, green_g;
  gray_g.server_id = 100; gray_g.client_id = 100; gray_g.group = Domain::ItemGroup::Ground; gray_g.flags = Domain::ItemFlag::FullTile; gray_g.sprite_ids = {10};
  red_g.server_id = 101; red_g.client_id = 101; red_g.group = Domain::ItemGroup::Ground; red_g.flags = Domain::ItemFlag::FullTile; red_g.sprite_ids = {11};
  green_g.server_id = 102; green_g.client_id = 102; green_g.group = Domain::ItemGroup::Ground; green_g.flags = Domain::ItemFlag::FullTile; green_g.sprite_ids = {12};

  Domain::ChunkedMap map;
  for (int y = 90; y <= 112; ++y) {
    for (int x = 90; x <= 112; ++x) {
      map.getOrCreateTile(x, y, 7)->emplaceGround(100, &gray_g);
    }
  }
  map.getTile(100, 100, 7)->emplaceGround(101, &red_g, 1, true);
  map.getTile(101, 100, 7)->emplaceGround(102, &green_g, 1, true);

  Rendering::SpriteBatch batch(shader_dir);
  require(batch.initialize(), "SpriteBatch::initialize failed");
  Rendering::IngamePreviewRenderer preview(batch, sm, nullptr);

  Domain::GamePreviewState state;
  state.viewport = {15, 11};
  state.floor_fade = {0, 50};
  state.lighting_enabled = false;
  state.locked_pos = {100, 100, 7};
  const Services::ViewSettings clean_vs =
      Rendering::IngamePreviewRenderer::makeCleanPreviewSettings();
  const Rendering::AnimationTicks ticks{};

  constexpr int kWidgetW = 480;
  constexpr int kWidgetH = 352;

  for (float scale : kTestScales) {
    const int phys_w = expectedPhys(kWidgetW, scale);
    const int phys_h = expectedPhys(kWidgetH, scale);
    const auto crop = preview.renderGamePreviewToOwnedTarget(
        map, state, clean_vs, kWidgetW, kWidgetH, ticks, false, std::nullopt,
        scale, scale);

    require(crop.uv0_x == 0.0f && crop.uv0_y == 1.0f &&
                crop.uv1_x == 1.0f && crop.uv1_y == 0.0f,
            "IngamePreviewRenderer owned-target UVs must stay full-rect");
    require(preview.getOwnedFramebufferWidth() == phys_w &&
                preview.getOwnedFramebufferHeight() == phys_h,
            "IngamePreviewRenderer owned FBO dimensions mismatch at scale " +
                std::to_string(scale));
    const auto [tex_w, tex_h] = queryTextureSize(preview.getOwnedTextureId());
    require(tex_w == phys_w && tex_h == phys_h,
            "IngamePreviewRenderer owned GPU texture dimensions mismatch");

    const auto rgba =
        readTextureTopDown(preview.getOwnedTextureId(), phys_w, phys_h);
    const auto center_c = sampleRgb(
        rgba, phys_w, phys_h,
        static_cast<int>(std::lround((7.5 * 32.0) * scale)),
        static_cast<int>(std::lround((5.5 * 32.0) * scale)));
    const auto east_c = sampleRgb(
        rgba, phys_w, phys_h,
        static_cast<int>(std::lround((8.5 * 32.0) * scale)),
        static_cast<int>(std::lround((5.5 * 32.0) * scale)));
    require(nearColor(center_c, 235, 40, 40),
            "IngamePreviewRenderer center tile color mismatch at scale " +
                std::to_string(scale));
    require(nearColor(east_c, 40, 210, 60),
            "IngamePreviewRenderer east tile color mismatch at scale " +
                std::to_string(scale));
  }

  require(glGetError() == GL_NO_ERROR,
          "GL error in testIngamePreviewRendererHidpi");
  std::cout << "[PASS] IngamePreviewRenderer HiDPI owned-target sizing (1.0x/1.25x/1.5x/2.0x)\n";
}

} // namespace

int main() {
  try {
    TestSupport::SdlGlTestGuard gl("HidpiFramebufferSizingTests", 64, 64);
    const std::filesystem::path shader_dir =
        Services::StoragePaths::findBundledShadersDir();
    testRenderTargetHidpi();
    testMapRendererHidpi(shader_dir);
    testMinimapRendererHidpi(shader_dir);
    testIngamePreviewRendererHidpi(shader_dir);
    std::cout << "ALL HidpiFramebufferSizingTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "TEST FAILED: " << e.what() << "\n";
    return 1;
  }
}
