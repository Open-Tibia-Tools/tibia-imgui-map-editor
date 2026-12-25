#include <glad/glad.h>
#include <GLFW/glfw3.h>
#include "Brushes/BrushController.h"
#include "Tests/TestBrushModeHelper.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/MapInstance.h"
#include "IO/ISpriteSource.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Light/LightCache.h"
#include "Rendering/Light/LightColorPalette.h"
#include "Rendering/Light/LightGatherer.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Selection/ISelectionDataProvider.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Visibility/LODPolicy.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <array>
#include <cmath>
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
  if (!cond) throw std::runtime_error(msg);
}

struct GlContextGuard {
  GLFWwindow *window = nullptr;
  GlContextGuard() {
    if (!glfwInit()) throw std::runtime_error("glfwInit failed");
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 5);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    window = glfwCreateWindow(64, 64, "LargeViewportLightStrokeTests", nullptr, nullptr);
    if (!window) {
      glfwDefaultWindowHints();
      glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
      window = glfwCreateWindow(64, 64, "LargeViewportLightStrokeTests", nullptr, nullptr);
    }
    if (!window) { glfwTerminate(); throw std::runtime_error("glfwCreateWindow failed"); }
    glfwMakeContextCurrent(window);
    if (!gladLoadGLLoader(reinterpret_cast<GLADloadproc>(glfwGetProcAddress))) {
      glfwDestroyWindow(window); glfwTerminate();
      throw std::runtime_error("gladLoadGLLoader failed");
    }
  }
  ~GlContextGuard() { if (window) glfwDestroyWindow(window); glfwTerminate(); }
};

class SyntheticSpriteSource final : public IO::ISpriteSource {
public:
  struct Entry { uint16_t w = 32, h = 32; uint8_t r = 0, g = 0, b = 0, a = 255; bool grad = false; };
  void add(uint32_t id, uint16_t w, uint16_t h, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255, bool grad = true) {
    entries_[id] = Entry{w, h, r, g, b, a, grad}; max_id_ = std::max(max_id_, id);
  }
  uint32_t getSpriteCount() const override { return max_id_; }
  uint32_t getSignature() const override { return 0xCAFE1525u; }
  bool isTransparent() const override { return true; }
  std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t id) const override {
    auto it = entries_.find(id);
    return it == entries_.end() ? std::pair<uint16_t, uint16_t>{32, 32} : std::pair<uint16_t, uint16_t>{it->second.w, it->second.h};
  }
  std::optional<IO::DecodedSprite> loadDecodedSprite(uint32_t id) override {
    auto it = entries_.find(id);
    if (it == entries_.end()) return std::nullopt;
    const Entry &e = it->second;
    IO::DecodedSprite s{e.w, e.h, std::vector<uint8_t>(size_t(e.w) * e.h * 4u)};
    for (uint16_t y = 0; y < e.h; ++y)
      for (uint16_t x = 0; x < e.w; ++x) {
        const size_t i = (size_t(y) * e.w + x) * 4u;
        const uint8_t d = e.grad ? uint8_t((x * 3 + y * 5) & 63) : 0;
        s.rgba_data[i] = uint8_t(std::min(255, e.r + d));
        s.rgba_data[i + 1] = uint8_t(std::min(255, e.g + (d >> 1)));
        s.rgba_data[i + 2] = e.b;
        s.rgba_data[i + 3] = e.a;
      }
    return s;
  }
private:
  std::unordered_map<uint32_t, Entry> entries_;
  uint32_t max_id_ = 0;
};

class ForceDynamicSelectionProvider final : public Rendering::ISelectionDataProvider {
public:
  bool hasSelection() const override { return true; }
  size_t getSelectionCount() const override { return 1; }
  bool hasSelectionAt(const Domain::Position &) const override { return false; }
  bool isGroundSelected(const Domain::Position &) const override { return false; }
  bool isItemSelected(const Domain::Position &, uint32_t) const override { return false; }
  bool isCreatureSelected(const Domain::Position &) const override { return false; }
  bool isSpawnSelected(const Domain::Position &) const override { return false; }
  bool hasSelectionInChunk(int32_t, int32_t, int32_t) const override { return true; }
  Domain::Position getMinBound() const override { return {0, 0, 0}; }
  Domain::Position getMaxBound() const override { return {65535, 65535, 15}; }
  void forEachEntryOnFloor(int16_t, const EntryCallback &) const override {}
};

std::vector<uint8_t> readTex(uint32_t tex_id, int w, int h) {
  std::vector<uint8_t> out(size_t(w) * h * 4u);
  GLuint fbo = 0;
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex_id, 0);
  glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, out.data());
  glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
  glDeleteFramebuffers(1, &fbo);
  return out;
}

size_t countDiffs(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b) {
  size_t diffs = 0;
  for (size_t i = 0; i < a.size(); i += 4)
    if (a[i] != b[i] || a[i + 1] != b[i + 1] || a[i + 2] != b[i + 2] || a[i + 3] != b[i + 3]) ++diffs;
  return diffs;
}

struct TestTypes {
  Domain::ItemType g1, gwhite, big, bot, elev, ontop, anim, torch;
};

void buildTestClientData(TestTypes &t, Services::SpriteManager &sm,
                         const std::shared_ptr<SyntheticSpriteSource> &src) {
  src->add(1001, 32, 32, 40, 110, 40);
  src->add(1002, 32, 32, 255, 255, 255, 255, false);
  src->add(1003, 64, 64, 170, 90, 40);
  src->add(1004, 32, 32, 190, 180, 70);
  src->add(1005, 32, 32, 130, 80, 40);
  src->add(1006, 32, 32, 30, 160, 210, 200);
  src->add(1010, 32, 32, 20, 40, 200, 255, false);
  src->add(1011, 32, 32, 20, 200, 40, 255, false);
  src->add(1012, 32, 32, 200, 40, 20, 255, false);
  src->add(1013, 32, 32, 220, 220, 30, 255, false);
  src->add(1020, 32, 32, 255, 180, 60, 255, false);
  require(sm.initializeAsync(2), "SpriteManager::initializeAsync failed");
  for (uint32_t id : {1001u, 1002u, 1003u, 1004u, 1005u, 1006u, 1010u, 1011u, 1012u, 1013u, 1020u})
    require(sm.preloadSprite(id) != nullptr, "preloadSprite failed");
  sm.syncLUTWithAtlas();

  t.g1.server_id = 100; t.g1.client_id = 100; t.g1.group = Domain::ItemGroup::Ground; t.g1.sprite_ids = {1001};
  t.gwhite.server_id = 101; t.gwhite.client_id = 101; t.gwhite.group = Domain::ItemGroup::Ground; t.gwhite.sprite_ids = {1002};
  t.big.server_id = 200; t.big.client_id = 200; t.big.sprite_ids = {1003};
  t.bot.server_id = 201; t.bot.client_id = 201; t.bot.flags = Domain::ItemFlag::AlwaysOnBottom; t.bot.always_on_top_order = 1; t.bot.sprite_ids = {1004};
  t.elev.server_id = 202; t.elev.client_id = 202; t.elev.flags = Domain::ItemFlag::HasElevation; t.elev.elevation = 8; t.elev.sprite_ids = {1005};
  t.ontop.server_id = 203; t.ontop.client_id = 203; t.ontop.flags = Domain::ItemFlag::OnTop; t.ontop.sprite_ids = {1006};
  t.anim.server_id = 204; t.anim.client_id = 204; t.anim.frames = 4; t.anim.sprite_ids = {1010, 1011, 1012, 1013};
  t.anim.frame_durations = {{500, 500}, {500, 500}, {500, 500}, {500, 500}}; t.anim.total_duration = 2000;
  t.torch.server_id = 205; t.torch.client_id = 205; t.torch.light_level = 8; t.torch.light_color = 206; t.torch.sprite_ids = {1020};
}

std::unique_ptr<Domain::Item> makeItem(const Domain::ItemType &type) {
  auto it = std::make_unique<Domain::Item>(type.server_id);
  it->setType(&type);
  return it;
}

void setView(Rendering::MapRenderer &r, Services::ViewSettings &s, float cx, float cy, float zoom, int fl) {
  s.zoom = zoom; s.current_floor = fl;
  r.setCameraPosition(cx, cy); r.setZoom(zoom); r.setFloor(fl);
  r.setLODMode(Rendering::LODPolicy::isLodActive(zoom));
}

void testLargeViewport10PercentParityAndFrozenAnimations() {
  GlContextGuard gl;
  auto src = std::make_shared<SyntheticSpriteSource>();
  Services::ClientDataService cd;
  Services::SpriteManager sm(src, true);
  TestTypes types;
  buildTestClientData(types, sm, src);

  Domain::ChunkedMap map;
  for (int16_t z : {7, 6, 5, 8}) {
    for (int cy = 0; cy < 8; ++cy)
      for (int cx = 0; cx < 12; ++cx)
        for (int ly = 0; ly < 32; ly += 4)
          for (int lx = 0; lx < 32; lx += 4) {
            auto *t = map.getOrCreateTile(cx * 32 + lx, cy * 32 + ly, z);
            t->emplaceGround(100, &types.g1);
            if ((lx + ly) % 16 == 0) {
              t->addItem(makeItem(types.bot));
              t->addItem(makeItem(types.elev));
              t->addItem(makeItem(types.big));
              t->addItem(makeItem(types.ontop));
            }
          }
  }
  for (int x : {4, 36}) {
    auto *t = map.getOrCreateTile(x, 4, 7);
    t->emplaceGround(100, &types.g1);
    t->addItem(makeItem(types.anim));
  }
  map.getOrCreateTile(70, 70, 7)->addItem(makeItem(types.torch));

  constexpr int VW = 1920, VH = 1080;
  Rendering::MapRenderer renderer(&cd, &sm);
  require(renderer.initialize(), "MapRenderer::initialize failed");
  Services::ViewSettings settings;
  settings.show_all_floors = true; settings.show_shade = true;
  settings.show_creatures = true; settings.show_spawns = false;
  settings.show_tooltips = false; settings.map_lighting_enabled = false;
  settings.show_wall_outline = false;
  renderer.setViewSettings(&settings);
  Rendering::RenderState state(&cd);
  ForceDynamicSelectionProvider force_dyn;
  Rendering::AnimationTicks ticks;
  ticks.global_ms = 1234;

  for (int fl : {7, 5, 8}) {
    setView(renderer, settings, 192.0f, 128.0f, 0.10f, fl);
    renderer.setSelectionProvider(nullptr);
    renderer.render(map, state, VW, VH, ticks);
    const auto cached_img = readTex(renderer.getTextureId(), VW, VH);
    renderer.setSelectionProvider(&force_dyn);
    renderer.render(map, state, VW, VH, ticks);
    const auto dyn_img = readTex(renderer.getTextureId(), VW, VH);
    renderer.setSelectionProvider(nullptr);
    const size_t diffs = countDiffs(cached_img, dyn_img);
    require(diffs == 0, "10% zoom parity failed on floor " + std::to_string(fl) + " diffs=" + std::to_string(diffs));
  }
  require(glGetError() == GL_NO_ERROR, "GL error during 10% parity check");
  std::cout << "[PASS] 10% zoom large-viewport Painter's parity (96 chunks, floors 7/5/8)\n";

  state.chunk_cache.clear();
  settings.show_all_floors = false;
  setView(renderer, settings, 20.0f, 4.0f, 0.10f, 7);
  ticks.global_ms = 0;
  renderer.render(map, state, VW, VH, ticks);
  const auto before_img = readTex(renderer.getTextureId(), VW, VH);
  const auto *c1_before = state.chunk_cache.get(1, 0, 7);
  require(c1_before && c1_before->valid, "Chunk (1,0,7) should be cached");
  const uint32_t c1_ver = c1_before->chunk_version, c1_base = c1_before->base_instance;
  const uint64_t c1_gen = c1_before->generation;

  ticks.global_ms = 2500;
  map.getOrCreateTile(16, 16, 7)->emplaceGround(101, &types.gwhite);
  const std::array<Domain::Position, 1> edit_pos{Domain::Position(16, 16, 7)};
  state.invalidateTiles(edit_pos);
  renderer.render(map, state, VW, VH, ticks);
  const auto *c1_after = state.chunk_cache.get(1, 0, 7);
  require(c1_after && c1_after->chunk_version == c1_ver && c1_after->generation == c1_gen && c1_after->base_instance == c1_base,
          "Unaffected chunk (1,0,7) was rebuilt on edit in chunk (0,0,7)");

  const auto after_img = readTex(renderer.getTextureId(), VW, VH);
  for (int tx : {4, 36}) {
    const int sx = static_cast<int>((tx * 32.0f - 20.0f * 32.0f) * 0.10f + VW * 0.5f);
    const int sy = VH - 1 - static_cast<int>((4 * 32.0f - 4.0f * 32.0f) * 0.10f + VH * 0.5f);
    const size_t i = (size_t(sy) * VW + sx) * 4u;
    require(before_img[i] == after_img[i] && before_img[i + 1] == after_img[i + 1] && before_img[i + 2] == after_img[i + 2],
            "Animated tile jumped during 10% rebuild");
  }

  setView(renderer, settings, 20.0f, 4.0f, 1.0f, 7);
  renderer.render(map, state, VW, VH, ticks);
  const auto zoomed_cached = readTex(renderer.getTextureId(), VW, VH);
  renderer.setSelectionProvider(&force_dyn);
  renderer.render(map, state, VW, VH, ticks);
  const auto zoomed_dyn = readTex(renderer.getTextureId(), VW, VH);
  renderer.setSelectionProvider(nullptr);
  require(countDiffs(zoomed_cached, zoomed_dyn) == 0, "Zoom-in animated patch parity failed at ms=2500");
  std::cout << "[PASS] 10% zoom frozen animations & zoom-in patch resume\n";
}

void testLighting10PercentAccuracySubRectZoomAndLru() {
  GlContextGuard gl;
  auto src = std::make_shared<SyntheticSpriteSource>();
  Services::ClientDataService cd;
  Services::SpriteManager sm(src, true);
  TestTypes types;
  buildTestClientData(types, sm, src);

  Rendering::LightCache lru;
  for (int i = 0; i < 2500; ++i) {
    auto *g = lru.getOrCreateGrid(i & 63, i >> 6, 7);
    g->is_valid = true;
    g->pixels.fill(0xFF112233u);
  }
  require(lru.size() == 2500u && lru.getGrid(0, 0, 7) != nullptr, "LightCache LRU failed below 8192 limit");
  std::cout << "[PASS] LightCache O(1) LRU retains 2500+ warm chunks\n";

  Domain::ChunkedMap map;
  for (int y = 0; y < 96; ++y)
    for (int x = 0; x < 96; ++x)
      map.getOrCreateTile(x, y, 7)->emplaceGround(101, &types.gwhite);
  auto *torch_tile = map.getOrCreateTile(31, 31, 7);
  torch_tile->addItem(makeItem(types.torch));

  constexpr int VW = 1920, VH = 1080;
  Rendering::MapRenderer renderer(&cd, &sm);
  require(renderer.initialize(), "MapRenderer::initialize failed");
  Services::ViewSettings settings;
  settings.show_all_floors = false; settings.show_shade = false;
  settings.show_creatures = false; settings.show_spawns = false;
  settings.show_tooltips = false; settings.map_lighting_enabled = true;
  settings.map_server_light_intensity = 96; settings.map_server_light_color = 215;
  settings.map_client_ambient_percent = 0; settings.show_wall_outline = false;
  renderer.setViewSettings(&settings);
  Rendering::RenderState state(&cd);
  Rendering::AnimationTicks ticks{};

  auto renderAt = [&](float cx, float cy, float zoom, int fl) {
    setView(renderer, settings, cx, cy, zoom, fl);
    renderer.render(map, state, VW, VH, ticks);
    return readTex(renderer.getTextureId(), VW, VH);
  };
  auto sample = [&](const std::vector<uint8_t> &img, int tx, int ty, float cx, float cy, float zoom) {
    const int sx = static_cast<int>((tx * 32.0f + 16.0f - cx * 32.0f) * zoom + VW * 0.5f);
    const int sy = VH - 1 - static_cast<int>((ty * 32.0f + 16.0f - cy * 32.0f) * zoom + VH * 0.5f);
    const size_t i = (size_t(sy) * VW + sx) * 4u;
    return std::array<uint8_t, 3>{img[i], img[i + 1], img[i + 2]};
  };

  const auto lit10 = renderAt(48.0f, 48.0f, 0.10f, 7);
  const auto p_spill = sample(lit10, 33, 31, 48.0f, 48.0f, 0.10f);
  const auto p_amb = sample(lit10, 80, 80, 48.0f, 48.0f, 0.10f);
  float ar = 0, ag = 0, ab = 0;
  Rendering::LightColorPalette::from8bitFloat(215, ar, ag, ab);
  const int exp_amb_r = static_cast<int>(ar * (96.0f / 255.0f) * 255.0f);
  require(std::abs(int(p_amb[0]) - exp_amb_r) <= 1, "Ambient light mismatch at 10% zoom");
  require(p_spill[0] > p_amb[0] + 40, "Torch neighbor chunk spilling missing at 10% zoom");

  (void)renderAt(60.0f, 48.0f, 0.10f, 7);
  (void)renderAt(120.0f, 48.0f, 0.10f, 7);
  const auto lit50 = renderAt(48.0f, 48.0f, 0.50f, 7);
  require(sample(lit50, 33, 31, 48.0f, 48.0f, 0.50f)[0] > exp_amb_r + 40, "Lighting lost on zoom 10%->50%");

  (void)renderAt(48.0f, 48.0f, 0.10f, 7);
  torch_tile->removeItem(0);
  const std::array<Domain::Position, 1> torch_pos{Domain::Position(31, 31, 7)};
  state.invalidateTiles(torch_pos);
  const auto after_remove = renderAt(48.0f, 48.0f, 0.10f, 7);
  require(std::abs(int(sample(after_remove, 33, 31, 48.0f, 48.0f, 0.10f)[0]) - exp_amb_r) <= 1,
          "Dirty sub-rect light update failed after removing torch");

  settings.map_server_light_intensity = 200;
  const auto bright = renderAt(48.0f, 48.0f, 0.10f, 7);
  require(sample(bright, 80, 80, 48.0f, 48.0f, 0.10f)[0] > exp_amb_r + 50, "Ambient toggle did not update");

  // Multi-floor OTClient resetShade occlusion check:
  // Torch at (35,35,6) has offset=1 -> dest (34,34).
  // Floor-5 tile (36,36,5) has offset=2 -> dest (34,34).
  // Leaving (36,36,5) empty creates an opening letting the floor-6 torch shine through,
  // while opaque floor-5 tile (37,36,5) at dest (35,34) blocks the torch via resetShade.
  for (int y = 0; y < 96; ++y)
    for (int x = 0; x < 96; ++x)
      if (x != 36 || y != 36)
        map.getOrCreateTile(x, y, 5)->emplaceGround(101, &types.gwhite);
  map.getOrCreateTile(35, 35, 6)->addItem(makeItem(types.torch));
  settings.show_all_floors = true;
  settings.map_server_light_intensity = 96;
  settings.map_server_light_color = 215;
  settings.map_client_ambient_percent = 0;
  state.light_manager->invalidateAll();
  const auto lit_mf = renderAt(48.0f, 48.0f, 0.10f, 5);
  const auto p_open = sample(lit_mf, 34, 34, 48.0f, 48.0f, 0.10f);
  const auto p_occluded = sample(lit_mf, 35, 34, 48.0f, 48.0f, 0.10f);
  require(p_open[0] > exp_amb_r + 60,
          "Uncovered opening at (36,36,5) -> dest (34,34) should receive floor-6 torch light");
  require(std::abs(int(p_occluded[0]) - exp_amb_r) <= 1 &&
              std::abs(int(p_occluded[2]) - static_cast<int>(ab * (96.0f / 255.0f) * 255.0f)) <= 1,
          "Opaque roof tile at (37,36,5) -> dest (35,34) must block floor-6 torch via resetShade");
  // Now cover (36,36,5) with opaque ground as well and verify torch is blocked there too.
  map.getOrCreateTile(36, 36, 5)->emplaceGround(101, &types.gwhite);
  state.invalidateTiles(std::array<Domain::Position, 1>{Domain::Position(36, 36, 5)});
  const auto lit_mf_covered = renderAt(48.0f, 48.0f, 0.10f, 5);
  const auto p_covered = sample(lit_mf_covered, 34, 34, 48.0f, 48.0f, 0.10f);
  require(std::abs(int(p_covered[0]) - exp_amb_r) <= 1,
          "Covered roof tile at (36,36,5) must occlude floor-6 torch underneath");
  require(glGetError() == GL_NO_ERROR, "GL error during 10% lighting tests");
  std::cout << "[PASS] 10% zoom lighting accuracy, multi-floor resetShade occlusion, overscan pan, zoom wheel & sub-rect edit\n";
}

void testBrushesPreciseBatchedStrokeAndUndoRedo() {
  auto map_ptr = std::make_unique<Domain::ChunkedMap>();
  auto *map = map_ptr.get();
  Domain::MapInstance doc(std::move(map_ptr));
  Brushes::BrushRegistry registry;
  Services::BrushSettingsService bs;
  bs.setBrushShape(Services::BrushShape::Square);
  bs.setExactBrushSize(false);
  bs.setStandardSize(1);
  Brushes::BrushController ctrl;
  ctrl.setBrushRegistry(&registry);
  ctrl.setBrushSettingsService(&bs);
  ctrl.initialize(map, &doc.getHistoryManager(), nullptr);

  int notify_calls = 0;
  ctrl.setTilesMutatedCallback([&](const std::vector<Domain::Position> &) { ++notify_calls; });

  auto ground = std::make_unique<Brushes::GroundBrush>("TestGround", 100, registry);
  ground->addGroundItem(100, 100);
  auto *ground_ptr = ground.get();
  registry.addBrush(std::move(ground));
  auto wall = std::make_unique<Brushes::WallBrush>("TestWall", 200, registry);
  auto *wall_ptr = wall.get();
  registry.addBrush(std::move(wall));

  ::TestHarness::setTestBrush(ctrl, registry.getOrCreateRAWBrush(100)); require(ctrl.usesPreciseMutationNotifications(), "RAW");
  ::TestHarness::setTestBrush(ctrl, ctrl.getEraserBrush()); require(ctrl.usesPreciseMutationNotifications(), "Eraser");
  ::TestHarness::setTestBrush(ctrl, ctrl.getPZBrush()); require(ctrl.usesPreciseMutationNotifications(), "Flag");
  ::TestHarness::setTestBrush(ctrl, ctrl.getNormalDoorBrush()); require(ctrl.usesPreciseMutationNotifications(), "Door");
  ::TestHarness::setTestBrush(ctrl, ctrl.getSpawnBrush()); require(ctrl.usesPreciseMutationNotifications(), "Spawn");
  ::TestHarness::setTestBrush(ctrl, ctrl.getHouseBrush()); require(ctrl.usesPreciseMutationNotifications(), "House");
  ::TestHarness::setTestBrush(ctrl, wall_ptr); require(ctrl.usesPreciseMutationNotifications(), "Wall");
  ::TestHarness::setTestBrush(ctrl, ground_ptr); require(ctrl.usesPreciseMutationNotifications(), "Ground");

  notify_calls = 0;
  ctrl.beginStroke(0, false);
  ctrl.continueStroke(Domain::Position(10, 10, 7));
  ctrl.continueStroke(Domain::Position(20, 20, 7));
  ctrl.endStroke();
  require(notify_calls == 2, "Ground Bresenham stroke did not batch (got " + std::to_string(notify_calls) + ")");

  {
    GlContextGuard gl;
    auto src = std::make_shared<SyntheticSpriteSource>();
    Services::ClientDataService cd;
    Services::SpriteManager sm(src, true);
    TestTypes types;
    buildTestClientData(types, sm, src);
    map->getOrCreateTile(68, 4, 7)->emplaceGround(100, &types.g1);
    map->getOrCreateTile(4, 4, 7)->emplaceGround(100, &types.g1);
    Rendering::MapRenderer renderer(&cd, &sm);
    require(renderer.initialize(), "MapRenderer::initialize failed");
    Services::ViewSettings settings;
    settings.show_all_floors = false; settings.map_lighting_enabled = false; settings.show_tooltips = false;
    renderer.setViewSettings(&settings);
    setView(renderer, settings, 32.0f, 8.0f, 0.10f, 7);
    Rendering::RenderState state(&cd);
    renderer.render(*map, state, 1920, 1080, Rendering::AnimationTicks{});
    const auto *c2_before = state.chunk_cache.get(2, 0, 7);
    require(c2_before && c2_before->valid, "Chunk (2,0,7) should be cached");
    const uint64_t c2_gen = c2_before->generation;
    ctrl.setTilesMutatedCallback([&](const std::vector<Domain::Position> &pos) { if (!pos.empty()) state.invalidateTiles(pos); });
    ::TestHarness::setTestBrush(ctrl, registry.getOrCreateRAWBrush(101));
    ctrl.beginStroke(0, false);
    ctrl.continueStroke(Domain::Position(4, 4, 7));
    if (!ctrl.usesPreciseMutationNotifications()) state.invalidateAll();
    ctrl.continueStroke(Domain::Position(10, 4, 7));
    if (!ctrl.usesPreciseMutationNotifications()) state.invalidateAll();
    ctrl.endStroke();
    const auto *c2_after = state.chunk_cache.get(2, 0, 7);
    require(c2_after && c2_after->valid && c2_after->generation == c2_gen, "RAW stroke invalidated chunk (2,0,7)");
  }

  int modified_cb = 0, tile_cb = 0;
  doc.setOnModifiedCallback([&](bool) { ++modified_cb; });
  doc.setOnTilesMutatedCallback([&](std::span<const Domain::Position> p) { if (!p.empty()) ++tile_cb; });
  require(!doc.undo().empty() && tile_cb == 1 && modified_cb == 0 && doc.isModified(), "Undo invalidation failed");
  require(!doc.redo().empty() && tile_cb == 2 && modified_cb == 0, "Redo invalidation failed");
  std::cout << "[PASS] All brushes precise notifications, batched Ground stroke, RAW cache preservation & Undo/Redo\n";
}

} // namespace

int main() {
  try {
    testLargeViewport10PercentParityAndFrozenAnimations();
    testLighting10PercentAccuracySubRectZoomAndLru();
    testBrushesPreciseBatchedStrokeAndUndoRedo();
    std::cout << "ALL LargeViewportLightStrokeTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "[FAIL] " << e.what() << "\n";
    return 1;
  }
}
