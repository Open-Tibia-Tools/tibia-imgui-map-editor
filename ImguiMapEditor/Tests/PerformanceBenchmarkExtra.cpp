#include "PerformanceBenchmarkExtra.h"

#include <glad/glad.h>

#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Tile.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Selection/ISelectionDataProvider.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Visibility/LODPolicy.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/ViewSettings.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <string>
#include <vector>

namespace MapEditor {
namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

double elapsedMs(Clock::time_point t0, Clock::time_point t1) {
  return std::chrono::duration<double, std::milli>(t1 - t0).count();
}

struct FrameStats {
  double avg_ms = 0.0;
  double p95_ms = 0.0;
  double max_ms = 0.0;
  double fps = 0.0;
  double avg_draws = 0.0;
};

FrameStats summarize(std::vector<double> samples,
                     const std::vector<int> &draws) {
  FrameStats st{};
  if (samples.empty()) return st;
  st.avg_ms =
      std::accumulate(samples.begin(), samples.end(), 0.0) / samples.size();
  st.fps = (st.avg_ms > 0.0) ? (1000.0 / st.avg_ms) : 0.0;
  std::sort(samples.begin(), samples.end());
  const size_t p95_idx =
      static_cast<size_t>(std::floor(0.95 * (samples.size() - 1)));
  st.p95_ms = samples[std::min(p95_idx, samples.size() - 1)];
  st.max_ms = samples.back();
  if (!draws.empty()) {
    st.avg_draws =
        std::accumulate(draws.begin(), draws.end(), 0.0) / draws.size();
  }
  return st;
}

void printStats(const std::string &name, const FrameStats &st) {
  std::cout << std::left << std::setw(42) << name << " avg=" << std::fixed
            << std::setprecision(3) << std::setw(8) << st.avg_ms
            << " ms p95=" << std::setw(8) << st.p95_ms
            << " ms max=" << std::setw(8) << st.max_ms
            << " ms fps=" << std::setprecision(1) << std::setw(8) << st.fps
            << " draws=" << std::setprecision(1) << st.avg_draws << "\n";
}

uint64_t hashBytes(const std::vector<uint8_t> &buf) {
  uint64_t h = 14695981039346656037ULL;
  for (uint8_t b : buf) {
    h ^= b;
    h *= 1099511628211ULL;
  }
  return h;
}

void readTextureRgba(uint32_t tex_id, int w, int h, std::vector<uint8_t> &out) {
  out.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
  GLuint fbo = 0;
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                         GL_TEXTURE_2D, tex_id, 0);
  glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, out.data());
  glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
  glDeleteFramebuffers(1, &fbo);
}

std::pair<size_t, int> compareRgba(const std::vector<uint8_t> &a,
                                   const std::vector<uint8_t> &b) {
  size_t diff_pixels = 0;
  int max_delta = 0;
  const size_t npix = std::min(a.size(), b.size()) / 4;
  for (size_t i = 0; i < npix; ++i) {
    const int md = std::max({std::abs(int(a[i * 4 + 0]) - int(b[i * 4 + 0])),
                             std::abs(int(a[i * 4 + 1]) - int(b[i * 4 + 1])),
                             std::abs(int(a[i * 4 + 2]) - int(b[i * 4 + 2])),
                             std::abs(int(a[i * 4 + 3]) - int(b[i * 4 + 3]))});
    if (md > 0) {
      ++diff_pixels;
      max_delta = std::max(max_delta, md);
    }
  }
  return {diff_pixels, max_delta};
}

void compareOrSaveGolden(const fs::path &path, const std::string &label,
                         const std::vector<uint8_t> &rgba, bool save_golden) {
  const uint64_t h = hashBytes(rgba);
  if (save_golden) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(rgba.data()),
              static_cast<std::streamsize>(rgba.size()));
    std::cout << "[GOLDEN SAVED] " << label << " hash=0x" << std::hex << h
              << std::dec << "\n";
    return;
  }
  if (!fs::exists(path)) {
    std::cout << "[GOLDEN] " << label << " hash=0x" << std::hex << h << std::dec
              << " (no ref)\n";
    return;
  }
  std::ifstream in(path, std::ios::binary);
  std::vector<uint8_t> ref(rgba.size());
  in.read(reinterpret_cast<char *>(ref.data()),
          static_cast<std::streamsize>(ref.size()));
  const auto [diff_pixels, max_delta] = compareRgba(rgba, ref);
  const size_t npix = rgba.size() / 4;
  std::cout << "[GOLDEN CHECK] " << label << " hash=0x" << std::hex << h
            << std::dec << " diff_pixels=" << diff_pixels << "/" << npix << " ("
            << std::fixed << std::setprecision(4)
            << (100.0 * diff_pixels / npix) << "%) max_delta=" << max_delta
            << "\n";
}

class ForceDynamicSelectionProvider final
    : public Rendering::ISelectionDataProvider {
public:
  bool isEmpty() const override { return false; }
  size_t getSelectionCount() const override { return 1; }
  bool hasSelectionAt(const Domain::Position &) const override { return false; }
  bool isItemSelected(const Domain::Position &,
                      const Domain::Item *) const override {
    return false;
  }
  bool getSelectionBounds(int32_t &min_x, int32_t &min_y, int16_t &min_z,
                          int32_t &max_x, int32_t &max_y,
                          int16_t &max_z) const override {
    min_x = 0;
    min_y = 0;
    min_z = 0;
    max_x = 65535;
    max_y = 65535;
    max_z = 15;
    return true;
  }
  std::vector<Domain::Position> getPositionsOnFloor(int16_t) const override {
    return {};
  }
  void forEachEntryOnFloor(int16_t, const EntryCallback &) const override {}
  bool hasSpawnSelectionAt(const Domain::Position &) const override {
    return false;
  }
  bool hasCreatureSelectionAt(const Domain::Position &) const override {
    return false;
  }
};

uint16_t findGroundItemId(const Domain::ChunkedMap &map,
                          const Services::ClientDataService &client_data,
                          Domain::Position hotspot) {
  for (int dy = -8; dy <= 8; ++dy) {
    for (int dx = -8; dx <= 8; ++dx) {
      if (const auto *tile = map.getTile(hotspot.x + dx, hotspot.y + dy, 7)) {
        if (tile->hasGround() && tile->getGround()) {
          const uint16_t sid = tile->getGround()->getServerId();
          if (sid > 0) return sid;
        }
      }
    }
  }
  for (const auto &it : client_data.getItemTypes()) {
    if (it.server_id > 0 && it.isGround()) {
      return it.server_id;
    }
  }
  return 0;
}

uint16_t findAlternateGroundItemId(
    const Services::ClientDataService &client_data, uint16_t exclude_id) {
  for (const auto &it : client_data.getItemTypes()) {
    if (it.server_id > 0 && it.server_id != exclude_id && it.isGround() &&
        !it.sprite_ids.empty() && it.sprite_ids[0] > 0) {
      return it.server_id;
    }
  }
  return exclude_id;
}

} // namespace

void runExtended10PercentBenchmarks(
    Domain::ChunkedMap &map, Services::ClientDataService &client_data,
    Services::SpriteManager & /*sprite_manager*/,
    Rendering::MapRenderer &renderer, Rendering::RenderState &state,
    Services::ViewSettings &settings, Domain::Position hotspot, int vw, int vh,
    const fs::path &golden_dir, bool save_light_golden) {
  Rendering::AnimationTicks ticks{};
  auto setView = [&](float cx, float cy, float zoom, int floor) {
    settings.zoom = zoom;
    settings.current_floor = floor;
    renderer.setCameraPosition(cx, cy);
    renderer.setZoom(zoom);
    renderer.setFloor(floor);
    renderer.setLODMode(Rendering::LODPolicy::isLodActive(zoom));
  };

  auto runLoop = [&](const std::string &name, int count, auto stepFn) {
    std::vector<double> times;
    std::vector<int> draws;
    times.reserve(count);
    draws.reserve(count);
    for (int i = 0; i < count; ++i) {
      stepFn(i);
      const auto s0 = Clock::now();
      renderer.render(map, state, vw, vh, ticks);
      glFinish();
      times.push_back(elapsedMs(s0, Clock::now()));
      draws.push_back(renderer.getLastDrawCallCount());
    }
    printStats(name, summarize(times, draws));
  };

  // 1. 10% Zoom Cached vs Dynamic Painter's Algorithm Parity
  std::cout << "\n--- 10% Zoom Cached vs Dynamic Parity (1920x1080) ---\n";
  settings.show_all_floors = true;
  settings.show_shade = true;
  settings.show_creatures = true;
  settings.show_spawns = true;
  settings.show_tooltips = false;
  settings.map_lighting_enabled = false;
  settings.show_wall_outline = false;
  ticks.global_ms = 5000;

  ForceDynamicSelectionProvider force_dyn;
  std::vector<uint8_t> cached_rgba, dyn_rgba;
  for (int fl : {7, 5, 8}) {
    setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y), 0.10f,
            fl);
    renderer.setSelectionProvider(nullptr);
    renderer.render(map, state, vw, vh, ticks);
    glFinish();
    readTextureRgba(renderer.getTextureId(), vw, vh, cached_rgba);

    renderer.setSelectionProvider(&force_dyn);
    renderer.render(map, state, vw, vh, ticks);
    glFinish();
    readTextureRgba(renderer.getTextureId(), vw, vh, dyn_rgba);

    renderer.setSelectionProvider(nullptr);
    const auto [diff_pixels, max_delta] = compareRgba(cached_rgba, dyn_rgba);
    const size_t npix = cached_rgba.size() / 4;
    std::cout << "[PARITY 10%] floor=" << fl << " diff_pixels=" << diff_pixels
              << "/" << npix << " (" << std::fixed << std::setprecision(4)
              << (100.0 * diff_pixels / npix) << "%) max_delta=" << max_delta
              << "\n";
  }

  // 2. Lighting Golden Reference Capture / Compare
  std::cout << "\n--- Lighting Golden Checks (ambient=96) ---\n";
  settings.map_lighting_enabled = true;
  settings.map_server_light_intensity = 96;
  settings.map_server_light_color = 215;
  settings.map_client_ambient_percent = 0;
  settings.show_wall_outline = false;
  ticks.global_ms = 0;

  std::vector<uint8_t> light_rgba;
  if (state.light_manager) state.light_manager->invalidateAll();
  setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y), 1.0f,
          7);
  renderer.render(map, state, vw, vh, ticks);
  glFinish();
  readTextureRgba(renderer.getTextureId(), vw, vh, light_rgba);
  compareOrSaveGolden(golden_dir / "golden_light_100_f7.rgba",
                      "light 100% floor=7", light_rgba, save_light_golden);

  if (state.light_manager) state.light_manager->invalidateAll();
  setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y), 0.10f,
          7);
  renderer.render(map, state, vw, vh, ticks);
  glFinish();
  readTextureRgba(renderer.getTextureId(), vw, vh, light_rgba);
  compareOrSaveGolden(golden_dir / "golden_light_10_f7.rgba",
                      "light 10% floor=7", light_rgba, save_light_golden);

  // 3. R7a-R7e: 10% Zoom Lighting Scenarios
  std::cout << "\n--- R7: 10% Zoom Lighting Scenarios (1920x1080) ---\n";
  if (state.light_manager) state.light_manager->invalidateAll();
  setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y), 0.10f,
          7);
  auto t0 = Clock::now();
  renderer.render(map, state, vw, vh, ticks);
  glFinish();
  std::cout << std::left << std::setw(42) << "R7a Cold 10% lighting (1st frame)"
            << " ms=" << std::fixed << std::setprecision(3)
            << elapsedMs(t0, Clock::now())
            << " draws=" << renderer.getLastDrawCallCount() << "\n";

  runLoop("R7b Steady 10% lighting (60 frames)", 60, [&](int) {});
  const std::vector<int> seq10 = {7, 6, 5, 4, 5, 6, 7, 8, 9, 10, 9, 8, 7};
  runLoop("R7c Rapid Floor Switch 10% lighting", 26, [&](int i) {
    setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y), 0.10f,
            seq10[i % seq10.size()]);
  });
  runLoop("R7d Fast Pan 10% lighting (50 frames)", 50, [&](int i) {
    setView(static_cast<float>(hotspot.x - 200 + i * 8),
            static_cast<float>(hotspot.y - 100 + i * 4), 0.10f, 7);
  });
  runLoop("R7e Zoom Wheel 10%<->50% lighting", 40, [&](int i) {
    const float phase =
        0.5f - 0.5f * std::cos(static_cast<float>(i) * 3.14159265f / 10.0f);
    const float zoom = 0.10f + phase * 0.40f;
    setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y), zoom,
            7);
  });

  // 4. R8a-R8d: 10% Zoom Brush Drag Stroke Scenarios
  std::cout << "\n--- R8: 10% Zoom Brush Drag Strokes (1920x1080) ---\n";
  const uint16_t raw_id = findGroundItemId(map, client_data, hotspot);
  const uint16_t alt_ground_id = findAlternateGroundItemId(client_data, raw_id);
  if (raw_id == 0) {
    std::cout << "[WARN] No ground item ID found for R8 benchmarks\n";
    return;
  }

  Brushes::BrushRegistry registry;
  registry.setClientDataService(&client_data);
  Services::BrushSettingsService brush_settings;
  brush_settings.setBrushShape(Services::BrushShape::Square);
  brush_settings.setExactBrushSize(false);
  brush_settings.setStandardSize(2); // 5x5 footprint
  Domain::History::HistoryManager history;
  Brushes::BrushController controller;
  controller.setBrushRegistry(&registry);
  controller.setBrushSettingsService(&brush_settings);
  controller.initialize(&map, &history, &client_data);
  controller.setTilesMutatedCallback(
      [&state](const std::vector<Domain::Position> &positions) {
        if (!positions.empty()) {
          state.invalidateTiles(positions);
        }
      });

  auto *raw_brush = registry.getOrCreateRAWBrush(alt_ground_id);
  auto bench_ground =
      std::make_unique<Brushes::GroundBrush>("BenchGround", alt_ground_id, registry);
  bench_ground->addGroundItem(alt_ground_id, 100);
  auto *ground_brush = bench_ground.get();
  registry.addBrush(std::move(bench_ground));

  auto runStrokeBench = [&](const std::string &name, Brushes::IBrush *brush,
                            int steps, int step_stride, bool lighting) {
    settings.map_lighting_enabled = lighting;
    settings.map_server_light_intensity = 96;
    settings.map_server_light_color = 215;
    settings.map_client_ambient_percent = 0;
    settings.show_wall_outline = false;
    setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y), 0.10f,
            7);
    // Warm frame first
    renderer.render(map, state, vw, vh, ticks);
    glFinish();

    controller.setBrush(brush);
    controller.beginStroke(0, false);

    std::vector<double> times;
    std::vector<int> draws;
    times.reserve(steps);
    draws.reserve(steps);

    for (int i = 0; i < steps; ++i) {
      ticks.global_ms += 150;
      const Domain::Position p(hotspot.x - 40 + i * step_stride,
                               hotspot.y + (i % 3) * 2, 7);
      const auto s0 = Clock::now();
      controller.continueStroke(p);
      if (!controller.usesPreciseMutationNotifications()) {
        state.invalidateAll();
      }
      renderer.render(map, state, vw, vh, ticks);
      glFinish();
      times.push_back(elapsedMs(s0, Clock::now()));
      draws.push_back(renderer.getLastDrawCallCount());
    }

    controller.endStroke();
    printStats(name, summarize(times, draws));

    history.undo(&map, &client_data.getItemDefinitionStore(), nullptr);
    state.invalidateAll();
  };

  runStrokeBench("R8a Drag 10% RAW (40 steps, no light)", raw_brush, 40, 1,
                 false);
  runStrokeBench("R8b Drag 10% Ground 5x5 (30x4 tiles)", ground_brush, 30, 4,
                 false);
  runStrokeBench("R8c Drag 10% RAW + Light ON (20 steps)", raw_brush, 20, 1,
                 true);
  runStrokeBench("R8d Drag 10% Ground 5x5 + Light ON", ground_brush, 20, 4,
                 true);
}

} // namespace MapEditor
