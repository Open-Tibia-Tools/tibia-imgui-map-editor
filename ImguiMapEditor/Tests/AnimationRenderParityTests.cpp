#include <glad/glad.h>
#include <GLFW/glfw3.h>

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "IO/ISpriteSource.h"
#include "IO/Loader/SourceFragments.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Map/TileRenderer.h"
#include "Rendering/Resources/SpriteAtlasLUT.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/ChunkAnimationPatcher.h"
#include "Rendering/Tile/ChunkRenderingStrategy.h"
#include "Rendering/Tile/CreatureRenderer.h"
#include "Services/ClientDataService.h"
#include "Services/ViewSettings.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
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

struct GlContextGuard {
  GLFWwindow *window = nullptr;
  GlContextGuard() {
    if (!glfwInit()) {
      throw std::runtime_error("glfwInit failed");
    }
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 5);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    window = glfwCreateWindow(64, 64, "AnimationRenderParityTests", nullptr,
                              nullptr);
    if (!window) {
      glfwDefaultWindowHints();
      glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
      window = glfwCreateWindow(64, 64, "AnimationRenderParityTests", nullptr,
                                nullptr);
    }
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

class SyntheticSpriteSource final : public IO::ISpriteSource {
public:
  struct Entry {
    uint16_t w = 32;
    uint16_t h = 32;
    uint8_t r = 0, g = 0, b = 0, a = 255;
  };

  void add(uint32_t id, uint16_t w, uint16_t h, uint8_t r, uint8_t g, uint8_t b,
           uint8_t a = 255) {
    entries_[id] = Entry{w, h, r, g, b, a};
    max_id_ = std::max(max_id_, id);
  }

  uint32_t getSpriteCount() const override { return max_id_; }
  uint32_t getSignature() const override { return 0xA11A710Cu; }
  bool isTransparent() const override { return true; }
  std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t id) const override {
    auto it = entries_.find(id);
    if (it == entries_.end()) {
      return {32, 32};
    }
    return {it->second.w, it->second.h};
  }
  std::optional<IO::DecodedSprite> loadDecodedSprite(uint32_t id) override {
    auto it = entries_.find(id);
    if (it == entries_.end()) {
      return std::nullopt;
    }
    const Entry &e = it->second;
    IO::DecodedSprite s;
    s.width = e.w;
    s.height = e.h;
    s.rgba_data.resize(static_cast<size_t>(e.w) * e.h * 4u);
    for (size_t i = 0; i < s.rgba_data.size(); i += 4u) {
      s.rgba_data[i + 0] = e.r;
      s.rgba_data[i + 1] = e.g;
      s.rgba_data[i + 2] = e.b;
      s.rgba_data[i + 3] = e.a;
    }
    return s;
  }

private:
  std::unordered_map<uint32_t, Entry> entries_;
  uint32_t max_id_ = 0;
};

struct OffscreenFbo {
  GLuint fbo = 0;
  GLuint tex = 0;
  int w = 0;
  int h = 0;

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
    require(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
            "OffscreenFbo incomplete");
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
  }
  ~OffscreenFbo() {
    if (tex) {
      glDeleteTextures(1, &tex);
    }
    if (fbo) {
      glDeleteFramebuffers(1, &fbo);
    }
  }

  std::vector<uint8_t> readPixels() const {
    std::vector<uint8_t> out(static_cast<size_t>(w) * h * 4u);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, out.data());
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    return out;
  }
};

size_t diffCount(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b) {
  require(a.size() == b.size(), "Pixel buffer size mismatch");
  size_t diffs = 0;
  for (size_t i = 0; i < a.size(); i += 4u) {
    if (a[i] != b[i] || a[i + 1] != b[i + 1] || a[i + 2] != b[i + 2] ||
        a[i + 3] != b[i + 3]) {
      ++diffs;
    }
  }
  return diffs;
}

void runParityTests() {
  GlContextGuard gl;

  auto source = std::make_shared<SyntheticSpriteSource>();
  source->add(10, 32, 32, 40, 80, 40);    // ground
  source->add(20, 32, 32, 220, 40, 40);   // blink item frame 0 (red)
  source->add(30, 32, 32, 30, 200, 220);  // stackable frame 0 (cyan)
  source->add(31, 32, 32, 240, 200, 30);  // stackable frame 1 (yellow)
  source->add(40, 32, 32, 120, 70, 30);   // elevated table
  source->add(41, 32, 32, 30, 220, 60);   // elevated cup (bright green)
  source->add(50, 32, 32, 180, 120, 220); // creature walk frame 0
  source->add(51, 32, 32, 80, 160, 250);  // creature walk frame 1

  Services::SpriteManager sprite_mgr(source, true);
  require(sprite_mgr.initializeAsync(2), "SpriteManager::initializeAsync failed");
  for (uint32_t id : {10u, 20u, 30u, 31u, 40u, 41u, 50u, 51u}) {
    require(sprite_mgr.preloadSprite(id) != nullptr,
            "Failed to preload sprite " + std::to_string(id));
  }
  sprite_mgr.syncLUTWithAtlas();

  // 1. Animated item blinking between sprite 20 and 0 (transparent sentinel)
  Domain::ItemType ground_t, blink_t, stack_t, table_t, cup_t;
  ground_t.server_id = 100;
  ground_t.client_id = 100;
  ground_t.group = Domain::ItemGroup::Ground;
  ground_t.sprite_ids = {10};

  blink_t.server_id = 200;
  blink_t.client_id = 200;
  blink_t.frames = 2;
  blink_t.sprite_ids = {20, 0}; // frame 0 visible red, frame 1 blank transparent

  // 2. Animated stackable item (pattern_x=4, pattern_y=2, frames=2)
  stack_t.server_id = 201;
  stack_t.client_id = 201;
  stack_t.flags = Domain::ItemFlag::Stackable;
  stack_t.pattern_x = 4;
  stack_t.pattern_y = 2;
  stack_t.frames = 2;
  stack_t.sprite_ids.assign(16, 0);
  stack_t.sprite_ids[4] = 30;      // frame 0, idx 4 (subtype=5) -> cyan
  stack_t.sprite_ids[8 + 4] = 31;  // frame 1, idx 4 (subtype=5) -> yellow

  // 3. Elevation clamp (>24px stacked tables)
  table_t.server_id = 202;
  table_t.client_id = 202;
  table_t.flags = Domain::ItemFlag::HasElevation;
  table_t.elevation = 10;
  table_t.sprite_ids = {40};

  cup_t.server_id = 203;
  cup_t.client_id = 203;
  cup_t.sprite_ids = {41};

  Domain::ChunkedMap map;
  // Tile (2,2): blinking item
  auto *t_blink = map.getOrCreateTile(2, 2, 7);
  t_blink->emplaceGround(100, &ground_t);
  auto blink_item = std::make_unique<Domain::Item>(200);
  blink_item->setType(&blink_t);
  t_blink->addItem(std::move(blink_item));

  // Tile (4,2): animated stackable item (subtype=5 -> idx 4)
  auto *t_stack = map.getOrCreateTile(4, 2, 7);
  t_stack->emplaceGround(100, &ground_t);
  auto stack_item = std::make_unique<Domain::Item>(201, 5);
  stack_item->setType(&stack_t);
  t_stack->addItem(std::move(stack_item));

  // Tile (3,5): 4 tables (40px raw -> clamped to 24px) + cup
  auto *t_elev = map.getOrCreateTile(3, 5, 7);
  t_elev->emplaceGround(100, &ground_t);
  for (int i = 0; i < 4; ++i) {
    auto tbl = std::make_unique<Domain::Item>(202);
    tbl->setType(&table_t);
    t_elev->addItem(std::move(tbl));
  }
  auto cup = std::make_unique<Domain::Item>(203);
  cup->setType(&cup_t);
  t_elev->addItem(std::move(cup));

  Rendering::SpriteBatch batch;
  require(batch.initialize(), "SpriteBatch::initialize failed");

  Services::ViewSettings settings;
  settings.animate_items = true;
  settings.animate_creatures = true;
  const uint64_t vk_on = Rendering::ChunkRenderingStrategy::computeViewKey(settings);
  settings.animate_creatures = false;
  const uint64_t vk_c_off = Rendering::ChunkRenderingStrategy::computeViewKey(settings);
  require(vk_on != vk_c_off, "computeViewKey must include animate_creatures");
  settings.animate_items = false;
  const uint64_t vk_both_off = Rendering::ChunkRenderingStrategy::computeViewKey(settings);
  require(vk_c_off != vk_both_off, "computeViewKey must include animate_items");
  settings.animate_items = true;
  settings.animate_creatures = true;

  Rendering::TileRenderer tile_renderer(batch, sprite_mgr, nullptr, &settings);
  Rendering::ChunkRenderingStrategy strategy(tile_renderer, batch, sprite_mgr);
  Rendering::RenderState state(nullptr);
  const Domain::Chunk *chunk = map.getChunk(0, 0, 7);
  require(chunk != nullptr, "Missing chunk");

  constexpr int W = 256, H = 256;
  OffscreenFbo fbo_cached(W, H);
  OffscreenFbo fbo_dynamic(W, H);
  const glm::mat4 mvp = glm::ortho(0.0f, static_cast<float>(W),
                                   static_cast<float>(H), 0.0f, -1.0f, 1.0f);
  std::vector<uint32_t> missing;
  int rendered = 0;

  auto renderAt = [&](int64_t ms) {
    Rendering::AnimationTicks ticks = Rendering::AnimationTicks::calculate(ms, ms);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_cached.fbo);
    glViewport(0, 0, W, H);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    batch.beginTileBatch(mvp, sprite_mgr.getAtlasManager(),
                         sprite_mgr.getSpriteLUT());
    Rendering::ChunkRenderingStrategy::Context ctx_c(
        state, ticks, missing, rendered, 7, 0.0f, *chunk, vk_on, true, true);
    strategy.renderCached(*chunk, ctx_c);
    batch.endTileBatch();
    glFinish();

    glBindFramebuffer(GL_FRAMEBUFFER, fbo_dynamic.fbo);
    glViewport(0, 0, W, H);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    batch.begin(mvp);
    Rendering::ChunkRenderingStrategy::Context ctx_d(
        state, ticks, missing, rendered, 7, 0.0f, *chunk, vk_on, true, true);
    strategy.renderDynamic(*chunk, ctx_d);
    batch.end(sprite_mgr.getAtlasManager());
    glFinish();

    auto px_c = fbo_cached.readPixels();
    auto px_d = fbo_dynamic.readPixels();
    require(diffCount(px_c, px_d) == 0,
            "Cached vs Dynamic mismatch at t=" + std::to_string(ms) + "ms");
    return px_c;
  };

  auto pixelAt = [&](const std::vector<uint8_t> &px, int x, int y) {
    // OpenGL framebuffer origin is bottom-left; ortho top=0 flips y
    const int gl_y = H - 1 - y;
    const size_t idx = (static_cast<size_t>(gl_y) * W + x) * 4u;
    return std::array<uint8_t, 4>{px[idx], px[idx + 1], px[idx + 2], px[idx + 3]};
  };

  const auto f0 = renderAt(0);
  const auto f1 = renderAt(500);
  const auto f2 = renderAt(1000);

  // Tile (2,2) spans [64..95, 64..95]: red at t=0, ground green (NOT magenta!) at t=500, red again at t=1000
  const auto b0 = pixelAt(f0, 80, 80);
  const auto b1 = pixelAt(f1, 80, 80);
  const auto b2 = pixelAt(f2, 80, 80);
  require(b0[0] == 220 && b0[1] == 40, "Blink frame 0 should be red");
  require(b1[0] == 40 && b1[1] == 80 && b1[2] == 40,
          "Blink frame 1 (sprite_id=0) must clear to ground, not freeze or turn magenta");
  require(b2[0] == 220 && b2[1] == 40, "Blink frame 2 should restore red");

  // Tile (4,2) spans [128..159, 64..95]: animated stackable cyan -> yellow -> cyan
  const auto s0 = pixelAt(f0, 144, 80);
  const auto s1 = pixelAt(f1, 144, 80);
  require(s0[1] == 200 && s0[2] == 220, "Stackable frame 0 should be cyan");
  require(s1[0] == 240 && s1[1] == 200 && s1[2] == 30,
          "Stackable frame 1 should be yellow");

  // Tile (3,5) spans [96..127, 160..191]: cup clamped to 24px -> top-left (72, 136), NOT (56, 120)
  const auto cup_clamped = pixelAt(f0, 74, 138);
  const auto cup_unclamped = pixelAt(f0, 58, 122);
  require(cup_clamped[0] == 30 && cup_clamped[1] == 220 && cup_clamped[2] == 60,
          "Elevated cup must render at 24px clamped offset");
  require(cup_unclamped[0] == 0 && cup_unclamped[1] == 0 && cup_unclamped[2] == 0,
          "Elevated cup must NOT bleed to unclamped 40px offset");

  // 4. Verify ChunkAnimationPatcher handles walking-group CreatureAnimatedPatch + blank frame
  IO::DatItemFragment outfit;
  outfit.id = 777;
  outfit.has_frame_groups = true;
  outfit.idle_frames = 1;
  outfit.walk_width = 1;
  outfit.walk_height = 1;
  outfit.walk_layers = 1;
  outfit.walk_pattern_x = 1;
  outfit.walk_pattern_y = 1;
  outfit.walk_frames = 4;
  outfit.walk_sprite_ids = {50, 51, 0, 50};
  outfit.sprite_ids = {50};

  auto *cached = state.chunk_cache.getOrCreate(0, 0, 7);
  require(cached != nullptr, "CachedChunk missing");
  Rendering::CreatureAnimatedPatch cp;
  cp.local_instance_index = 0;
  cp.outfit_data = &outfit;
  cp.sprites = &outfit.walk_sprite_ids;
  cp.frame_count = 4;
  cp.use_walking_group = true;
  cp.current_lut_id = 50;
  cached->creature_animated_patches = {cp};

  std::vector<uint32_t> cmis;
  require(Rendering::updateChunkAnimatedPatches(
              state.chunk_cache, cached, sprite_mgr,
              Rendering::AnimationTicks::calculate(0, 80), false, true, cmis),
          "Creature patch t=80ms should succeed in-place");
  const uint32_t lut_f1 = cached->creature_animated_patches[0].current_lut_id;
  require(lut_f1 != 50 && lut_f1 != Rendering::SpriteAtlasLUT::TRANSPARENT_LUT_ID,
          "Creature patch t=80ms should advance to frame 1");

  require(Rendering::updateChunkAnimatedPatches(
              state.chunk_cache, cached, sprite_mgr,
              Rendering::AnimationTicks::calculate(0, 160), false, true, cmis),
          "Creature patch t=160ms (blank frame) should succeed in-place");
  require(cached->creature_animated_patches[0].current_lut_id ==
              Rendering::SpriteAtlasLUT::TRANSPARENT_LUT_ID,
          "Creature blank frame must patch TRANSPARENT_LUT_ID");

  require(Rendering::updateChunkAnimatedPatches(
              state.chunk_cache, cached, sprite_mgr,
              Rendering::AnimationTicks::calculate(0, 240), false, true, cmis),
          "Creature patch t=240ms restore should succeed in-place");
  require(cached->creature_animated_patches[0].current_lut_id !=
              Rendering::SpriteAtlasLUT::TRANSPARENT_LUT_ID,
          "Creature frame 3 must restore non-transparent LUT ID");

  // Mounted outfit offset parity (+8,+8) and static standing mount (no walk-in-place)
  source->add(60, 32, 32, 20, 220, 20, 255);  // mount idle green
  source->add(61, 32, 32, 220, 20, 20, 255);  // mount walk red
  source->add(62, 32, 32, 255, 0, 255, 255);  // rider magenta
  require(sprite_mgr.preloadSprite(60) && sprite_mgr.preloadSprite(61) && sprite_mgr.preloadSprite(62),
          "Mount sprite preload failed");
  sprite_mgr.syncLUTWithAtlas();

  IO::ClientItem m_data;
  m_data.id = 370; m_data.has_offset = true; m_data.offset_x = 8; m_data.offset_y = 8;
  m_data.has_frame_groups = true; m_data.idle_frames = 1; m_data.idle_sprite_ids = {60};
  m_data.sprite_ids = {60}; m_data.walk_frames = 3; m_data.walk_sprite_ids = {61, 61, 61};
  IO::ClientItem r_data;
  r_data.id = 128; r_data.pattern_z = 2; r_data.has_offset = true; r_data.offset_x = 8; r_data.offset_y = 8;
  r_data.sprite_ids = {0, 62};
  Services::ClientDataService m_cd;
  m_cd.registerOutfitData(m_data);
  m_cd.registerOutfitData(r_data);

  Rendering::SpriteEmitter m_emitter(batch);
  Rendering::CreatureRenderer m_renderer(m_emitter, sprite_mgr, &m_cd, nullptr);
  Domain::Outfit m_outfit{.lookType = 128, .lookMount = 370};
  auto drawMountTest = [&](bool walking, int64_t step_ms, int64_t walk_ms, int64_t g_ms) {
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_dynamic.fbo);
    glViewport(0, 0, W, H);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    batch.begin(mvp);
    m_renderer.queueOutfit(m_outfit, 2, {false, 0, 1}, 64.0f, 64.0f, 32.0f,
                           Rendering::TileColor(1.0f, 1.0f, 1.0f), 1.0f, 0.0f,
                           Rendering::AnimationTicks::calculate(0, g_ms), walking,
                           1098, step_ms, walk_ms, missing, false);
    batch.end(sprite_mgr.getAtlasManager());
    glFinish();
    return fbo_dynamic.readPixels();
  };
  const auto px_idle = drawMountTest(false, 0, 0, 500);
  const auto m_idle_px = pixelAt(px_idle, 50, 50);
  const auto r_idle_px = pixelAt(px_idle, 70, 70);
  require(m_idle_px[0] == 20 && m_idle_px[1] == 220 && m_idle_px[2] == 20,
          "Standing mount must stay on idle frame at (50,50) with OTClient offset");
  require(r_idle_px[0] == 255 && r_idle_px[1] == 0 && r_idle_px[2] == 255,
          "Mounted rider must render shifted (+8,+8) at (70,70)");
  const auto px_walk = drawMountTest(true, 400, 250, 500);
  const auto m_walk_px = pixelAt(px_walk, 50, 50);
  require(m_walk_px[0] == 220 && m_walk_px[1] == 20 && m_walk_px[2] == 20,
          "Walking mount must switch to walking frame");

  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  require(glGetError() == GL_NO_ERROR, "Unexpected OpenGL error");
  std::cout << "[PASS] AnimationRenderParityTests\n";
}

} // namespace

int main() {
  try {
    runParityTests();
    std::cout << "ALL AnimationRenderParityTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "TEST FAILED: " << e.what() << "\n";
    return 1;
  }
}
