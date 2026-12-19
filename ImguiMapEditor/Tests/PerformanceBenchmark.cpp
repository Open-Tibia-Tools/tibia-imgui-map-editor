#include <glad/glad.h>
#include <GLFW/glfw3.h>

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/ItemDefinitionStore.h"
#include "IO/HouseXmlReader.h"
#include "IO/Otbm/OtbmReader.h"
#include "IO/SpawnXmlReader.h"
#include "IO/ZonesXmlReader.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Resources/AtlasManager.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Visibility/LODPolicy.h"
#include "PerformanceBenchmarkExtra.h"
#include "Services/ClientDataService.h"
#include "Services/ViewSettings.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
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

struct FrameStats {
  double avg_ms = 0.0, p95_ms = 0.0, max_ms = 0.0, fps = 0.0, avg_draws = 0.0;
};

FrameStats summarize(std::vector<double> samples, const std::vector<int> &draws) {
  FrameStats st{};
  if (samples.empty()) return st;
  st.avg_ms = std::accumulate(samples.begin(), samples.end(), 0.0) / samples.size();
  st.fps = (st.avg_ms > 0.0) ? (1000.0 / st.avg_ms) : 0.0;
  std::sort(samples.begin(), samples.end());
  size_t p95_idx = static_cast<size_t>(std::floor(0.95 * (samples.size() - 1)));
  st.p95_ms = samples[std::min(p95_idx, samples.size() - 1)];
  st.max_ms = samples.back();
  if (!draws.empty()) {
    st.avg_draws = std::accumulate(draws.begin(), draws.end(), 0.0) / draws.size();
  }
  return st;
}

void printStats(const std::string &name, const FrameStats &st) {
  std::cout << std::left << std::setw(42) << name
            << " avg=" << std::fixed << std::setprecision(3) << std::setw(8) << st.avg_ms << " ms"
            << " p95=" << std::setw(8) << st.p95_ms << " ms"
            << " max=" << std::setw(8) << st.max_ms << " ms"
            << " fps=" << std::setprecision(1) << std::setw(8) << st.fps
            << " draws=" << std::setprecision(1) << st.avg_draws << "\n";
}

struct GlContextGuard {
  GLFWwindow *window = nullptr;
  GlContextGuard() {
    if (!glfwInit()) throw std::runtime_error("glfwInit failed");
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 5);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    window = glfwCreateWindow(64, 64, "PerfBench", nullptr, nullptr);
    if (!window) {
      glfwDefaultWindowHints();
      glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
      window = glfwCreateWindow(64, 64, "PerfBench", nullptr, nullptr);
    }
    if (!window) {
      glfwTerminate();
      throw std::runtime_error("glfwCreateWindow failed");
    }
    glfwMakeContextCurrent(window);
    glfwSwapInterval(0);
    if (!gladLoadGLLoader(reinterpret_cast<GLADloadproc>(glfwGetProcAddress))) {
      glfwDestroyWindow(window);
      glfwTerminate();
      throw std::runtime_error("gladLoadGLLoader failed");
    }
  }
  ~GlContextGuard() {
    if (window) glfwDestroyWindow(window);
    glfwTerminate();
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

void readTextureRgba(uint32_t tex_id, int w, int h, std::vector<uint8_t> &out) {
  out.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
  GLuint fbo = 0;
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex_id, 0);
  glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, out.data());
  glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
  glDeleteFramebuffers(1, &fbo);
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

void drainAsyncSprites(Services::SpriteManager &sm, Rendering::MapRenderer &renderer,
                       const Domain::ChunkedMap &map, Rendering::RenderState &state,
                       int vw, int vh, const Rendering::AnimationTicks &ticks) {
  for (int iter = 0; iter < 500; ++iter) {
    renderer.render(map, state, vw, vh, ticks);
    glFinish();
    const size_t uploaded = sm.processAsyncLoads();
    if (sm.getPendingLoadCount() == 0 && uploaded == 0) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  renderer.render(map, state, vw, vh, ticks);
  glFinish();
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

} // namespace

int main(int argc, char **argv) {
  spdlog::set_level(spdlog::level::warn);
  fs::path test_dir = R"(C:\Users\karol\OneDrive\Desktop\Testy\tibia-client-15.25.0a00a0)";
  bool save_golden = false, save_light_golden = false;
  fs::path golden_dir = fs::current_path() / "golden_ref";
  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "--save-golden") save_golden = true;
    else if (arg == "--save-light-golden") save_light_golden = true;
    else if (arg == "--dir" && i + 1 < argc) test_dir = argv[++i];
    else if (arg == "--golden-dir" && i + 1 < argc) golden_dir = argv[++i];
  }
  fs::create_directories(golden_dir);
  if (!fs::exists(test_dir / "world.otbm")) {
    std::cerr << "Missing world.otbm in " << test_dir << "\n";
    return 1;
  }

  GlContextGuard gl_guard;
  std::cout << "=== Tibia ImGui Map Editor Performance Benchmark ===\n";
  std::cout << "OpenGL: " << reinterpret_cast<const char *>(glGetString(GL_VERSION))
            << " | Renderer: " << reinterpret_cast<const char *>(glGetString(GL_RENDERER)) << "\n";
  auto [ws0, pk0] = getWorkingSetMB();
  std::cout << "Dataset: " << test_dir.string() << " | Initial WS: " << std::fixed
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
  auto [ws1, pk1] = getWorkingSetMB();
  std::cout << "[1] Client 15.25 Protobuf Load: " << std::setprecision(2) << elapsedMs(t0, t1)
            << " ms | items=" << cd_res.item_count << " outfits=" << cd_res.outfit_count
            << " sprites=" << cd_res.sprite_count << " | WS=" << std::setprecision(1) << ws1 << " MB\n";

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
  auto [ws2b, pk2b] = getWorkingSetMB();
  std::cout << "[2b] Sidecars XML Load: " << std::setprecision(2) << elapsedMs(t0, t1)
            << " ms | WS=" << std::setprecision(1) << ws2b << " MB\n\n";

  // 3. Data Structure Microbenchmarks
  const Domain::Position hotspot = findDenseHotspot(map);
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
    std::cout << "[3a] ItemDefinitionStore::getByServerId (5M): " << std::setprecision(2) << ms
              << " ms (" << (ms * 1e6 / N) << " ns/op) sink=" << (sink & 1) << "\n";
  }
  {
    volatile uintptr_t sink = 0;
    constexpr int N = 2'000'000;
    t0 = Clock::now();
    for (int i = 0; i < N; ++i)
      sink ^= reinterpret_cast<uintptr_t>(map.getTile(hotspot.x + ((i & 255) - 128), hotspot.y + (((i >> 8) & 255) - 128), 7));
    t1 = Clock::now();
    double ms = elapsedMs(t0, t1);
    std::cout << "[3b] ChunkedMap::getTile (2M):                " << std::setprecision(2) << ms
              << " ms (" << (ms * 1e6 / N) << " ns/op) sink=" << (sink & 1) << "\n";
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
    std::cout << "[3c] ChunkedMap::getVisibleChunks 10% (10k):  " << std::setprecision(2) << ms
              << " ms (" << (ms * 1000.0 / N) << " us/query, avg " << (total_chunks / N) << " chunks)\n";
  }

  // 4. Async Sprite Decode + PBO + LUT Benchmark
  Services::SpriteManager sprite_manager(client_data.getSpriteSource(), true);
  sprite_manager.initializeAsync(Config::Performance::SPRITE_LOADER_THREADS);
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
    while (sprite_manager.getPendingLoadCount() > 0) {
      uploaded += sprite_manager.processAsyncLoads();
      std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    uploaded += sprite_manager.processAsyncLoads();
    glFinish();
    t1 = Clock::now();
    double ms = elapsedMs(t0, t1);
    std::cout << "[4] Async Sprite Decode+PBO+LUT (" << region_sprites.size() << " sprites, " << hi
              << " ID>=100k): " << std::setprecision(2) << ms << " ms (" << std::setprecision(0)
              << (uploaded / (ms / 1000.0)) << " sprites/s)\n";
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
    std::cout << "[4b] AtlasManager::getRegion 15.25 (10M):     " << std::setprecision(2) << ms
              << " ms (" << (ms * 1e6 / N) << " ns/op) sink=" << (sink & 1) << "\n\n";
  }

  // 5. Headless OpenGL Map Rendering Benchmarks (1920x1080)
  constexpr int VW = 1920, VH = 1080;
  Rendering::MapRenderer renderer(&client_data, &sprite_manager);
  if (!renderer.initialize()) return 1;
  Services::ViewSettings settings;
  settings.show_all_floors = true; settings.show_shade = true;
  settings.show_creatures = true; settings.show_spawns = true;
  settings.show_tooltips = false; settings.map_lighting_enabled = false;
  settings.show_wall_outline = false;
  renderer.setViewSettings(&settings);

  Rendering::RenderState state(&client_data);
  Rendering::AnimationTicks ticks{};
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
    drainAsyncSprites(sprite_manager, renderer, map, state, VW, VH, ticks);
  }
  auto [ws3, pk3] = getWorkingSetMB();
  std::cout << "Atlas sprites: " << sprite_manager.getAtlasSpriteCount() << " | Layers: "
            << sprite_manager.getAtlasManager().getLayerCount() << " | WS: " << std::setprecision(1) << ws3 << " MB\n\n";

  // Golden Painter's Algorithm Checks
  std::vector<uint8_t> rgba;
  for (int fl : {7, 5, 8}) {
    setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y), 1.0f, fl);
    renderer.render(map, state, VW, VH, ticks);
    glFinish();
    readTextureRgba(renderer.getTextureId(), VW, VH, rgba);
    compareOrSaveGolden(golden_dir / ("golden_100_f" + std::to_string(fl) + ".rgba"),
                        "100% floor=" + std::to_string(fl), rgba, save_golden);
  }
  setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y), 0.10f, 7);
  renderer.render(map, state, VW, VH, ticks);
  glFinish();
  readTextureRgba(renderer.getTextureId(), VW, VH, rgba);
  compareOrSaveGolden(golden_dir / "golden_10_f7.rgba", "10% floor=7", rgba, save_golden);

  std::cout << "\n--- Rendering Scenarios (1920x1080, glFinish per frame) ---\n";
  auto runLoop = [&](const std::string &name, int count, auto stepFn) {
    std::vector<double> times;
    std::vector<int> draws;
    times.reserve(count);
    draws.reserve(count);
    for (int i = 0; i < count; ++i) {
      stepFn(i);
      auto s0 = Clock::now();
      renderer.render(map, state, VW, VH, ticks);
      glFinish();
      times.push_back(elapsedMs(s0, Clock::now()));
      draws.push_back(renderer.getLastDrawCallCount());
    }
    printStats(name, summarize(times, draws));
  };

  setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y), 1.0f, 7);
  renderer.render(map, state, VW, VH, ticks);
  glFinish();
  runLoop("R1 Steady 100% zoom (f7, all floors)", 80, [&](int i) { ticks.global_ms = i * 16; });

  const std::vector<int> seq100 = {7, 6, 5, 4, 3, 4, 5, 6, 7, 8, 9, 10, 9, 8, 7};
  runLoop("R2 Rapid Floor Switch 100% (f3..f10)", 60, [&](int i) {
    setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y), 1.0f, seq100[i % seq100.size()]);
  });
  runLoop("R3 Fast Pan 100% zoom (80 frames)", 80, [&](int i) {
    setView(static_cast<float>(hotspot.x - 160 + i * 4), static_cast<float>(hotspot.y - 80 + i * 2), 1.0f, 7);
  });
  runLoop("R4 Pan 25% zoom (50 frames)", 50, [&](int i) {
    setView(static_cast<float>(hotspot.x - 120 + i * 5), static_cast<float>(hotspot.y - 60 + i * 2), 0.25f, 7);
  });

  state.chunk_cache.clear();
  setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y), 0.10f, 7);
  t0 = Clock::now();
  renderer.render(map, state, VW, VH, ticks);
  glFinish();
  std::cout << std::left << std::setw(42) << "R5a Cold 10% zoom (1st frame build)"
            << " ms=" << std::fixed << std::setprecision(3) << elapsedMs(t0, Clock::now())
            << " draws=" << renderer.getLastDrawCallCount()
            << " cached_chunks=" << state.chunk_cache.getCacheSize() << "\n";

  runLoop("R5b Steady 10% zoom (60 frames)", 60, [&](int) {});
  const std::vector<int> seq10 = {7, 6, 5, 4, 5, 6, 7, 8, 9, 10, 9, 8, 7};
  runLoop("R5c Rapid Floor Switch 10% (f4..f10)", 26, [&](int i) {
    setView(static_cast<float>(hotspot.x), static_cast<float>(hotspot.y), 0.10f, seq10[i % seq10.size()]);
  });
  runLoop("R5d Fast Pan 10% zoom (50 frames)", 50, [&](int i) {
    setView(static_cast<float>(hotspot.x - 200 + i * 8), static_cast<float>(hotspot.y - 100 + i * 4), 0.10f, 7);
  });

  settings.map_lighting_enabled = true;
  settings.map_server_light_intensity = 128;
  settings.map_server_light_color = 215;
  settings.map_client_ambient_percent = 0;
  settings.show_wall_outline = true;
  runLoop("R6 Lighting + WallOutline 100% pan", 30, [&](int i) {
    setView(static_cast<float>(hotspot.x - 60 + i * 4), static_cast<float>(hotspot.y - 30 + i * 2), 1.0f, 7);
  });

  runExtended10PercentBenchmarks(map, client_data, sprite_manager, renderer, state, settings, hotspot, VW, VH, golden_dir, save_light_golden);
  auto [wsf, pkf] = getWorkingSetMB();
  std::cout << "\nFinal WS: " << std::fixed << std::setprecision(1) << wsf << " MB | Peak WS: " << pkf << " MB\n";
  return 0;
}
