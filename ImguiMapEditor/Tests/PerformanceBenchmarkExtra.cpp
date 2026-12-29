#include "PerformanceBenchmarkExtra.h"

#include "Application/Selection/UnifiedSilhouetteMask.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Tile.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuHandles.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuReadback.h"
#include "Rendering/Core/GpuRenderTarget.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Overlays/SilhouetteMaskTexture.h"
#include "Rendering/Overlays/SilhouetteOverlayRenderer.h"
#include "Rendering/Selection/ISelectionDataProvider.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Visibility/LODPolicy.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Preview/PreviewTileOverrideProvider.h"
#include "Services/StoragePaths.h"
#include "Services/ViewSettings.h"
#include "Tests/TestBrushModeHelper.h"

#include <SDL3/SDL_gpu.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dxgi1_4.h>
#include <psapi.h>
#endif

namespace MapEditor {
namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

double elapsedMs(Clock::time_point t0, Clock::time_point t1) {
  return std::chrono::duration<double, std::milli>(t1 - t0).count();
}

void submitAndWait(Rendering::GpuDevice &device, SDL_GPUCommandBuffer *cmd) {
  Rendering::GpuFence fence(
      device.handle(), SDL_SubmitGPUCommandBufferAndAcquireFence(cmd));
  if (!fence) {
    throw std::runtime_error(
        std::string("SDL_SubmitGPUCommandBufferAndAcquireFence failed: ") +
        SDL_GetError());
  }
  SDL_GPUFence *raw = fence.get();
  if (!SDL_WaitForGPUFences(device.handle(), true, &raw, 1u)) {
    throw std::runtime_error(std::string("SDL_WaitForGPUFences failed: ") +
                             SDL_GetError());
  }
}

void renderMapFrameAndWait(Rendering::GpuDevice &device,
                           Rendering::GpuStagingRing &staging,
                           Rendering::MapRenderer &renderer,
                           const Domain::ChunkedMap &map,
                           Rendering::RenderState &state, int vw, int vh,
                           const Rendering::AnimationTicks &ticks) {
  staging.reset();
  if (!staging.mapBatch(true)) {
    throw std::runtime_error("GpuStagingRing::mapBatch failed");
  }
  SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(device.handle());
  if (!cmd) {
    staging.unmapAll();
    throw std::runtime_error(
        std::string("SDL_AcquireGPUCommandBuffer failed: ") + SDL_GetError());
  }
  Rendering::GpuFrameContext frame_ctx;
  frame_ctx.beginFrame(device.handle(), cmd, &staging);
  renderer.render(frame_ctx, map, state, vw, vh, ticks);
  frame_ctx.endFrame();
  staging.unmapAll();
  submitAndWait(device, cmd);
}

void readTextureRgba(Rendering::GpuDevice &device, SDL_GPUTexture *tex, int w,
                     int h, std::vector<uint8_t> &out) {
  if (!Rendering::GpuReadback::downloadTextureRgba(
          device, tex, static_cast<uint32_t>(w), static_cast<uint32_t>(h),
          out)) {
    throw std::runtime_error("GpuReadback::downloadTextureRgba failed");
  }
}

BenchScenarioResult summarize(const std::string &id, const std::string &name,
                              std::vector<double> samples,
                              const std::vector<int> &draws) {
  BenchScenarioResult st{};
  st.id = id;
  st.name = name;
  if (samples.empty()) return st;
  st.total_ms = std::accumulate(samples.begin(), samples.end(), 0.0);
  st.avg_ms = st.total_ms / static_cast<double>(samples.size());
  st.fps = (st.avg_ms > 0.0) ? (1000.0 / st.avg_ms) : 0.0;
  for (double ms : samples) {
    if (ms > 33.0) ++st.frames_over_33ms;
  }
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

void printStats(const BenchScenarioResult &st) {
  std::cout << std::left << std::setw(42) << st.name << " avg=" << std::fixed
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
    if (it.server_id > 0 && it.isGround()) return it.server_id;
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

#ifdef _WIN32
std::string wideToUtf8(const wchar_t *wstr) {
  if (!wstr || !wstr[0]) return {};
  const int needed = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
  if (needed <= 1) return {};
  std::string out(static_cast<size_t>(needed - 1), '\0');
  WideCharToMultiByte(CP_UTF8, 0, wstr, -1, out.data(), needed, nullptr, nullptr);
  return out;
}

std::string asciiLower(std::string s) {
  for (char &ch : s) {
    if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
  }
  return s;
}
#endif

} // namespace

BenchMemoryReport queryHostMemoryReport(
    const char *gl_renderer_str, const Services::SpriteManager *sprite_manager,
    const Rendering::RenderState *state) {
  BenchMemoryReport mem{};
#ifdef _WIN32
  PROCESS_MEMORY_COUNTERS pmc{};
  if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
    mem.working_set_mb = static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0);
    mem.peak_working_set_mb =
        static_cast<double>(pmc.PeakWorkingSetSize) / (1024.0 * 1024.0);
  }

  IDXGIFactory4 *factory = nullptr;
  if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) && factory) {
    const std::string hint_low =
        gl_renderer_str ? asciiLower(gl_renderer_str) : std::string{};
    IDXGIAdapter3 *best_adapter = nullptr;
    SIZE_T best_dedicated = 0;
    std::string best_name;
    bool found_match = false;

    IDXGIAdapter1 *raw_adapter = nullptr;
    for (UINT idx = 0; factory->EnumAdapters1(idx, &raw_adapter) != DXGI_ERROR_NOT_FOUND; ++idx) {
      DXGI_ADAPTER_DESC1 desc{};
      if (SUCCEEDED(raw_adapter->GetDesc1(&desc)) &&
          (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0) {
        IDXGIAdapter3 *adapter3 = nullptr;
        if (SUCCEEDED(raw_adapter->QueryInterface(IID_PPV_ARGS(&adapter3))) && adapter3) {
          const std::string name = wideToUtf8(desc.Description);
          const std::string name_low = asciiLower(name);
          const bool matches_hint =
              (!hint_low.empty() &&
               (hint_low.find(name_low) != std::string::npos ||
                (name_low.find("9070") != std::string::npos &&
                 hint_low.find("9070") != std::string::npos)));
          const bool better =
              (!best_adapter) || (matches_hint && !found_match) ||
              (matches_hint == found_match && desc.DedicatedVideoMemory > best_dedicated);
          if (better) {
            if (best_adapter) best_adapter->Release();
            best_adapter = adapter3;
            best_dedicated = desc.DedicatedVideoMemory;
            best_name = name;
            found_match = matches_hint;
          } else {
            adapter3->Release();
          }
        }
      }
      raw_adapter->Release();
      raw_adapter = nullptr;
    }

    if (best_adapter) {
      mem.adapter_name = best_name;
      DXGI_QUERY_VIDEO_MEMORY_INFO vmi{};
      if (SUCCEEDED(best_adapter->QueryVideoMemoryInfo(
              0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &vmi))) {
        mem.vram_local_mb = static_cast<double>(vmi.CurrentUsage) / (1024.0 * 1024.0);
        mem.vram_budget_mb = static_cast<double>(vmi.Budget) / (1024.0 * 1024.0);
      }
      best_adapter->Release();
    }
    factory->Release();
  }
#else
  (void)gl_renderer_str;
#endif
  if (sprite_manager) {
    mem.atlas_layers = sprite_manager->getAtlasManager().getLayerCount();
    mem.atlas_allocated_layers =
        sprite_manager->getAtlasManager().getAllocatedLayerCount();
    mem.atlas_sprites = sprite_manager->getAtlasSpriteCount();
  }
  if (state) {
    mem.cached_chunks = state->chunk_cache.getCacheSize();
    mem.cached_instances = state->chunk_cache.getTotalSprites();
  }
  return mem;
}

BenchExtraReport runExtended10PercentBenchmarks(
    Domain::ChunkedMap &map, Services::ClientDataService &client_data,
    Services::SpriteManager &sprite_manager, Rendering::MapRenderer &renderer,
    Rendering::RenderState &state, Services::ViewSettings &settings,
    Domain::Position hotspot, int vw, int vh, const fs::path &golden_dir,
    bool save_light_golden, const char *gl_renderer_str) {
  BenchExtraReport report{};
  Rendering::GpuDevice *gpu_device = renderer.getGpuDevice();
  Rendering::GpuPipelineCache *pipelines = renderer.getPipelineCache();
  Rendering::GpuStagingRing *staging = renderer.getStagingRing();
  if (!gpu_device || !pipelines || !staging) {
    throw std::runtime_error("runExtended10PercentBenchmarks requires initialized SDL_GPU MapRenderer");
  }

  Rendering::AnimationTicks ticks{};
  auto setView = [&](float cx, float cy, float zoom, int floor) {
    settings.zoom = zoom;
    settings.current_floor = floor;
    renderer.setCameraPosition(cx, cy);
    renderer.setZoom(zoom);
    renderer.setFloor(floor);
    renderer.setLODMode(Rendering::LODPolicy::isLodActive(zoom));
  };

  auto getLastDrawCalls = [](const Rendering::MapRenderer &r) {
    return r.getSpriteBatch() ? r.getSpriteBatch()->getFrameDrawCallCount() : 0;
  };
  auto runLoop = [&](const std::string &id, const std::string &name, int count,
                     auto stepFn) {
    std::vector<double> times;
    std::vector<int> draws;
    times.reserve(count);
    draws.reserve(count);
    for (int i = 0; i < count; ++i) {
      stepFn(i);
      const auto s0 = Clock::now();
      renderMapFrameAndWait(*gpu_device, *staging, renderer, map, state, vw, vh, ticks);
      times.push_back(elapsedMs(s0, Clock::now()));
      draws.push_back(getLastDrawCalls(renderer));
    }
    const auto st = summarize(id, name, std::move(times), draws);
    printStats(st);
    report.scenarios.push_back(st);
  };

  // 1. 10% Zoom Cached vs Dynamic Painter's Algorithm Parity
  std::cout << "\n--- 10% Zoom Cached vs Dynamic Parity (1920x1080) ---\n";
  settings.show_all_floors = true; settings.show_shade = true;
  settings.show_creatures = true; settings.show_spawns = true;
  settings.show_tooltips = false; settings.map_lighting_enabled = false;
  settings.show_wall_outline = false;
  ticks.global_ms = 5000;

  ForceDynamicSelectionProvider force_dyn;
  std::vector<uint8_t> cached_rgba, dyn_rgba;
  for (int fl : {7, 5, 8}) {
    setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y), 0.10f, fl);
    renderer.setSelectionProvider(nullptr);
    renderMapFrameAndWait(*gpu_device, *staging, renderer, map, state, vw, vh, ticks);
    readTextureRgba(*gpu_device, renderer.getTexture(), vw, vh, cached_rgba);

    renderer.setSelectionProvider(&force_dyn);
    renderMapFrameAndWait(*gpu_device, *staging, renderer, map, state, vw, vh, ticks);
    readTextureRgba(*gpu_device, renderer.getTexture(), vw, vh, dyn_rgba);

    renderer.setSelectionProvider(nullptr);
    const auto [diff_pixels, max_delta] = compareRgba(cached_rgba, dyn_rgba);
    if (fl == 7) report.parity_10_f7_diff = diff_pixels;
    else if (fl == 5) report.parity_10_f5_diff = diff_pixels;
    else if (fl == 8) report.parity_10_f8_diff = diff_pixels;
    const size_t npix = cached_rgba.size() / 4;
    std::cout << "[PARITY 10%] floor=" << fl << " diff_pixels=" << diff_pixels
              << "/" << npix << " (" << std::fixed << std::setprecision(4)
              << (100.0 * diff_pixels / npix) << "%) max_delta=" << max_delta << "\n";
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
  setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y), 1.0f, 7);
  renderMapFrameAndWait(*gpu_device, *staging, renderer, map, state, vw, vh, ticks);
  readTextureRgba(*gpu_device, renderer.getTexture(), vw, vh, light_rgba);
  compareOrSaveGolden(golden_dir / "golden_light_100_f7.rgba",
                      "light 100% floor=7", light_rgba, save_light_golden);

  if (state.light_manager) state.light_manager->invalidateAll();
  setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y), 0.10f, 7);
  renderMapFrameAndWait(*gpu_device, *staging, renderer, map, state, vw, vh, ticks);
  readTextureRgba(*gpu_device, renderer.getTexture(), vw, vh, light_rgba);
  compareOrSaveGolden(golden_dir / "golden_light_10_f7.rgba",
                      "light 10% floor=7", light_rgba, save_light_golden);

  // 3. R7a-R7e: 10% Zoom Lighting Scenarios
  std::cout << "\n--- R7: 10% Zoom Lighting Scenarios (1920x1080) ---\n";
  if (state.light_manager) state.light_manager->invalidateAll();
  setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y), 0.10f, 7);
  auto t0 = Clock::now();
  renderMapFrameAndWait(*gpu_device, *staging, renderer, map, state, vw, vh, ticks);
  const double r7a_ms = elapsedMs(t0, Clock::now());
  std::cout << std::left << std::setw(42) << "R7a Cold 10% lighting (1st frame)"
            << " ms=" << std::fixed << std::setprecision(3) << r7a_ms
            << " draws=" << getLastDrawCalls(renderer) << "\n";
  report.scenarios.push_back(BenchScenarioResult{
      .id = "R7a", .name = "R7a Cold 10% lighting (1st frame)",
      .avg_ms = r7a_ms, .p95_ms = r7a_ms, .max_ms = r7a_ms,
      .fps = r7a_ms > 0.0 ? 1000.0 / r7a_ms : 0.0,
      .avg_draws = static_cast<double>(getLastDrawCalls(renderer)),
      .total_ms = r7a_ms,
  });

  runLoop("R7b", "R7b Steady 10% lighting (60 frames)", 60, [&](int) {});
  const std::vector<int> seq10 = {7, 6, 5, 4, 5, 6, 7, 8, 9, 10, 9, 8, 7};
  runLoop("R7c", "R7c Rapid Floor Switch 10% lighting", 26, [&](int i) {
    setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y), 0.10f,
            seq10[i % seq10.size()]);
  });
  runLoop("R7d", "R7d Fast Pan 10% lighting (50 frames)", 50, [&](int i) {
    setView(static_cast<float>(hotspot.x - 200 + i * 8),
            static_cast<float>(hotspot.y - 100 + i * 4), 0.10f, 7);
  });
  runLoop("R7e", "R7e Zoom Wheel 10%<->50% lighting", 40, [&](int i) {
    const float phase = 0.5f - 0.5f * std::cos(static_cast<float>(i) * 3.14159265f / 10.0f);
    setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y),
            0.10f + phase * 0.40f, 7);
  });

  // 4. R8a-R8d: 10% Zoom Brush Drag Stroke Scenarios
  std::cout << "\n--- R8: 10% Zoom Brush Drag Strokes (1920x1080) ---\n";
  const uint16_t raw_id = findGroundItemId(map, client_data, hotspot);
  const uint16_t alt_ground_id = findAlternateGroundItemId(client_data, raw_id);
  Brushes::BrushRegistry registry;
  registry.setClientDataService(&client_data);
  Services::BrushSettingsService brush_settings;
  brush_settings.setBrushShape(Services::BrushShape::Square);
  brush_settings.setExactBrushSize(false);
  brush_settings.setStandardSize(2);
  Domain::History::HistoryManager history;
  Brushes::BrushController controller;
  controller.setBrushRegistry(&registry);
  controller.setBrushSettingsService(&brush_settings);
  controller.initialize(&map, &history, &client_data);
  controller.setTilesMutatedCallback([&state](const std::vector<Domain::Position> &positions) {
    if (!positions.empty()) state.invalidateTiles(positions);
  });

  if (raw_id != 0) {
    auto *raw_brush = registry.getOrCreateRAWBrush(alt_ground_id);
    auto bench_ground = std::make_unique<Brushes::GroundBrush>("BenchGround", alt_ground_id, registry);
    bench_ground->addGroundItem(alt_ground_id, 100);
    auto *ground_brush = bench_ground.get();
    registry.addBrush(std::move(bench_ground));

    auto runStrokeBench = [&](const std::string &id, const std::string &name,
                              Brushes::IBrush *brush, int steps, int stride, bool lighting) {
      settings.map_lighting_enabled = lighting;
      settings.map_server_light_intensity = 96;
      settings.map_server_light_color = 215;
      settings.map_client_ambient_percent = 0;
      settings.show_wall_outline = false;
      setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y), 0.10f, 7);
      renderMapFrameAndWait(*gpu_device, *staging, renderer, map, state, vw, vh, ticks);

      ::TestHarness::setTestBrush(controller, brush);
      controller.beginStroke(0, false);

      std::vector<double> times;
      std::vector<int> draws;
      times.reserve(steps); draws.reserve(steps);

      for (int i = 0; i < steps; ++i) {
        ticks.global_ms += 150;
        const Domain::Position p(hotspot.x - 40 + i * stride, hotspot.y + (i % 3) * 2, 7);
        const auto s0 = Clock::now();
        controller.continueStroke(p);
        if (!controller.usesPreciseMutationNotifications()) state.invalidateAll();
        renderMapFrameAndWait(*gpu_device, *staging, renderer, map, state, vw, vh, ticks);
        times.push_back(elapsedMs(s0, Clock::now()));
        draws.push_back(getLastDrawCalls(renderer));
      }

      controller.endStroke();
      const auto st = summarize(id, name, std::move(times), draws);
      printStats(st);
      report.scenarios.push_back(st);

      history.undo(&map, &client_data.getItemDefinitionStore(), nullptr);
      state.invalidateAll();
    };

    runStrokeBench("R8a", "R8a Drag 10% RAW (40 steps, no light)", raw_brush, 40, 1, false);
    runStrokeBench("R8b", "R8b Drag 10% Ground 5x5 (30x4 tiles)", ground_brush, 30, 4, false);
    runStrokeBench("R8c", "R8c Drag 10% RAW + Light ON (20 steps)", raw_brush, 20, 1, true);
    runStrokeBench("R8d", "R8d Drag 10% Ground 5x5 + Light ON", ground_brush, 20, 4, true);
  } else {
    std::cout << "[WARN] No ground item ID found for R8 benchmarks\n";
  }

  // 5. R9: patchSpriteId animated tiles (100% zoom)
  std::cout << "\n--- R9-R12: Animation, Dynamic Preview+Silhouette, Streaming & Memory ---\n";
  settings.map_lighting_enabled = false;
  settings.show_wall_outline = false;
  settings.animate_items = true;
  settings.animate_creatures = true;
  setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y), 1.0f, 7);
  renderMapFrameAndWait(*gpu_device, *staging, renderer, map, state, vw, vh, ticks);
  runLoop("R9", "R9 Animated patchSpriteId 100% (60f)", 60, [&](int i) {
    ticks = Rendering::AnimationTicks::calculate(5000 + static_cast<int64_t>(i) * 200,
                                                 5000 + static_cast<int64_t>(i) * 200);
  });

  // 6. R10: Dynamic brush preview + silhouette SDF overlay (100% zoom)
  {
    Services::Preview::PreviewService preview_svc;
    if (const auto *brush = registry.getBrushById(alt_ground_id ? alt_ground_id : raw_id)) {
      preview_svc.setProvider(
          std::make_unique<Services::Preview::AutoborderBrushPreviewProvider>(
              brush, &brush_settings, &map, &registry, &client_data));
    }
    Services::Preview::PreviewTileOverrideProvider override_prov;
    Rendering::SilhouetteOverlayRenderer sil_renderer;
    (void)sil_renderer.initialize(*gpu_device, *pipelines);

    std::vector<uint8_t> mask_bytes(160u * 160u, 0u);
    for (int y = 8; y < 152; ++y) {
      for (int x = 8; x < 152; ++x) {
        uint8_t b = AppLogic::UnifiedMaskData::kBitVisible;
        if (y == 8) b |= AppLogic::UnifiedMaskData::kBitEdgeTop;
        if (y == 151) b |= AppLogic::UnifiedMaskData::kBitEdgeBot;
        if (x == 8) b |= AppLogic::UnifiedMaskData::kBitEdgeLeft;
        if (x == 151) b |= AppLogic::UnifiedMaskData::kBitEdgeRight;
        mask_bytes[static_cast<size_t>(y) * 160u + x] = b;
      }
    }
    Rendering::SilhouetteMaskTexture mask_tex;

    std::vector<double> times;
    std::vector<int> draws;
    times.reserve(40); draws.reserve(40);
    setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y), 1.0f, 7);
    for (int i = 0; i < 40; ++i) {
      const Domain::Position cursor(hotspot.x - 10 + (i % 20), hotspot.y - 5 + (i / 10), 7);
      const auto s0 = Clock::now();
      if (preview_svc.hasPreview()) {
        preview_svc.updateCursor(cursor);
        preview_svc.prepare();
        const auto &ptiles = preview_svc.getPreviewTiles();
        override_prov.rebuild(map, &client_data, ptiles, cursor, true,
                              preview_svc.getContentRevision(), 1u,
                              static_cast<uint64_t>(i + 1));
      }
      renderer.setTileOverrideProvider(override_prov.isActive() ? &override_prov : nullptr);
      staging->reset();
      if (!staging->mapBatch(true)) throw std::runtime_error("R10 mapBatch failed");
      SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(gpu_device->handle());
      Rendering::GpuFrameContext frame_ctx;
      frame_ctx.beginFrame(gpu_device->handle(), cmd, staging);
      renderer.render(frame_ctx, map, state, vw, vh, ticks);
      (void)mask_tex.uploadMask(frame_ctx, 160, 160, mask_bytes.data(), 1u);
      (void)frame_ctx.flushPendingOverlayUploads();
      frame_ctx.endFrame();

      if (sil_renderer.isInitialized() && mask_tex.hasMask() &&
          renderer.getRenderTarget().isValid()) {
        const SDL_GPUColorTargetInfo ct = renderer.getRenderTarget().makeLoadColorTargetInfo();
        if (SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cmd, &ct, 1u, nullptr)) {
          Rendering::SilhouetteDrawParams dp{};
          dp.quad_screen_px = {880.0f, 460.0f, 1040.0f, 620.0f};
          dp.display_pos_px = {0.0f, 0.0f};
          dp.display_size_px = {static_cast<float>(vw), static_cast<float>(vh)};
          dp.fb_scale = {1.0f, 1.0f};
          dp.fb_size_px = {vw, vh};
          dp.scissor_screen_px = {0, 0, vw, vh};
          dp.mask_origin_screen_px = {880.0f, 460.0f};
          dp.wash_color = {0.2f, 0.7f, 1.0f, 0.20f};
          dp.halo_color = {0.0f, 0.0f, 0.0f, 0.80f};
          dp.core_color = {0.45f, 0.92f, 1.0f, 0.96f};
          sil_renderer.draw(cmd, rp, renderer.getRenderTarget().format(), mask_tex, dp);
          SDL_EndGPURenderPass(rp);
        }
      }
      staging->unmapAll();
      submitAndWait(*gpu_device, cmd);
      times.push_back(elapsedMs(s0, Clock::now()));
      draws.push_back(getLastDrawCalls(renderer) + 1);
    }
    renderer.setTileOverrideProvider(nullptr);
    mask_tex.shutdown();
    sil_renderer.shutdown();
    const auto st = summarize("R10", "R10 Dynamic Preview + Silhouette (40f)",
                              std::move(times), draws);
    printStats(st);
    report.scenarios.push_back(st);
  }

  // 7. R11: Cold atlas streaming & layer growth
  {
    Services::SpriteManager cold_sm(client_data.getSpriteSource(), true);
    cold_sm.setGpuDevice(gpu_device);
    cold_sm.initializeAsync(Config::Performance::SPRITE_LOADER_THREADS);
    Rendering::MapRenderer cold_renderer(&client_data, &cold_sm);
    (void)cold_renderer.initialize(*gpu_device, *pipelines, *staging);
    Services::ViewSettings cold_vs = settings;
    cold_vs.map_lighting_enabled = false; cold_vs.show_wall_outline = false;
    cold_vs.zoom = 0.25f; cold_vs.current_floor = 7;
    cold_renderer.setViewSettings(&cold_vs);
    cold_renderer.setCameraPosition(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y));
    cold_renderer.setZoom(0.25f); cold_renderer.setFloor(7);
    cold_renderer.setLODMode(Rendering::LODPolicy::isLodActive(0.25f));
    Rendering::RenderState cold_state(&client_data);

    std::vector<double> times;
    std::vector<int> draws;
    for (int iter = 0, idle = 0; iter < 500; ++iter) {
      const float dx = static_cast<float>((iter % 5) * 40 - 80);
      cold_renderer.setCameraPosition(static_cast<float>(hotspot.x) + dx,
                                      static_cast<float>(hotspot.y));
      const auto s0 = Clock::now();
      renderMapFrameAndWait(*gpu_device, *staging, cold_renderer, map, cold_state, vw, vh, ticks);
      const size_t uploaded = cold_sm.processAsyncLoads();
      if (uploaded > 0) (void)gpu_device->waitForIdle();
      times.push_back(elapsedMs(s0, Clock::now()));
      draws.push_back(getLastDrawCalls(cold_renderer));
      idle = (uploaded == 0) ? (idle + 1) : 0;
      if (iter >= 6 && idle >= 16) break;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    auto st = summarize("R11", "R11 Cold Atlas Streaming & Growth",
                        std::move(times), draws);
    st.atlas_layers = cold_sm.getAtlasManager().getLayerCount();
    st.atlas_sprites = cold_sm.getAtlasSpriteCount();
    std::cout << std::left << std::setw(42) << st.name << " total=" << std::fixed
              << std::setprecision(1) << st.total_ms << " ms max=" << std::setprecision(3)
              << st.max_ms << " ms >33ms=" << st.frames_over_33ms
              << " sprites=" << st.atlas_sprites << " layers=" << st.atlas_layers << "\n";
    report.scenarios.push_back(st);
    cold_state.releaseGpuResources();
    cold_renderer.releaseGpuResources();
    cold_sm.shutdownGpu();
  }

  // 8. R12: Thais loaded VRAM + RAM memory report
  setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y), 1.0f, 7);
  renderMapFrameAndWait(*gpu_device, *staging, renderer, map, state, vw, vh, ticks);
  report.memory = queryHostMemoryReport(gl_renderer_str, &sprite_manager, &state);
  std::cout << std::left << std::setw(42) << "R12 Thais VRAM + RAM Report"
            << " adapter=\"" << report.memory.adapter_name << "\""
            << " vram=" << std::fixed << std::setprecision(1)
            << report.memory.vram_local_mb << " MB"
            << " ws=" << report.memory.working_set_mb << " MB"
            << " peak=" << report.memory.peak_working_set_mb << " MB"
            << " layers=" << report.memory.atlas_layers << "/"
            << report.memory.atlas_allocated_layers
            << " sprites=" << report.memory.atlas_sprites << "\n";
  report.scenarios.push_back(BenchScenarioResult{
      .id = "R12", .name = "R12 Thais VRAM + RAM Report",
      .atlas_layers = report.memory.atlas_layers,
      .atlas_sprites = report.memory.atlas_sprites,
  });

  return report;
}

} // namespace MapEditor
