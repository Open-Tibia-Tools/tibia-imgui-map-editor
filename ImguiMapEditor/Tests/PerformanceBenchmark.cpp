#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/ItemDefinitionStore.h"
#include "IO/HouseXmlReader.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/SpawnXmlReader.h"
#include "IO/ZonesXmlReader.h"
#include "PerformanceBenchmarkExtra.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/TileInstance.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuHandles.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuReadback.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Resources/AtlasManager.h"
#include "Rendering/Resources/SpriteAtlasLUT.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/ChunkSpriteCache.h"
#include "Rendering/Visibility/LODPolicy.h"
#include "Services/ClientDataService.h"
#include "Services/StoragePaths.h"
#include "Services/ViewSettings.h"
#include "Tests/LocalAssetsFixture.h"
#include "Utils/PathUtf8.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <numeric>
#include <stdexcept>
#include <string>
#include <string_view>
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
#include <psapi.h>
#endif

namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using namespace MapEditor;

double elapsedMs(Clock::time_point t0, Clock::time_point t1) {
  return std::chrono::duration<double, std::milli>(t1 - t0).count();
}

std::string normalizeDriverArg(std::string_view arg) {
  if (arg.empty() || arg == "auto") return {};
  if (arg == "d3d12" || arg == "direct3d12") return "direct3d12";
  if (arg == "vulkan") return "vulkan";
  return std::string(arg);
}

std::pair<double, double> getWorkingSetMB() {
#ifdef _WIN32
  PROCESS_MEMORY_COUNTERS pmc{};
  if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
    return {static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0),
            static_cast<double>(pmc.PeakWorkingSetSize) / (1024.0 * 1024.0)};
  }
#endif
  return {0.0, 0.0};
}

constexpr double kFrameBudget16Ms = 1000.0 / 60.0;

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
    if (ms > kFrameBudget16Ms) ++st.frames_over_16ms;
    if (ms > 33.0) ++st.frames_over_33ms;
  }
  std::sort(samples.begin(), samples.end());
  auto percentile = [&samples](double q) {
    const size_t idx =
        static_cast<size_t>(std::floor(q * static_cast<double>(samples.size() - 1)));
    return samples[std::min(idx, samples.size() - 1)];
  };
  st.p50_ms = percentile(0.50);
  st.p95_ms = percentile(0.95);
  st.p99_ms = percentile(0.99);
  st.max_ms = samples.back();
  if (!draws.empty()) {
    st.avg_draws = std::accumulate(draws.begin(), draws.end(), 0.0) / draws.size();
  }
  return st;
}

void printStats(const BenchScenarioResult &st) {
  std::cout << std::left << std::setw(48) << st.name
            << " avg=" << std::fixed << std::setprecision(3) << std::setw(8) << st.avg_ms << " ms"
            << " p50=" << std::setw(8) << st.p50_ms << " ms"
            << " p95=" << std::setw(8) << st.p95_ms << " ms"
            << " p99=" << std::setw(8) << st.p99_ms << " ms"
            << " max=" << std::setw(8) << st.max_ms << " ms"
            << " fps=" << std::setprecision(1) << std::setw(7) << st.fps
            << " >16ms=" << std::setw(3) << st.frames_over_16ms
            << " >33ms=" << std::setw(3) << st.frames_over_33ms
            << " draws=" << std::setprecision(1) << st.avg_draws << "\n";
}

struct GpuBenchContext {
  Rendering::GpuDevice device;
  Rendering::GpuPipelineCache pipelines;
  Rendering::GpuStagingRing staging;
  std::string driver_name;
  bool video_initialized_ = false, log_hook_installed_ = false;
  SDL_LogOutputFunction prev_log_fn_ = nullptr;
  void *prev_log_userdata_ = nullptr;
  SDL_LogPriority prev_gpu_priority_ = SDL_LOG_PRIORITY_INFO;
  mutable std::mutex log_mutex_;
  std::vector<std::string> validation_messages_;

  GpuBenchContext(bool debug_gpu, std::string driver_arg, const fs::path &shader_dir) {
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
      throw std::runtime_error(std::string("SDL_InitSubSystem(VIDEO) failed: ") + SDL_GetError());
    video_initialized_ = true;
    SDL_GetLogOutputFunction(&prev_log_fn_, &prev_log_userdata_);
    prev_gpu_priority_ = SDL_GetLogPriority(SDL_LOG_CATEGORY_GPU);
    SDL_SetLogPriority(SDL_LOG_CATEGORY_GPU, SDL_LOG_PRIORITY_INFO);
    SDL_SetLogOutputFunction(&GpuBenchContext::logHook, this);
    log_hook_installed_ = true;
    const Rendering::GpuDevice::Options opts{
        .debug_mode = debug_gpu, .driver_name = std::move(driver_arg)};
    if (!device.initialize(opts)) { shutdown(); throw std::runtime_error(std::string("GpuDevice::initialize failed: ") + SDL_GetError()); }
    if (!pipelines.initialize(device.handle(), shader_dir)) { shutdown(); throw std::runtime_error("GpuPipelineCache::initialize failed"); }
    if (!staging.initialize(device.handle())) { shutdown(); throw std::runtime_error("GpuStagingRing::initialize failed"); }
    driver_name = std::string(device.getDriverName());
  }
  ~GpuBenchContext() { shutdown(); }
  GpuBenchContext(const GpuBenchContext &) = delete;
  GpuBenchContext &operator=(const GpuBenchContext &) = delete;

  void shutdown() noexcept {
    if (device.isValid()) (void)device.waitForIdle();
    staging.shutdown(); pipelines.shutdown(); device.shutdown();
    if (log_hook_installed_) {
      SDL_SetLogOutputFunction(prev_log_fn_, prev_log_userdata_);
      SDL_SetLogPriority(SDL_LOG_CATEGORY_GPU, prev_gpu_priority_);
      log_hook_installed_ = false;
    }
    if (video_initialized_) { SDL_QuitSubSystem(SDL_INIT_VIDEO); video_initialized_ = false; }
  }

  void renderMapFrameAndWait(Rendering::MapRenderer &renderer, const Domain::ChunkedMap &map,
                             Rendering::RenderState &state, int vw, int vh,
                             const Rendering::AnimationTicks &ticks) {
    staging.reset();
    if (!staging.mapBatch(true)) throw std::runtime_error("GpuStagingRing::mapBatch failed");
    SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(device.handle());
    if (!cmd) { staging.unmapAll(); throw std::runtime_error(std::string("SDL_AcquireGPUCommandBuffer failed: ") + SDL_GetError()); }
    Rendering::GpuFrameContext frame_ctx;
    frame_ctx.beginFrame(device.handle(), cmd, &staging);
    renderer.render(frame_ctx, map, state, vw, vh, ticks);
    frame_ctx.endFrame();
    staging.unmapAll();
    Rendering::GpuFence fence(device.handle(), SDL_SubmitGPUCommandBufferAndAcquireFence(cmd));
    SDL_GPUFence *raw = fence.get();
    if (!raw || !SDL_WaitForGPUFences(device.handle(), true, &raw, 1u))
      throw std::runtime_error(std::string("SDL_WaitForGPUFences failed: ") + SDL_GetError());
  }

  void assertNoValidationErrors() const {
    std::lock_guard<std::mutex> lock(log_mutex_);
    if (validation_messages_.empty()) return;
    std::string joined = "SDL_GPU validation errors (" + std::to_string(validation_messages_.size()) + "):\n";
    for (const auto &msg : validation_messages_) joined += "  " + msg + "\n";
    throw std::runtime_error(joined);
  }

private:
  static void SDLCALL logHook(void *userdata, int category, SDL_LogPriority priority, const char *msg) {
    if (auto *self = static_cast<GpuBenchContext *>(userdata)) self->onLog(category, priority, msg);
  }
  void onLog(int category, SDL_LogPriority priority, const char *msg) noexcept {
    if (prev_log_fn_) prev_log_fn_(prev_log_userdata_, category, priority, msg);
    if (category != SDL_LOG_CATEGORY_GPU || !msg) return;
    const std::string_view sv(msg);
    bool issue = (priority >= SDL_LOG_PRIORITY_ERROR);
    if (!issue && priority == SDL_LOG_PRIORITY_WARN && sv.find("WinPixEventRuntime.dll") == std::string_view::npos) {
      issue = sv.find("validation") != std::string_view::npos || sv.find("Validation") != std::string_view::npos ||
              sv.find("D3D12") != std::string_view::npos || sv.find("VUID-") != std::string_view::npos ||
              sv.find("ERROR") != std::string_view::npos || sv.find("WARNING") != std::string_view::npos ||
              sv.find("SDL_GPU") != std::string_view::npos || sv.find("GPU") != std::string_view::npos;
    }
    if (!issue) return;
    try { std::lock_guard<std::mutex> lock(log_mutex_); validation_messages_.push_back(msg); } catch (...) {}
  }
};

uint64_t hashBytes(const std::vector<uint8_t> &buf) {
  uint64_t h = 14695981039346656037ULL;
  for (uint8_t b : buf) {
    h ^= b;
    h *= 1099511628211ULL;
  }
  return h;
}

void readTextureRgba(Rendering::GpuDevice &device, SDL_GPUTexture *tex, int w, int h,
                     std::vector<uint8_t> &out) {
  if (!Rendering::GpuReadback::downloadTextureRgba(
          device, tex, static_cast<uint32_t>(w), static_cast<uint32_t>(h), out)) {
    throw std::runtime_error("GpuReadback::downloadTextureRgba failed");
  }
}

void compareOrSaveGolden(const fs::path &path, const std::string &label,
                         const std::vector<uint8_t> &rgba, bool save_golden) {
  const uint64_t h = hashBytes(rgba);
  if (save_golden) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(rgba.data()), static_cast<std::streamsize>(rgba.size()));
    std::cout << "[GOLDEN SAVED] " << label << " hash=0x" << std::hex << h << std::dec << "\n";
    return;
  }
  if (!fs::exists(path)) {
    std::cout << "[GOLDEN] " << label << " hash=0x" << std::hex << h << std::dec << " (no ref)\n";
    return;
  }
  std::ifstream in(path, std::ios::binary);
  std::vector<uint8_t> ref(rgba.size());
  in.read(reinterpret_cast<char *>(ref.data()), static_cast<std::streamsize>(ref.size()));
  size_t diff_pixels = 0;
  int max_delta = 0;
  const size_t npix = rgba.size() / 4;
  for (size_t i = 0; i < npix; ++i) {
    int md = std::max({std::abs(int(rgba[i * 4 + 0]) - int(ref[i * 4 + 0])),
                       std::abs(int(rgba[i * 4 + 1]) - int(ref[i * 4 + 1])),
                       std::abs(int(rgba[i * 4 + 2]) - int(ref[i * 4 + 2])),
                       std::abs(int(rgba[i * 4 + 3]) - int(ref[i * 4 + 3]))});
    if (md > 0) {
      diff_pixels++;
      max_delta = std::max(max_delta, md);
    }
  }
  std::cout << "[GOLDEN CHECK] " << label << " hash=0x" << std::hex << h << std::dec
            << " diff_pixels=" << diff_pixels << "/" << npix << " (" << std::fixed
            << std::setprecision(4) << (100.0 * diff_pixels / npix) << "%) max_delta="
            << max_delta << "\n";
}

void drainAsyncSprites(GpuBenchContext &gpu, Services::SpriteManager &sm,
                       Rendering::MapRenderer &renderer, const Domain::ChunkedMap &map,
                       Rendering::RenderState &state, int vw, int vh,
                       const Rendering::AnimationTicks &ticks) {
  for (int iter = 0, idle = 0; iter < 500; ++iter) {
    gpu.renderMapFrameAndWait(renderer, map, state, vw, vh, ticks);
    idle = (sm.processAsyncLoads() == 0) ? (idle + 1) : 0;
    if (idle >= 16) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  gpu.renderMapFrameAndWait(renderer, map, state, vw, vh, ticks);
}

Domain::Position findDenseHotspot(const Domain::ChunkedMap &map) {
  Domain::Position best(32369, 32241, 7);
  size_t best_score = 0;
  std::vector<Domain::Chunk *> buf;
  for (const auto &town : map.getTowns()) {
    size_t score = 0;
    for (int16_t z = 0; z <= 10; ++z) {
      buf.clear();
      map.getVisibleChunks(town.temple_position.x - 64, town.temple_position.y - 64,
                           town.temple_position.x + 64, town.temple_position.y + 64, z, buf);
      for (const auto *c : buf) score += static_cast<size_t>(c->getNonEmptyCount());
    }
    if (score > best_score) {
      best_score = score;
      best = Domain::Position(town.temple_position.x, town.temple_position.y, 7);
    }
  }
  return best;
}

fs::path resolveDefaultDataDir() {
  auto env_path = TestSupport::LocalAssets::resolveEnvPath("TME_TEST_DATA_DIR");
  if (!env_path.has_value()) {
    env_path = TestSupport::LocalAssets::resolveEnvPath(
        TestSupport::LocalAssets::kEnvVarName);
  }
  if (!env_path.has_value()) {
    return {};
  }
  const fs::path &p = *env_path;
  std::error_code ec;
  if (fs::exists(p / "world.otbm", ec)) return p;
  if (fs::exists(p / "tibia-client-15.25.0a00a0" / "world.otbm", ec)) {
    return p / "tibia-client-15.25.0a00a0";
  }
  return p;
}

} // namespace

int main(int argc, char **argv) {
  try {
  spdlog::set_level(spdlog::level::warn);
  fs::path test_dir = resolveDefaultDataDir();
  bool save_golden = false, save_light_golden = false, only_anim = false;
  fs::path golden_dir = fs::current_path() / "golden_ref";
  fs::path json_out_path;
  std::string backend = "sdl_gpu";
  std::string driver_arg;
  bool debug_gpu = false;

  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--save-golden") save_golden = true;
    else if (arg == "--save-light-golden") save_light_golden = true;
    else if (arg == "--only-anim") only_anim = true;
    else if (arg == "--dir" && i + 1 < argc) test_dir = Utils::toUtf8Path(argv[++i]);
    else if (arg == "--golden-dir" && i + 1 < argc) golden_dir = Utils::toUtf8Path(argv[++i]);
    else if (arg == "--json-out" && i + 1 < argc) json_out_path = Utils::toUtf8Path(argv[++i]);
    else if (arg == "--backend" && i + 1 < argc) backend = argv[++i];
    else if (arg == "--driver" && i + 1 < argc) driver_arg = argv[++i];
    else if (arg == "--debug-gpu" && i + 1 < argc) debug_gpu = (std::stoi(argv[++i]) != 0);
  }

  std::error_code ec;
  if (test_dir.empty() || !fs::exists(test_dir / "world.otbm", ec)) {
    std::cerr << "Missing world.otbm (set TME_TESTY_DIR / TME_TEST_DATA_DIR or pass --dir; got '"
              << Utils::fromUtf8Path(test_dir) << "') (skip exit 77)\n";
    return TestSupport::LocalAssets::kSkipReturnCode;
  }
  fs::create_directories(golden_dir, ec);

  const fs::path shader_dir = Services::StoragePaths{}.findBundledShadersDir();
  GpuBenchContext gpu(debug_gpu, normalizeDriverArg(driver_arg), shader_dir);
  std::cout << "=== Tibia ImGui Map Editor Performance Benchmark (" << backend << ") ===\n";
  std::cout << "SDL_GPU driver: " << gpu.driver_name << " | Debug: " << (debug_gpu ? 1 : 0) << "\n";
  auto [ws0, pk0] = getWorkingSetMB();
  std::cout << "Dataset: " << Utils::fromUtf8Path(test_dir) << " | Initial WS: " << std::fixed
            << std::setprecision(1) << ws0 << " MB\n\n";

  // 1. Client 15.25 Protobuf Load
  Services::ClientDataService client_data;
  Domain::ClientVersion cv;
  cv.setVersion(1525);
  cv.setClientPath(test_dir);
  auto t0 = Clock::now();
  auto cd_res = client_data.load(test_dir, {}, cv, Domain::ItemDataSource::Protobuf, nullptr, true);
  auto t1 = Clock::now();
  if (!cd_res.success) {
    std::cerr << "ClientDataService::load failed: " << cd_res.error << "\n";
    return 1;
  }
  const double client_ms = elapsedMs(t0, t1);
  auto [ws1, pk1] = getWorkingSetMB();
  std::cout << "[1] Client 15.25 Protobuf Load: " << std::setprecision(2) << client_ms
            << " ms | items=" << cd_res.item_count << " outfits=" << cd_res.outfit_count
            << " sprites=" << cd_res.sprite_count << " | WS=" << std::setprecision(1) << ws1 << " MB\n";

  // 1b. Bundled 1525-CrystalServer mounts and creatures
  const fs::path bundled_data = Services::StoragePaths{}.getBundledDataDir();
  size_t loaded_mounts = 0;
  size_t loaded_monsters = 0;
  size_t loaded_npcs = 0;
  t0 = Clock::now();
  const fs::path mounts_xml = bundled_data / "mounts.xml";
  if (fs::exists(mounts_xml, ec)) {
    if (client_data.loadMountData(mounts_xml)) {
      loaded_mounts = client_data.getMounts().size();
    }
  }
  const fs::path monsters_xml =
      bundled_data / "1525-CrystalServer" / "creatures" / "monsters.xml";
  if (fs::exists(monsters_xml, ec)) {
    std::vector<const Domain::CreatureType *> loaded;
    if (client_data.loadCreatureData(monsters_xml, &loaded)) {
      loaded_monsters = loaded.size();
    }
  }
  const fs::path npcs_xml =
      bundled_data / "1525-CrystalServer" / "creatures" / "npcs.xml";
  if (fs::exists(npcs_xml, ec)) {
    std::vector<const Domain::CreatureType *> loaded;
    if (client_data.loadCreatureData(npcs_xml, &loaded)) {
      loaded_npcs = loaded.size();
    }
  }
  t1 = Clock::now();
  const double creatures_ms = elapsedMs(t0, t1);
  size_t total_npc_count = 0;
  for (const auto &c : client_data.getCreatures()) {
    if (c && c->is_npc) ++total_npc_count;
  }
  std::cout << "[1b] Bundled Mounts/Creatures Load: " << std::setprecision(2)
            << creatures_ms << " ms | mounts=" << loaded_mounts
            << " monsters=" << loaded_monsters << " npcs=" << loaded_npcs
            << " (registry_npcs=" << total_npc_count << ")\n";

  // 2. OTBM Load
  const fs::path otbm_path = test_dir / "world.otbm";
  const double otbm_mb = static_cast<double>(fs::file_size(otbm_path)) / (1024.0 * 1024.0);
  t0 = Clock::now();
  auto otbm_res = IO::OtbmReader::read(otbm_path, &client_data.getItemDefinitionStore());
  t1 = Clock::now();
  if (!otbm_res.success || !otbm_res.map) {
    std::cerr << "OtbmReader::read failed: " << otbm_res.error << "\n";
    return 1;
  }
  const double otbm_ms = elapsedMs(t0, t1);
  auto &map = *otbm_res.map;
  auto [ws2, pk2] = getWorkingSetMB();
  std::cout << "[2] OTBM Load (" << std::setprecision(1) << otbm_mb << " MB): "
            << std::setprecision(2) << otbm_ms << " ms (" << std::setprecision(1)
            << (otbm_mb / (otbm_ms / 1000.0)) << " MB/s) | tiles=" << otbm_res.tile_count
            << " items=" << otbm_res.item_count << " | WS=" << ws2 << " MB (Peak " << pk2 << " MB)\n";

  t0 = Clock::now();
  if (fs::exists(test_dir / "world-monster.xml"))
    IO::SpawnXmlReader::read(test_dir / "world-monster.xml", map, IO::SpawnKindFilter::MonstersOnly);
  if (fs::exists(test_dir / "world-npc.xml"))
    IO::SpawnXmlReader::read(test_dir / "world-npc.xml", map, IO::SpawnKindFilter::NpcsOnly);
  if (fs::exists(test_dir / "world-house.xml"))
    IO::HouseXmlReader::read(test_dir / "world-house.xml", map);
  if (fs::exists(test_dir / "world-zones.xml"))
    IO::ZonesXmlReader::read(test_dir / "world-zones.xml", map);
  t1 = Clock::now();
  const double sidecars_ms = elapsedMs(t0, t1);
  auto [ws2b, pk2b] = getWorkingSetMB();
  std::cout << "[2b] Sidecars XML Load: " << std::setprecision(2) << sidecars_ms
            << " ms | WS=" << std::setprecision(1) << ws2b << " MB\n\n";

  // 3. Data Structure Microbenchmarks
  double item_lookup_ns = 0.0;
  double get_tile_ns = 0.0;
  double get_chunks_us = 0.0;
  double async_sprites_per_s = 0.0;
  double atlas_get_region_ns = 0.0;
  const Domain::Position hotspot = findDenseHotspot(map);
  if (!only_anim) {
    std::cout << "Dense Hotspot: (" << hotspot.x << ", " << hotspot.y << ", " << hotspot.z << ")\n";
    std::vector<uint32_t> sids;
    for (const auto &it : client_data.getItemTypes())
      if (it.server_id > 0) sids.push_back(it.server_id);
    {
      const auto &store = client_data.getItemDefinitionStore();
      volatile uintptr_t sink = 0;
      constexpr int N = 5'000'000;
      t0 = Clock::now();
      for (int i = 0; i < N; ++i)
        sink ^= reinterpret_cast<uintptr_t>(store.getItemTypeByServerId(sids[static_cast<size_t>(i) % sids.size()]));
      t1 = Clock::now();
      double ms = elapsedMs(t0, t1);
      item_lookup_ns = ms * 1e6 / N;
      std::cout << "[3a] ItemDefinitionStore::getByServerId (5M): " << std::setprecision(2) << ms
                << " ms (" << item_lookup_ns << " ns/op) sink=" << (sink & 1) << "\n";
    }
    {
      volatile uintptr_t sink = 0;
      constexpr int N = 2'000'000;
      t0 = Clock::now();
      for (int i = 0; i < N; ++i)
        sink ^= reinterpret_cast<uintptr_t>(map.getTile(hotspot.x + ((i & 255) - 128), hotspot.y + (((i >> 8) & 255) - 128), 7));
      t1 = Clock::now();
      double ms = elapsedMs(t0, t1);
      get_tile_ns = ms * 1e6 / N;
      std::cout << "[3b] ChunkedMap::getTile (2M):                " << std::setprecision(2) << ms
                << " ms (" << get_tile_ns << " ns/op) sink=" << (sink & 1) << "\n";
    }
    {
      std::vector<Domain::Chunk *> buf;
      size_t total_chunks = 0;
      constexpr int N = 10'000;
      t0 = Clock::now();
      for (int i = 0; i < N; ++i) {
        buf.clear();
        map.getVisibleChunks(hotspot.x - 300, hotspot.y - 170, hotspot.x + 300, hotspot.y + 170, 7, buf);
        total_chunks += buf.size();
      }
      t1 = Clock::now();
      double ms = elapsedMs(t0, t1);
      get_chunks_us = ms * 1000.0 / N;
      std::cout << "[3c] ChunkedMap::getVisibleChunks 10% (10k):  " << std::setprecision(2) << ms
                << " ms (" << get_chunks_us << " us/query, avg " << (total_chunks / N) << " chunks)\n";
    }
  }

  // 4. Async Sprite Decode + Staging + LUT Benchmark
  Services::SpriteManager sprite_manager(client_data.getSpriteSource(), true);
  sprite_manager.setGpuDevice(&gpu.device);
  sprite_manager.initializeAsync(Config::Performance::SPRITE_LOADER_THREADS);
  if (!only_anim) {
    std::vector<uint32_t> region_sprites;
    {
      std::vector<Domain::Chunk *> buf;
      for (int16_t z = 0; z <= 10; ++z) {
        buf.clear();
        map.getVisibleChunks(hotspot.x - 160, hotspot.y - 160, hotspot.x + 160, hotspot.y + 160, z, buf);
        for (const auto *c : buf) {
          c->forEachTile([&](const Domain::Tile *tile) {
            auto add = [&](const Domain::Item *item) {
              if (!item) return;
              const auto *t = item->getType() ? item->getType() : client_data.getItemTypeByServerId(item->getServerId());
              if (t && !t->sprite_ids.empty() && t->sprite_ids[0] > 0) region_sprites.push_back(t->sprite_ids[0]);
            };
            add(tile->getGround());
            for (const auto &it : tile->getItems()) add(it.get());
          });
        }
      }
      std::sort(region_sprites.begin(), region_sprites.end());
      region_sprites.erase(std::unique(region_sprites.begin(), region_sprites.end()), region_sprites.end());
    }
    {
      size_t hi = static_cast<size_t>(std::count_if(region_sprites.begin(), region_sprites.end(), [](uint32_t id) { return id >= 100000; }));
      t0 = Clock::now();
      sprite_manager.requestSpritesAsync(region_sprites);
      size_t uploaded = 0;
      while (std::any_of(region_sprites.begin(), region_sprites.end(),
                         [&](uint32_t id) { return sprite_manager.isLoading(id); })) {
        uploaded += sprite_manager.processAsyncLoads();
        std::this_thread::sleep_for(std::chrono::microseconds(200));
      }
      uploaded += sprite_manager.processAsyncLoads();
      (void)gpu.device.waitForIdle();
      t1 = Clock::now();
      double ms = elapsedMs(t0, t1);
      async_sprites_per_s = uploaded / (ms / 1000.0);
      std::cout << "[4] Async Sprite Decode+Staging+LUT (" << region_sprites.size() << " sprites, " << hi
                << " ID>=100k): " << std::setprecision(2) << ms << " ms (" << std::setprecision(0)
                << async_sprites_per_s << " sprites/s)\n";
    }
    {
      const auto &atlas = sprite_manager.getAtlasManager();
      volatile uintptr_t sink = 0;
      constexpr int N = 10'000'000;
      t0 = Clock::now();
      for (int i = 0; i < N; ++i)
        sink ^= reinterpret_cast<uintptr_t>(atlas.getRegion(region_sprites[static_cast<size_t>(i) % std::max<size_t>(1, region_sprites.size())]));
      t1 = Clock::now();
      double ms = elapsedMs(t0, t1);
      atlas_get_region_ns = ms * 1e6 / N;
      std::cout << "[4b] AtlasManager::getRegion 15.25 (10M):     " << std::setprecision(2) << ms
                << " ms (" << atlas_get_region_ns << " ns/op) sink=" << (sink & 1) << "\n\n";
    }
  }

  // 5. Headless SDL_GPU Map Rendering Benchmarks (1920x1080)
  constexpr int VW = 1920, VH = 1080;
  Rendering::MapRenderer renderer(&client_data, &sprite_manager);
  if (!renderer.initialize(gpu.device, gpu.pipelines, gpu.staging)) return 1;
  Services::ViewSettings settings;
  settings.show_all_floors = true; settings.show_shade = true;
  settings.show_creatures = true; settings.show_spawns = true;
  settings.show_tooltips = false; settings.map_lighting_enabled = false;
  settings.show_wall_outline = false;
  renderer.setViewSettings(&settings);

  Rendering::RenderState state(&client_data);
  Rendering::AnimationTicks ticks{};
  std::vector<BenchScenarioResult> scenarios;
  BenchExtraReport extra{};
  if (!only_anim) {
    auto setView = [&](float cx, float cy, float zoom, int floor) {
      settings.zoom = zoom;
      settings.current_floor = floor;
      renderer.setCameraPosition(cx, cy);
      renderer.setZoom(zoom);
      renderer.setFloor(floor);
      renderer.setLODMode(Rendering::LODPolicy::isLodActive(zoom));
    };

    for (int fl : {7, 5, 8, 10}) {
      setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y), 0.10f, fl);
      drainAsyncSprites(gpu, sprite_manager, renderer, map, state, VW, VH, ticks);
    }
    auto [ws3, pk3] = getWorkingSetMB();
    std::cout << "Atlas sprites: " << sprite_manager.getAtlasSpriteCount() << " | Layers: "
              << sprite_manager.getAtlasManager().getLayerCount() << " | WS: " << std::setprecision(1) << ws3 << " MB\n\n";

    // Golden Painter's Algorithm Checks
    std::vector<uint8_t> rgba;
    for (int fl : {7, 5, 8}) {
      setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y), 1.0f, fl);
      gpu.renderMapFrameAndWait(renderer, map, state, VW, VH, ticks);
      readTextureRgba(gpu.device, renderer.getTexture(), VW, VH, rgba);
      compareOrSaveGolden(golden_dir / ("golden_100_f" + std::to_string(fl) + ".rgba"),
                          "100% floor=" + std::to_string(fl), rgba, save_golden);
    }
    setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y), 0.10f, 7);
    gpu.renderMapFrameAndWait(renderer, map, state, VW, VH, ticks);
    readTextureRgba(gpu.device, renderer.getTexture(), VW, VH, rgba);
    compareOrSaveGolden(golden_dir / "golden_10_f7.rgba", "10% floor=7", rgba, save_golden);

    std::cout << "\n--- Rendering Scenarios (1920x1080, SDL_GPU fence wait per frame) ---\n";
    auto getLastDrawCalls = [](const Rendering::MapRenderer &r) {
      return r.getSpriteBatch() ? r.getSpriteBatch()->getFrameDrawCallCount() : 0;
    };
    auto runLoop = [&](const std::string &id, const std::string &name, int count, auto stepFn) {
      std::vector<double> times;
      std::vector<int> draws;
      times.reserve(count);
      draws.reserve(count);
      for (int i = 0; i < count; ++i) {
        stepFn(i);
        auto s0 = Clock::now();
        gpu.renderMapFrameAndWait(renderer, map, state, VW, VH, ticks);
        times.push_back(elapsedMs(s0, Clock::now()));
        draws.push_back(getLastDrawCalls(renderer));
      }
      const auto st = summarize(id, name, std::move(times), draws);
      printStats(st);
      scenarios.push_back(st);
    };

    setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y), 1.0f, 7);
    gpu.renderMapFrameAndWait(renderer, map, state, VW, VH, ticks);
    runLoop("R1", "R1 Steady 100% zoom (f7, all floors)", 80, [&](int i) { ticks.global_ms = i * 16; });

    const std::vector<int> seq100 = {7, 6, 5, 4, 3, 4, 5, 6, 7, 8, 9, 10, 9, 8, 7};
    runLoop("R2", "R2 Rapid Floor Switch 100% (f3..f10)", 60, [&](int i) {
      setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y), 1.0f, seq100[i % seq100.size()]);
    });
    runLoop("R3", "R3 Fast Pan 100% zoom (80 frames)", 80, [&](int i) {
      setView(static_cast<float>(hotspot.x - 160 + i * 4), static_cast<float>(hotspot.y - 80 + i * 2), 1.0f, 7);
    });
    runLoop("R4", "R4 Pan 25% zoom (50 frames)", 50, [&](int i) {
      setView(static_cast<float>(hotspot.x - 120 + i * 5), static_cast<float>(hotspot.y - 60 + i * 2), 0.25f, 7);
    });

    state.chunk_cache.clear();
    setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y), 0.10f, 7);
    t0 = Clock::now();
    gpu.renderMapFrameAndWait(renderer, map, state, VW, VH, ticks);
    const double r5a_ms = elapsedMs(t0, Clock::now());
    std::cout << std::left << std::setw(48) << "R5a Cold 10% zoom (1st frame build)"
              << " ms=" << std::fixed << std::setprecision(3) << r5a_ms
              << " draws=" << getLastDrawCalls(renderer)
              << " cached_chunks=" << state.chunk_cache.getCacheSize() << "\n";
    scenarios.push_back(BenchScenarioResult{
        .id = "R5a",
        .name = "R5a Cold 10% zoom (1st frame build)",
        .avg_ms = r5a_ms,
        .p50_ms = r5a_ms,
        .p95_ms = r5a_ms,
        .p99_ms = r5a_ms,
        .max_ms = r5a_ms,
        .fps = r5a_ms > 0.0 ? 1000.0 / r5a_ms : 0.0,
        .avg_draws = static_cast<double>(getLastDrawCalls(renderer)),
        .total_ms = r5a_ms,
        .frames_over_16ms = r5a_ms > kFrameBudget16Ms ? 1 : 0,
        .frames_over_33ms = r5a_ms > 33.0 ? 1 : 0,
    });

    runLoop("R5b", "R5b Steady 10% zoom (60 frames)", 60, [&](int) {});
    const std::vector<int> seq10 = {7, 6, 5, 4, 5, 6, 7, 8, 9, 10, 9, 8, 7};
    runLoop("R5c", "R5c Rapid Floor Switch 10% (f4..f10)", 26, [&](int i) {
      setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y), 0.10f, seq10[i % seq10.size()]);
    });
    runLoop("R5d", "R5d Fast Pan 10% zoom (50 frames)", 50, [&](int i) {
      setView(static_cast<float>(hotspot.x - 200 + i * 8), static_cast<float>(hotspot.y - 100 + i * 4), 0.10f, 7);
    });

    settings.map_lighting_enabled = true;
    settings.map_server_light_intensity = 128;
    settings.map_server_light_color = 215;
    settings.map_client_ambient_percent = 0;
    settings.show_wall_outline = true;
    runLoop("R6", "R6 Lighting + WallOutline 100% pan", 30, [&](int i) {
      setView(static_cast<float>(hotspot.x - 60 + i * 4), static_cast<float>(hotspot.y - 30 + i * 2), 1.0f, 7);
    });

    extra = runExtended10PercentBenchmarks(
        map, client_data, sprite_manager, renderer, state, settings, hotspot,
        VW, VH, golden_dir, save_light_golden, gpu.driver_name.c_str());
    scenarios.insert(scenarios.end(), extra.scenarios.begin(), extra.scenarios.end());
  }

  const auto anim_report = runIssue54AnimationBenchmarks(
      map, client_data, sprite_manager, renderer, state, settings, VW, VH);
  scenarios.insert(scenarios.end(), anim_report.scenarios.begin(),
                   anim_report.scenarios.end());
  if (only_anim) {
    extra.memory =
        queryHostMemoryReport(gpu.driver_name.c_str(), &sprite_manager, &state);
  }

  const uint64_t lut_bytes =
      sprite_manager.getSpriteLUT().isValid()
          ? static_cast<uint64_t>(Rendering::SpriteAtlasLUT::MAX_SPRITES) *
                sizeof(Rendering::SpriteAtlasLUT::Entry)
          : 0ull;
  uint64_t active_slabs = 0ull;
  for (uint32_t s = 0u; s < Rendering::ChunkSpriteCache::MAX_SLABS; ++s) {
    if (state.chunk_cache.getSlabBuffer(s) != nullptr) {
      ++active_slabs;
    }
  }
  const uint64_t chunk_slab_bytes =
      active_slabs * Rendering::ChunkSpriteCache::MAX_SLAB_CAPACITY *
      sizeof(Rendering::TileInstance);

  auto [wsf, pkf] = getWorkingSetMB();
  std::cout << "\nFinal WS: " << std::fixed << std::setprecision(1) << wsf
            << " MB | Peak WS: " << pkf << " MB | VRAM Local: "
            << extra.memory.vram_local_mb << " MB | LUT: "
            << (static_cast<double>(lut_bytes) / (1024.0 * 1024.0))
            << " MB | Slabs: "
            << (static_cast<double>(chunk_slab_bytes) / (1024.0 * 1024.0)) << " MB\n";

  if (!json_out_path.empty()) {
    if (json_out_path.has_parent_path()) {
      fs::create_directories(json_out_path.parent_path(), ec);
    }
    nlohmann::json j;
    j["backend"] = backend;
    j["driver"] = gpu.driver_name;
    j["adapter"] = extra.memory.adapter_name;
    j["debug_gpu"] = debug_gpu;
    j["dataset"] = Utils::fromUtf8Path(test_dir);
    j["viewport"] = {{"width", VW}, {"height", VH}};
    j["load"] = {
        {"client_ms", client_ms}, {"creatures_ms", creatures_ms},
        {"otbm_ms", otbm_ms}, {"otbm_mb", otbm_mb},
        {"sidecars_ms", sidecars_ms}, {"items", cd_res.item_count},
        {"outfits", cd_res.outfit_count}, {"sprites", cd_res.sprite_count},
        {"mounts", loaded_mounts}, {"monsters", loaded_monsters},
        {"npcs", total_npc_count}, {"tiles", otbm_res.tile_count},
    };
    j["anim_meta"] = {
        {"npc_count", anim_report.metadata.npc_count},
        {"animated_npc_count", anim_report.metadata.animated_npc_count},
        {"ocean_center", {anim_report.metadata.ocean_center.x,
                          anim_report.metadata.ocean_center.y,
                          anim_report.metadata.ocean_center.z}},
        {"ocean_anim_ground_tiles", anim_report.metadata.ocean_anim_ground_tiles},
        {"town_center", {anim_report.metadata.town_center.x,
                         anim_report.metadata.town_center.y,
                         anim_report.metadata.town_center.z}},
        {"town_creatures", anim_report.metadata.town_creatures},
    };
    j["microbenchmarks"] = {
        {"item_lookup_ns", item_lookup_ns}, {"get_tile_ns", get_tile_ns},
        {"get_visible_chunks_us", get_chunks_us},
        {"async_sprites_per_s", async_sprites_per_s},
        {"atlas_get_region_ns", atlas_get_region_ns},
    };
    j["parity"] = {
        {"zoom_10_f7_diff_pixels", extra.parity_10_f7_diff},
        {"zoom_10_f5_diff_pixels", extra.parity_10_f5_diff},
        {"zoom_10_f8_diff_pixels", extra.parity_10_f8_diff},
    };
    j["memory"] = {
        {"adapter", extra.memory.adapter_name}, {"initial_ws_mb", ws0},
        {"final_ws_mb", wsf}, {"peak_ws_mb", pkf},
        {"working_set_mb", extra.memory.working_set_mb},
        {"peak_working_set_mb", extra.memory.peak_working_set_mb},
        {"vram_local_mb", extra.memory.vram_local_mb},
        {"vram_budget_mb", extra.memory.vram_budget_mb},
        {"atlas_layers", extra.memory.atlas_layers},
        {"atlas_allocated_layers", extra.memory.atlas_allocated_layers},
        {"atlas_sprites", extra.memory.atlas_sprites},
        {"cached_chunks", extra.memory.cached_chunks},
        {"cached_instances", extra.memory.cached_instances},
        {"lut_bytes", lut_bytes}, {"chunk_slab_bytes", chunk_slab_bytes},
    };
    nlohmann::json j_scenarios = nlohmann::json::object();
    for (const auto &s : scenarios) {
      j_scenarios[s.id] = {
          {"name", s.name}, {"avg_ms", s.avg_ms}, {"p50_ms", s.p50_ms},
          {"p95_ms", s.p95_ms}, {"p99_ms", s.p99_ms},
          {"max_ms", s.max_ms}, {"fps", s.fps}, {"avg_draws", s.avg_draws},
          {"total_ms", s.total_ms},
          {"frames_over_16ms", s.frames_over_16ms},
          {"frames_over_33ms", s.frames_over_33ms},
          {"atlas_layers", s.atlas_layers}, {"atlas_sprites", s.atlas_sprites},
      };
    }
    j["scenarios"] = std::move(j_scenarios);
    std::ofstream out(json_out_path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
      std::cerr << "Failed to open json-out: " << Utils::fromUtf8Path(json_out_path) << "\n";
      return 1;
    }
    out << j.dump(2) << "\n";
    std::cout << "Wrote JSON report: " << Utils::fromUtf8Path(json_out_path) << "\n";
  }

  state.releaseGpuResources();
  renderer.releaseGpuResources();
  sprite_manager.shutdownGpu();
  if (debug_gpu) {
    gpu.assertNoValidationErrors();
  }
  return 0;
  } catch (const std::exception &e) {
    std::cerr << "PerformanceBenchmark FAILED: " << e.what() << "\n";
    return 1;
  }
}
