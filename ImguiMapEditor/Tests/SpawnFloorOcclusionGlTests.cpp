#include "Core/Config.h"
#include "Core/FloorVisibilityMode.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/ItemType.h"
#include "Domain/Spawn.h"
#include "IO/ISpriteSource.h"
#include "Presentation/Overlays/SpawnLabelOverlay.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuReadback.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Selection/ISelectionDataProvider.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/StoragePaths.h"
#include "Services/ViewSettings.h"
#include "Tests/GpuTestContext.h"
#include "UI/Core/ImGuiContextData.h"
#include "UI/Core/Typography.h"
#include "UI/Map/MapViewCamera.h"
#include "Tests/TestEntry.h"

#include <SDL3/SDL_gpu.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <glm/glm.hpp>
#include <imgui.h>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

using namespace MapEditor;

constexpr int kViewportSize = 256;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

struct ImGuiContextGuard {
  UI::ImGuiContextData ctx_data{};
  ImGuiContext *ctx = nullptr;
  ImGuiContextGuard() {
    ctx = ImGui::CreateContext();
    (void)UI::attachImGuiContextData(&ctx_data);
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(static_cast<float>(kViewportSize),
                            static_cast<float>(kViewportSize));
    io.DeltaTime = 1.0f / 60.0f;
    io.FontDefault = io.Fonts->AddFontDefault();
    unsigned char *pixels = nullptr;
    int w = 0, h = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    UI::Typography::setBaseSize(15.0f);
    ImGui::NewFrame();
  }
  ~ImGuiContextGuard() {
    if (ctx) {
      ImGui::EndFrame();
      (void)UI::detachImGuiContextData(&ctx_data);
      ImGui::DestroyContext(ctx);
    }
  }
};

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
  uint32_t getSignature() const override { return 0x20261226u; }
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
      s.rgba_data[i * 4u + 0] = it->second.r;
      s.rgba_data[i * 4u + 1] = it->second.g;
      s.rgba_data[i * 4u + 2] = it->second.b;
      s.rgba_data[i * 4u + 3] = it->second.a;
    }
    return s;
  }

private:
  std::unordered_map<uint32_t, Entry> entries_;
  uint32_t max_id_ = 0;
};

class ForceDynamicProvider final : public Rendering::ISelectionDataProvider {
public:
  bool hasSelection() const override { return true; }
  size_t getSelectionCount() const override { return 1; }
  bool hasSelectionAt(const Domain::Position &) const override { return false; }
  bool isGroundSelected(const Domain::Position &) const override {
    return false;
  }
  bool isItemSelected(const Domain::Position &, uint32_t) const override {
    return false;
  }
  bool isCreatureSelected(const Domain::Position &) const override {
    return false;
  }
  bool isSpawnSelected(const Domain::Position &) const override { return false; }
  bool hasSelectionInChunk(int32_t, int32_t, int32_t) const override {
    return true;
  }
  Domain::Position getMinBound() const override { return {0, 0, 0}; }
  Domain::Position getMaxBound() const override { return {65535, 65535, 15}; }
  void forEachEntryOnFloor(int16_t, const EntryCallback &) const override {}
};

std::vector<uint8_t> readTexture(TestSupport::GpuTestContext &ctx,
                                 SDL_GPUTexture *tex, int w, int h) {
  require(tex != nullptr, "Expected non-null SDL_GPUTexture");
  std::vector<uint8_t> out;
  require(Rendering::GpuReadback::downloadTextureRgba(
              ctx.device(), tex, static_cast<uint32_t>(w),
              static_cast<uint32_t>(h), out),
          "GpuReadback::downloadTextureRgba failed");
  return out;
}

std::array<uint8_t, 3> sampleTopDown(const std::vector<uint8_t> &rgba, int px,
                                     int py) {
  require(px >= 0 && px < kViewportSize && py >= 0 && py < kViewportSize,
          "sampleTopDown coordinates out of bounds");
  const size_t idx = (static_cast<size_t>(py) * kViewportSize + px) * 4u;
  return {rgba[idx + 0], rgba[idx + 1], rgba[idx + 2]};
}

bool nearColor(const std::array<uint8_t, 3> &p, uint8_t r, uint8_t g, uint8_t b,
               int tol = 4) {
  return std::abs(int(p[0]) - int(r)) <= tol &&
         std::abs(int(p[1]) - int(g)) <= tol &&
         std::abs(int(p[2]) - int(b)) <= tol;
}

std::string fmtRgb(const std::array<uint8_t, 3> &p) {
  return "(" + std::to_string(p[0]) + "," + std::to_string(p[1]) + "," +
         std::to_string(p[2]) + ")";
}

size_t countDiffPixels(const std::vector<uint8_t> &a,
                       const std::vector<uint8_t> &b) {
  require(a.size() == b.size(), "Buffer size mismatch");
  size_t diffs = 0;
  for (size_t i = 0; i < a.size(); i += 4) {
    if (a[i] != b[i] || a[i + 1] != b[i + 1] || a[i + 2] != b[i + 2] ||
        a[i + 3] != b[i + 3]) {
      ++diffs;
    }
  }
  return diffs;
}

bool tileHasWhiteSpawnGlyph(const std::vector<uint8_t> &rgba, int tile_tl_x,
                            int tile_tl_y, uint8_t min_channel = 220) {
  for (int ly = 11; ly <= 19; ++ly) {
    for (int lx = 2; lx <= 29; ++lx) {
      const auto p = sampleTopDown(rgba, tile_tl_x + lx, tile_tl_y + ly);
      if (p[0] >= min_channel && p[1] >= min_channel && p[2] >= min_channel) {
        return true;
      }
    }
  }
  return false;
}

std::pair<int, int> tileTopLeftPx(int tx, int ty, float cam_x, float cam_y) {
  const int sx = static_cast<int>(
      std::lround(static_cast<float>(tx) * 32.0f - cam_x * 32.0f +
                  kViewportSize * 0.5f));
  const int sy = static_cast<int>(
      std::lround(static_cast<float>(ty) * 32.0f - cam_y * 32.0f +
                  kViewportSize * 0.5f));
  return {sx, sy};
}

void fillRectGround(Domain::ChunkedMap &map, int x0, int y0, int x1, int y1,
                    int16_t z, const Domain::ItemType *ground) {
  for (int y = y0; y <= y1; ++y) {
    for (int x = x0; x <= x1; ++x) {
      map.getOrCreateTile(x, y, z)->emplaceGround(ground->server_id, ground);
    }
  }
}

struct SpawnTestRig {
  TestSupport::GpuTestContext &ctx;
  Rendering::GpuPipelineCache &pipelines;
  Rendering::GpuStagingRing &staging;
  std::filesystem::path shader_dir;
  std::shared_ptr<SyntheticSpriteSource> sprite_source;
  std::unique_ptr<Services::SpriteManager> sprite_mgr;
  Services::ClientDataService client_data;
  Services::ViewSettings view_settings;
  std::unique_ptr<Rendering::MapRenderer> renderer;
  ForceDynamicProvider force_dynamic;

  const Domain::ItemType *gray_ground = nullptr;
  const Domain::ItemType *green_ground = nullptr;
  const Domain::ItemType *blue_ground = nullptr;

  SpawnTestRig(TestSupport::GpuTestContext &gpu_ctx,
               Rendering::GpuPipelineCache &gpu_pipelines,
               Rendering::GpuStagingRing &gpu_staging)
      : ctx(gpu_ctx), pipelines(gpu_pipelines), staging(gpu_staging),
        shader_dir(Services::StoragePaths{}.findBundledShadersDir()),
        sprite_source(std::make_shared<SyntheticSpriteSource>()) {
    sprite_source->add(10, 120, 120, 120); // Floor 15 / Floor 7 gray ground
    sprite_source->add(11, 40, 180, 60);   // Floor 14 solid green cave ground
    sprite_source->add(12, 40, 110, 220);  // Floor 6 solid blue roof ground

    sprite_mgr = std::make_unique<Services::SpriteManager>(sprite_source, true);
    sprite_mgr->setGpuDevice(&ctx.device());
    require(sprite_mgr->initializeAsync(2),
            "SpriteManager::initializeAsync failed");
    for (uint32_t id : {10u, 11u, 12u}) {
      require(sprite_mgr->preloadSprite(id) != nullptr, "preloadSprite failed");
    }
    sprite_mgr->syncLUTWithAtlas();

    Domain::ItemType gray_t, green_t, blue_t;
    gray_t.server_id = 100;
    gray_t.client_id = 100;
    gray_t.group = Domain::ItemGroup::Ground;
    gray_t.flags = Domain::ItemFlag::FullTile;
    gray_t.sprite_ids = {10};

    green_t.server_id = 101;
    green_t.client_id = 101;
    green_t.group = Domain::ItemGroup::Ground;
    green_t.flags = Domain::ItemFlag::FullTile;
    green_t.sprite_ids = {11};

    blue_t.server_id = 102;
    blue_t.client_id = 102;
    blue_t.group = Domain::ItemGroup::Ground;
    blue_t.flags = Domain::ItemFlag::FullTile;
    blue_t.sprite_ids = {12};

    client_data.getItemTypes() = {gray_t, green_t, blue_t};
    client_data.rebuildItemIndexes();
    gray_ground = client_data.getItemTypeByServerId(100);
    green_ground = client_data.getItemTypeByServerId(101);
    blue_ground = client_data.getItemTypeByServerId(102);

    renderer = std::make_unique<Rendering::MapRenderer>(&client_data,
                                                        sprite_mgr.get());
    require(renderer->initialize(ctx.device(), pipelines, staging),
            "MapRenderer::initialize failed");

    view_settings.show_all_floors = true;
    view_settings.floor_visibility_mode =
        Core::FloorVisibilityMode::ClientVisible;
    view_settings.show_shade = true;
    view_settings.show_spawns = true;
    view_settings.show_spawn_radius = true;
    view_settings.show_creatures = false;
    view_settings.show_tooltips = false;
    view_settings.show_wall_outline = false;
    view_settings.map_lighting_enabled = false;
    view_settings.show_as_minimap = false;
    view_settings.animate_items = false;
    view_settings.animate_creatures = false;
    renderer->setViewSettings(&view_settings);
  }

  ~SpawnTestRig() {
    if (renderer) {
      renderer->releaseGpuResources();
    }
    if (sprite_mgr) {
      sprite_mgr->shutdownGpu();
    }
  }

  std::vector<uint8_t> renderWithParity(const Domain::ChunkedMap &map,
                                        Rendering::RenderState &state,
                                        float cam_x, float cam_y, int floor,
                                        const std::string &label) {
    const Rendering::AnimationTicks ticks{};
    view_settings.current_floor = floor;
    view_settings.zoom = 1.0f;
    renderer->setCameraPosition(cam_x, cam_y);
    renderer->setZoom(1.0f);
    renderer->setFloor(floor);

    auto runRender = [&](Rendering::RenderState &rs) {
      staging.reset();
      require(staging.mapBatch(true), label + ": mapBatch failed");
      SDL_GPUCommandBuffer *cmd = ctx.acquireCommandBuffer();
      Rendering::GpuFrameContext frame;
      frame.beginFrame(ctx.device().handle(), cmd, &staging);
      renderer->render(frame, map, rs, kViewportSize, kViewportSize, ticks);
      frame.endFrame();
      staging.unmapAll();
      ctx.submitAndWait(cmd);
      return readTexture(ctx, renderer->getTexture(), kViewportSize,
                         kViewportSize);
    };

    renderer->setSelectionProvider(nullptr);
    const auto cached_px = runRender(state);

    Rendering::RenderState dyn_state(&client_data);
    renderer->setSelectionProvider(&force_dynamic);
    const auto dyn_px = runRender(dyn_state);
    renderer->setSelectionProvider(nullptr);
    dyn_state.releaseGpuResources();

    const size_t diffs = countDiffPixels(cached_px, dyn_px);
    require(diffs == 0,
            label + ": cached vs dynamic parity failed, diffs=" +
                std::to_string(diffs));
    return cached_px;
  }
};

Domain::ChunkedMap makeUndergroundMap(const SpawnTestRig &rig) {
  Domain::ChunkedMap map;
  fillRectGround(map, 95, 95, 105, 105, 15, rig.gray_ground);
  fillRectGround(map, 95, 95, 105, 105, 14, rig.green_ground);
  auto *spawn_tile = map.getTile(100, 100, 15);
  spawn_tile->setSpawn(
      std::make_unique<Domain::Spawn>(Domain::Position(100, 100, 15), 1));
  spawn_tile->setCreature(
      std::make_unique<Domain::Creature>("Prezil", 60, 2, false));
  return map;
}

void testUndergroundFloor14SolidOcclusion(SpawnTestRig &rig) {
  Domain::ChunkedMap map = makeUndergroundMap(rig);
  Rendering::RenderState state(&rig.client_data);
  constexpr float kCam = 100.5f;

  const auto px = rig.renderWithParity(map, state, kCam, kCam, 14,
                                       "Floor14_SolidOccludesFloor15");
  const auto [proj_cx, proj_cy] = tileTopLeftPx(101, 101, kCam, kCam);
  const auto [proj_rx, proj_ry] = tileTopLeftPx(100, 100, kCam, kCam);

  const auto c_corner = sampleTopDown(px, proj_cx, proj_cy);
  const auto c_mid = sampleTopDown(px, proj_cx + 16, proj_cy + 16);
  const auto r_mid = sampleTopDown(px, proj_rx + 16, proj_ry + 16);
  require(nearColor(c_corner, 40, 180, 60),
          "Floor 14 solid ground bled Floor 15 spawn border: " +
              fmtRgb(c_corner));
  require(nearColor(c_mid, 40, 180, 60),
          "Floor 14 solid ground bled Floor 15 spawn icon: " + fmtRgb(c_mid));
  require(!tileHasWhiteSpawnGlyph(px, proj_cx, proj_cy, 150),
          "Floor 14 solid ground bled Floor 15 white spawn text glyph");
  require(nearColor(r_mid, 40, 180, 60),
          "Floor 14 solid ground bled Floor 15 purple radius tint: " +
              fmtRgb(r_mid));

  ImGuiContextGuard imgui_guard;
  ImDrawList dl(ImGui::GetDrawListSharedData());
  dl._ResetForNewFrame();
  dl.PushTexture(ImGui::GetIO().Fonts->TexRef);
  dl.PushClipRectFullScreen();
  Rendering::SpawnLabelOverlay label_overlay;
  UI::MapViewCamera label_cam;
  label_cam.setCameraPosition(kCam, kCam);
  label_cam.setViewport(
      glm::vec2(0.0f, 0.0f),
      glm::vec2(static_cast<float>(kViewportSize),
                static_cast<float>(kViewportSize)));
  label_cam.setZoom(1.0f);
  label_cam.setCurrentFloor(14);
  label_overlay.renderFromCollector(&dl, label_cam, &state.overlay_collector,
                                    rig.view_settings,
                                    rig.view_settings.show_spawns);
  require(dl.VtxBuffer.Size == 0,
          "SpawnLabelOverlay must emit zero vertices on Floor 14");

  state.releaseGpuResources();
  std::cout << "[PASS] Floor 14 solid ground completely occludes Floor 15 spawn tint, icon, and label (cached == dynamic)\n";
}

void testUndergroundFloor14HoleRevealsShadedFloor15(SpawnTestRig &rig) {
  Domain::ChunkedMap map = makeUndergroundMap(rig);
  map.getTile(101, 101, 14)->removeGround();

  Rendering::RenderState state(&rig.client_data);
  constexpr float kCam = 100.5f;
  const auto [hole_x, hole_y] = tileTopLeftPx(101, 101, kCam, kCam);
  const auto [solid_x, solid_y] = tileTopLeftPx(100, 100, kCam, kCam);

  rig.view_settings.show_shade = false;
  const auto px_unshaded = rig.renderWithParity(map, state, kCam, kCam, 14,
                                                "Floor14_HoleUnshaded");

  const auto h_corner = sampleTopDown(px_unshaded, hole_x, hole_y);
  const auto h_wash = sampleTopDown(px_unshaded, hole_x + 5, hole_y + 5);
  require(h_corner[0] < 30 && h_corner[1] < 30 && h_corner[2] < 30,
          "Open Floor 14 hole should show Floor 15 spawn badge border: " +
              fmtRgb(h_corner));
  require(h_wash[0] > 180 && h_wash[2] > 180 && h_wash[1] < 60,
          "Open Floor 14 hole should show Floor 15 magenta spawn wash: " +
              fmtRgb(h_wash));
  require(tileHasWhiteSpawnGlyph(px_unshaded, hole_x, hole_y),
          "Open Floor 14 hole missing Floor 15 white spawn glyph");

  const auto adj_solid = sampleTopDown(px_unshaded, solid_x + 16, solid_y + 16);
  require(nearColor(adj_solid, 40, 180, 60),
          "Solid Floor 14 neighbor of hole leaked Floor 15 tint: " +
              fmtRgb(adj_solid));

  rig.view_settings.show_shade = true;
  const auto px_shaded =
      rig.renderWithParity(map, state, kCam, kCam, 14, "Floor14_HoleShaded");
  const auto h_wash_shaded = sampleTopDown(px_shaded, hole_x + 5, hole_y + 5);
  const auto adj_shaded = sampleTopDown(px_shaded, solid_x + 16, solid_y + 16);
  require(h_wash_shaded[0] < h_wash[0] - 50 &&
              h_wash_shaded[2] < h_wash[2] - 50,
          "Inter-floor shade must dim Floor 15 spawn through Floor 14 hole");
  require(nearColor(adj_shaded, 40, 180, 60),
          "Solid Floor 14 tile must remain un-dimmed by lower-floor shade: " +
              fmtRgb(adj_shaded));

  state.releaseGpuResources();
  std::cout << "[PASS] Floor 14 hole reveals shaded Floor 15 spawn while solid neighbors occlude (REDUX parity)\n";
}

void testFloor15FullSpawnAndToggles(SpawnTestRig &rig) {
  Domain::ChunkedMap map = makeUndergroundMap(rig);
  Rendering::RenderState state(&rig.client_data);
  constexpr float kCam = 100.5f;

  rig.view_settings.show_shade = true;
  rig.view_settings.show_spawns = true;
  rig.view_settings.show_spawn_radius = true;

  const auto px =
      rig.renderWithParity(map, state, kCam, kCam, 15, "Floor15_FullSpawn");
  const auto [c15_x, c15_y] = tileTopLeftPx(100, 100, kCam, kCam);
  const auto [r15_x, r15_y] = tileTopLeftPx(99, 100, kCam, kCam);
  const auto [o15_x, o15_y] = tileTopLeftPx(97, 100, kCam, kCam);

  const auto sp_corner = sampleTopDown(px, c15_x, c15_y);
  const auto sp_wash = sampleTopDown(px, c15_x + 5, c15_y + 5);
  require(sp_corner[0] < 30 && sp_corner[1] < 30 && sp_corner[2] < 30,
          "Floor 15 spawn badge missing dark border: " + fmtRgb(sp_corner));
  require(sp_wash[0] > 180 && sp_wash[2] > 180 && sp_wash[1] < 60,
          "Floor 15 spawn badge missing magenta wash: " + fmtRgb(sp_wash));
  require(tileHasWhiteSpawnGlyph(px, c15_x, c15_y),
          "Floor 15 spawn badge missing white 'spawn' glyph");

  const auto r_px = sampleTopDown(px, r15_x + 16, r15_y + 16);
  require(nearColor(r_px, 160, 84, 160, 6),
          "Floor 15 radius tint mismatch ~(160,84,160), got " + fmtRgb(r_px));
  const auto o_px = sampleTopDown(px, o15_x + 16, o15_y + 16);
  require(nearColor(o_px, 120, 120, 120),
          "Floor 15 outside-radius tile must be gray, got " + fmtRgb(o_px));

  bool found_f15_entry = false;
  for (const auto &entry : state.overlay_collector.spawn_radii) {
    if (entry.floor == 15 && entry.center_x == 100 && entry.center_y == 100) {
      require(entry.radius == 1 && entry.creature_count == 1,
              "Floor 15 collector entry must have radius=1 and creature_count=1");
      found_f15_entry = true;
    }
  }
  require(found_f15_entry, "Floor 15 spawn entry missing from overlay_collector");

  ImGuiContextGuard imgui_guard;
  ImDrawList dl(ImGui::GetDrawListSharedData());
  dl._ResetForNewFrame();
  dl.PushTexture(ImGui::GetIO().Fonts->TexRef);
  dl.PushClipRectFullScreen();
  Rendering::SpawnLabelOverlay label_overlay;
  UI::MapViewCamera label_cam;
  label_cam.setCameraPosition(kCam, kCam);
  label_cam.setViewport(
      glm::vec2(0.0f, 0.0f),
      glm::vec2(static_cast<float>(kViewportSize),
                static_cast<float>(kViewportSize)));
  label_cam.setZoom(1.0f);
  label_cam.setCurrentFloor(15);
  label_overlay.renderFromCollector(&dl, label_cam, &state.overlay_collector,
                                    rig.view_settings,
                                    rig.view_settings.show_spawns);
  bool has_border = false;
  bool has_count = false;
  for (int i = 0; i < dl.VtxBuffer.Size; ++i) {
    if (dl.VtxBuffer[i].col == Config::Colors::SPAWN_RADIUS_BORDER) {
      has_border = true;
    }
    if (dl.VtxBuffer[i].col == Config::Colors::SPAWN_BADGE_TEXT) {
      has_count = true;
    }
  }
  require(has_border && has_count,
          "SpawnLabelOverlay on Floor 15 must emit magenta border and count '1'");

  rig.view_settings.show_spawn_radius = false;
  const auto px_no_rad =
      rig.renderWithParity(map, state, kCam, kCam, 15, "Floor15_NoRadiusTint");
  require(nearColor(sampleTopDown(px_no_rad, r15_x + 16, r15_y + 16), 120, 120,
                    120),
          "show_spawn_radius=false must hide radius tint");
  require(tileHasWhiteSpawnGlyph(px_no_rad, c15_x, c15_y),
          "show_spawn_radius=false must keep center 'spawn' icon");

  rig.view_settings.show_spawns = false;
  rig.view_settings.show_spawn_radius = true;
  const auto px_off =
      rig.renderWithParity(map, state, kCam, kCam, 15, "Floor15_SpawnsOff");
  require(nearColor(sampleTopDown(px_off, c15_x + 16, c15_y + 16), 120, 120,
                    120),
          "show_spawns=false must hide spawn center icon");
  require(state.overlay_collector.spawn_radii.empty(),
          "show_spawns=false must not collect spawn_radii");

  rig.view_settings.show_spawns = true;
  rig.view_settings.show_as_minimap = true;
  (void)rig.renderWithParity(map, state, kCam, kCam, 15, "Floor15_Minimap");
  require(state.overlay_collector.spawn_radii.empty(),
          "show_as_minimap=true must not collect or render spawn overlays");
  rig.view_settings.show_as_minimap = false;

  state.releaseGpuResources();
  std::cout << "[PASS] Floor 15 renders spawn tint, icon, magenta border, count '1', and honors toggles\n";
}

void testAboveGroundFloor6OverFloor7(SpawnTestRig &rig) {
  Domain::ChunkedMap map;
  fillRectGround(map, 95, 95, 105, 105, 7, rig.gray_ground);
  map.getTile(100, 100, 7)
      ->setSpawn(
          std::make_unique<Domain::Spawn>(Domain::Position(100, 100, 7), 1));
  map.getOrCreateTile(101, 101, 6)
      ->emplaceGround(rig.blue_ground->server_id, rig.blue_ground);

  fillRectGround(map, 88, 88, 95, 95, 15, rig.gray_ground);
  map.getTile(91, 91, 15)
      ->setSpawn(
          std::make_unique<Domain::Spawn>(Domain::Position(91, 91, 15), 2));

  Rendering::RenderState state(&rig.client_data);
  constexpr float kCam = 100.5f;
  const auto [roof_x, roof_y] = tileTopLeftPx(100, 100, kCam, kCam);
  const auto [open_x, open_y] = tileTopLeftPx(99, 100, kCam, kCam);

  rig.view_settings.show_all_floors = true;
  rig.view_settings.floor_visibility_mode =
      Core::FloorVisibilityMode::ClientVisible;
  rig.view_settings.show_shade = false;
  rig.view_settings.show_spawns = true;
  rig.view_settings.show_spawn_radius = true;

  const auto px_f6 = rig.renderWithParity(map, state, kCam, kCam, 6,
                                          "Floor6_ClientVisible_Unshaded");
  require(nearColor(sampleTopDown(px_f6, roof_x + 16, roof_y + 16), 40, 110,
                    220),
          "Floor 6 roof at (101,101,6) must occlude Floor 7 spawn center");
  require(!tileHasWhiteSpawnGlyph(px_f6, roof_x, roof_y, 150),
          "Floor 6 roof bled Floor 7 white spawn glyph");
  require(nearColor(sampleTopDown(px_f6, open_x + 16, open_y + 16), 160, 84,
                    160, 6),
          "Open air on Floor 6 must reveal Floor 7 spawn radius tint");

  rig.view_settings.show_shade = true;
  const auto px_shaded = rig.renderWithParity(map, state, kCam, kCam, 6,
                                              "Floor6_ClientVisible_Shaded");
  require(nearColor(sampleTopDown(px_shaded, roof_x + 16, roof_y + 16), 40, 110,
                    220),
          "Floor 6 roof must stay un-dimmed when show_shade=true");
  require(nearColor(sampleTopDown(px_shaded, open_x + 16, open_y + 16), 80, 42,
                    80, 6),
          "Open air Floor 7 spawn tint must be dimmed 50% by shade");

  rig.view_settings.floor_visibility_mode =
      Core::FloorVisibilityMode::AllVisible;
  rig.view_settings.show_shade = false;
  const auto px_all =
      rig.renderWithParity(map, state, kCam, kCam, 6, "Floor6_AllVisible");
  const auto [f15_proj_x, f15_proj_y] = tileTopLeftPx(98, 100, kCam, kCam);
  require(nearColor(sampleTopDown(px_all, f15_proj_x + 16, f15_proj_y + 16),
                    120, 120, 120),
          "AllVisible: Floor 7 solid ground must occlude Floor 15 spawn underneath");

  rig.view_settings.show_all_floors = false;
  const auto px_single =
      rig.renderWithParity(map, state, kCam, kCam, 6, "Floor6_SingleFloorOnly");
  const auto clear_r = static_cast<uint8_t>(
      std::lround(Config::Rendering::VIEWPORT_CLEAR.r * 255.0f));
  const auto clear_g = static_cast<uint8_t>(
      std::lround(Config::Rendering::VIEWPORT_CLEAR.g * 255.0f));
  const auto clear_b = static_cast<uint8_t>(
      std::lround(Config::Rendering::VIEWPORT_CLEAR.b * 255.0f));
  require(nearColor(sampleTopDown(px_single, open_x + 16, open_y + 16), clear_r,
                    clear_g, clear_b),
          "show_all_floors=false must not draw Floor 7 spawn on Floor 6");

  state.releaseGpuResources();
  std::cout << "[PASS] Above-ground Floor 6 over Floor 7 (roof occlusion, open-air reveal, shade, AllVisible, single-floor)\n";
}

} // namespace

TME_TEST_MAIN(SpawnFloorOcclusionGlTests) {
  try {
    TestSupport::GpuTestContext ctx(true);
    Rendering::GpuPipelineCache pipelines;
    const auto shader_dir = Services::StoragePaths{}.findBundledShadersDir();
    require(pipelines.initialize(ctx.device().handle(), shader_dir),
            "GpuPipelineCache::initialize failed");
    Rendering::GpuStagingRing staging;
    require(staging.initialize(ctx.device().handle()),
            "GpuStagingRing::initialize failed");

    {
      SpawnTestRig rig(ctx, pipelines, staging);
      testUndergroundFloor14SolidOcclusion(rig);
      testUndergroundFloor14HoleRevealsShadedFloor15(rig);
      testFloor15FullSpawnAndToggles(rig);
      testAboveGroundFloor6OverFloor7(rig);
    }

    staging.shutdown();
    pipelines.shutdown();
    ctx.assertZeroValidationErrors();
    std::cout << "ALL SpawnFloorOcclusionGlTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "[FAIL] " << e.what() << "\n";
    return 1;
  }
}
