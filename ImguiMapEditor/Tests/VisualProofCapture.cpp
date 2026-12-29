#include "Tests/VisualProofUiHarness.h"

#include "Core/HighlightSettings.h"
#include "Domain/GamePreviewState.h"
#include "IO/HouseXmlReader.h"
#include "IO/SpawnXmlReader.h"
#include "IO/ZonesXmlReader.h"
#include "Presentation/Overlays/CommittedSelectionOverlay.h"
#include "Presentation/Overlays/PreviewOverlay.h"
#include "Presentation/Overlays/SilhouetteImGuiBridge.h"
#include "Rendering/Minimap/ChunkedMapMinimapSource.h"
#include "Rendering/Minimap/MinimapRenderer.h"
#include "Rendering/Overlays/SilhouetteOverlayRenderer.h"
#include "Rendering/Passes/IngamePreviewRenderer.h"
#include "Rendering/Passes/TeleportPreviewRenderer.h"
#include "Rendering/Selection/ISelectionDataProvider.h"
#include "Rendering/Selection/SelectionDataProviderAdapter.h"
#include "Rendering/Visibility/LODPolicy.h"
#include "Services/Selection/SelectionService.h"
#include "UI/Map/MapViewCamera.h"
#include "UI/Utils/ImGuiTexture.h"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace MapEditor;
namespace fs = std::filesystem;
using VisualProof::kCaptureHeight;
using VisualProof::kCaptureWidth;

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

void drainSprites(VisualProof::GpuOffscreenContext &gpu,
                  Services::SpriteManager &sm, Rendering::MapRenderer &renderer,
                  const Domain::ChunkedMap &map, Rendering::RenderState &state,
                  const Rendering::AnimationTicks &ticks) {
  for (int iter = 0; iter < 500; ++iter) {
    gpu.renderMapFrameAndWait(renderer, map, state, kCaptureWidth, kCaptureHeight, ticks);
    const size_t uploaded = sm.processAsyncLoads();
    if (sm.getPendingLoadCount() == 0 && uploaded == 0) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  gpu.renderMapFrameAndWait(renderer, map, state, kCaptureWidth, kCaptureHeight, ticks);
}

std::vector<uint8_t> renderMapShot(
    VisualProof::GpuOffscreenContext &gpu,
    Rendering::MapRenderer &renderer, const Domain::ChunkedMap &map,
    Rendering::RenderState &state, Services::ViewSettings &settings,
    Services::SpriteManager &sm, float cx, float cy, int floor, float zoom,
    const Rendering::AnimationTicks &ticks) {
  settings.zoom = zoom;
  settings.current_floor = static_cast<int16_t>(floor);
  renderer.setViewSettings(&settings);
  renderer.setCameraPosition(cx, cy);
  renderer.setZoom(zoom);
  renderer.setFloor(floor);
  renderer.setLODMode(Rendering::LODPolicy::isLodActive(zoom));
  drainSprites(gpu, sm, renderer, map, state, ticks);
  return gpu.readTextureTopDown(renderer.getTexture(), kCaptureWidth, kCaptureHeight);
}

Domain::Position findDenseHotspotZ7(const Domain::ChunkedMap &map) {
  Domain::Position best(0, 0, 7);
  size_t best_score = 0;
  std::vector<Domain::Chunk *> buf;
  for (const auto &town : map.getTowns()) {
    if (!town.temple_position.isValid()) continue;
    size_t score = 0;
    for (int16_t z = 0; z <= 10; ++z) {
      buf.clear();
      map.getVisibleChunks(town.temple_position.x - 48, town.temple_position.y - 48,
                           town.temple_position.x + 48, town.temple_position.y + 48, z, buf);
      for (const auto *c : buf) score += static_cast<size_t>(c->getNonEmptyCount());
    }
    if (score > best_score) {
      best_score = score;
      best = Domain::Position(town.temple_position.x, town.temple_position.y, 7);
    }
  }
  if (best_score > 0) return best;

  map.forEachChunk([&](const Domain::Chunk *c, int16_t z) {
    if (z != 7 || !c) return;
    const size_t cnt = static_cast<size_t>(c->getNonEmptyCount());
    if (cnt > best_score) {
      best_score = cnt;
      best = Domain::Position(c->world_x + 16, c->world_y + 16, 7);
    }
  });
  return best;
}

std::pair<Domain::Position, Domain::Position> findFloorFadePair(
    const Domain::ChunkedMap &map, const Rendering::IngamePreviewRenderer &preview,
    Domain::Position origin) {
  for (int dy = -24; dy <= 24; ++dy) {
    for (int dx = -24; dx <= 24; ++dx) {
      const Domain::Position p_open{origin.x + dx, origin.y + dy, 7};
      const Domain::Position p_roof{origin.x + dx + 1, origin.y + dy, 7};
      if (map.getTile(p_open) && map.getTile(p_roof) &&
          !preview.isTileCovered(map, p_open.x, p_open.y, 7) &&
          preview.isTileCovered(map, p_roof.x, p_roof.y, 7)) {
        return {p_open, p_roof};
      }
    }
  }
  return {origin, Domain::Position{origin.x + 1, origin.y, origin.z}};
}

void loadLegacyMaterialsAndXml(const fs::path &data_ver_dir,
                               const fs::path &map_dir,
                               Services::ClientDataService &client_data) {
  std::error_code ec;
  if (fs::exists(map_dir / "items.xml", ec)) {
    (void)client_data.loadItemData(map_dir / "items.xml");
  } else if (fs::exists(data_ver_dir / "items.xml", ec)) {
    (void)client_data.loadItemData(data_ver_dir / "items.xml");
  }
  if (fs::exists(map_dir / "creatures.xml", ec)) {
    (void)client_data.loadCreatureData(map_dir / "creatures.xml");
  } else if (fs::exists(data_ver_dir / "creatures.xml", ec)) {
    (void)client_data.loadCreatureData(data_ver_dir / "creatures.xml");
  }
}

void captureSilhouetteAndPreviewShot(
    VisualProof::GpuOffscreenContext &gpu, const fs::path &out_path,
    const fs::path &shader_dir, Domain::ChunkedMap &map,
    Services::ClientDataService &client_data,
    Services::SpriteManager &sprite_manager, Rendering::MapRenderer &renderer,
    Rendering::RenderState &state, Services::ViewSettings &settings,
    const Domain::Position &center, const Rendering::AnimationTicks &ticks) {
  settings.zoom = 1.0f;
  settings.current_floor = center.z;
  settings.show_all_floors = true;
  settings.show_shade = true;
  settings.map_lighting_enabled = false;
  settings.show_wall_outline = false;
  renderer.setViewSettings(&settings);
  renderer.setCameraPosition(static_cast<float>(center.x), static_cast<float>(center.y));
  renderer.setZoom(1.0f);
  renderer.setFloor(center.z);
  renderer.setLODMode(false);
  renderer.setClassicSelectionShade(false);

  Services::Selection::SelectionService sel;
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      sel.selectTile(&map, Domain::Position{center.x + dx, center.y + dy, center.z});
    }
  }
  Rendering::SelectionDataProviderAdapter sel_adapter(&sel);
  renderer.setSelectionProvider(&sel_adapter);
  gpu.renderMapFrameAndWait(renderer, map, state, kCaptureWidth, kCaptureHeight, ticks);

  VisualProof::ScopedImGuiSdl imgui(gpu.window(), gpu.device);
  imgui.applyDpiScale(1.0f);
  Rendering::GpuRenderTarget target(gpu.device.handle());
  target.setClearColorHint(0.08f, 0.08f, 0.09f, 1.0f);
  if (!target.resize(kCaptureWidth, kCaptureHeight)) {
    throw std::runtime_error("Silhouette target resize failed");
  }
  Rendering::GpuFrameContext frame_ctx;

  Rendering::SilhouetteOverlayRenderer sil_pipeline;
  if (!sil_pipeline.initialize(gpu.device, gpu.pipelines)) {
    throw std::runtime_error("SilhouetteOverlayRenderer::initialize failed");
  }
  Presentation::SilhouetteSubmissionQueue sil_queue;

  Presentation::CommittedSelectionOverlay committed_overlay;
  committed_overlay.setSilhouettePipeline(&sil_pipeline, &sil_queue);

  Presentation::PreviewOverlay preview_overlay;
  preview_overlay.setShaderDirectory(shader_dir);
  (void)preview_overlay.initializeGpu(gpu.device, gpu.pipelines, &gpu.staging);
  preview_overlay.setSilhouettePipeline(&sil_pipeline, &sil_queue);

  UI::MapViewCamera camera;
  camera.setViewport({0.0f, 0.0f},
                     {static_cast<float>(kCaptureWidth), static_cast<float>(kCaptureHeight)});
  camera.setCameraPosition(static_cast<float>(center.x), static_cast<float>(center.y));
  camera.setZoom(1.0f);
  camera.setCurrentFloor(center.z);

  Core::HighlightSettings hl{};
  hl.mode = Core::HighlightMode::Modern;

  std::vector<Services::Preview::PreviewTileData> prev_tiles;
  Services::Preview::PreviewTileData pt_creature(0, 0, 0);
  if (!client_data.getCreatures().empty()) {
    const auto &c = client_data.getCreatures().front();
    pt_creature.creature_name = c->name;
    pt_creature.creature_outfit = c->outfit;
    pt_creature.creature_is_npc = c->is_npc;
    pt_creature.creature_direction = 2;
  } else {
    pt_creature.creature_name = "Hero";
    pt_creature.creature_outfit = Domain::kDefaultUnknownCreatureOutfit;
  }
  prev_tiles.push_back(std::move(pt_creature));

  Services::Preview::PreviewTileData pt_item(1, 0, 0);
  for (const auto &it : client_data.getItemTypes()) {
    if (it.server_id > 0 && !it.isGround() && !it.sprite_ids.empty() && it.sprite_ids[0] > 0) {
      pt_item.addItem(it.server_id);
      break;
    }
  }
  prev_tiles.push_back(std::move(pt_item));

  auto runPass = [&]() {
    imgui.beginFrame(gpu.device, gpu.staging, frame_ctx);
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    dl->AddImage(UI::toImTextureId(renderer.getTextureHandle()),
                 ImVec2(0.0f, 0.0f),
                 ImVec2(static_cast<float>(kCaptureWidth), static_cast<float>(kCaptureHeight)),
                 ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f));
    sil_queue.beginFrame(&frame_ctx);
    committed_overlay.render(Presentation::CommittedSelectionRenderContext{
        .draw_list = dl,
        .camera = &camera,
        .map = &map,
        .selection_provider = &sel_adapter,
        .client_data = &client_data,
        .sprite_manager = &sprite_manager,
        .view_settings = &settings,
        .anim_ticks = &ticks,
        .highlight_settings = &hl,
        .active_floor = center.z,
        .show_all_floors = true,
    });
    preview_overlay.render(Presentation::PreviewRenderRequest{
        .drawList = dl,
        .clientData = &client_data,
        .spriteManager = &sprite_manager,
        .spriteCache = &sprite_manager.getOverlaySpriteCache(),
        .tiles = &prev_tiles,
        .anchorWorldPos = {center.x + 3, center.y, center.z},
        .cameraPos = camera.getCameraPosition(),
        .viewportPos = {0.0f, 0.0f},
        .viewportSize = {static_cast<float>(kCaptureWidth), static_cast<float>(kCaptureHeight)},
        .zoom = 1.0f,
        .style = Services::Preview::PreviewStyle::Ghost,
        .map = &map,
        .animTicks = &ticks,
        .currentFloor = center.z,
        .previewRevision = 1u,
        .providerId = 1u,
        .highlightSettings = &hl,
        .viewSettings = &settings,
        .gpuFrameContext = &frame_ctx,
    });
    return imgui.endAndReadTopDown(gpu.device, gpu.staging, frame_ctx, target);
  };

  (void)runPass();
  for (int i = 0; i < 16; ++i) {
    (void)sprite_manager.processAsyncLoads();
    if (sprite_manager.getPendingLoadCount() == 0) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  VisualProof::saveTopDownPng(out_path, runPass(), kCaptureWidth, kCaptureHeight);
  committed_overlay.clearCache();
  preview_overlay.shutdownGpu();
  sil_pipeline.shutdown();
  renderer.setSelectionProvider(nullptr);
  renderer.setClassicSelectionShade(true);
}

struct LegacyMapSpec {
  const char *subdir;
  const char *otbm_name;
  const char *spawn_xml;
  const char *house_xml;
  uint32_t version;
  Domain::DatFormat dat_format;
  uint32_t otb_id;
  uint32_t otb_major;
  const char *data_dir_name;
  bool extended;
  const char *out_filename;
};

int captureLegacyMapShot(VisualProof::GpuOffscreenContext &gpu,
                         const fs::path &data_dir, const fs::path &bundled_root,
                         const fs::path &shader_dir, const LegacyMapSpec &spec,
                         const Rendering::AnimationTicks &ticks,
                         std::vector<uint8_t> &out_rgba) {
  std::error_code ec;
  const fs::path client_dir = data_dir / spec.subdir;
  if (!fs::exists(client_dir / spec.otbm_name, ec)) {
    std::cerr << "Missing " << spec.subdir << "/" << spec.otbm_name << "\n";
    return 77;
  }
  Services::ClientDataService cd;
  Domain::ClientVersion cv;
  cv.setVersion(spec.version);
  cv.setDatFormat(spec.dat_format);
  cv.setOtbVersion(spec.otb_id);
  cv.setOtbMajor(spec.otb_major);
  cv.setClientPath(client_dir);
  cv.setDataDirectory(spec.data_dir_name);
  cv.setExtended(spec.extended);
  cv.setFrameDurations(spec.extended);
  cv.setFrameGroups(spec.extended);
  cv.setTransparent(false);
  const auto cd_res = cd.load(client_dir, client_dir / "items.otb", cv,
                              Domain::ItemDataSource::OTB, nullptr, true);
  if (!cd_res.success) {
    std::cerr << "Legacy ClientDataService::load failed for " << spec.subdir
              << ": " << cd_res.error << "\n";
    return 1;
  }
  loadLegacyMaterialsAndXml(bundled_root / spec.data_dir_name, client_dir, cd);

  auto otbm_res = IO::OtbmReader::read(client_dir / spec.otbm_name, &cd.getItemDefinitionStore());
  if (!otbm_res.success || !otbm_res.map) {
    std::cerr << "Legacy OtbmReader::read failed for " << spec.otbm_name
              << ": " << otbm_res.error << "\n";
    return 1;
  }
  auto &map = *otbm_res.map;
  if (spec.spawn_xml && fs::exists(client_dir / spec.spawn_xml))
    (void)IO::SpawnXmlReader::read(client_dir / spec.spawn_xml, map, IO::SpawnKindFilter::All);
  if (spec.house_xml && fs::exists(client_dir / spec.house_xml))
    (void)IO::HouseXmlReader::read(client_dir / spec.house_xml, map);

  Services::SpriteManager sm(cd.getSpriteSource(), false);
  sm.setGpuDevice(&gpu.device);
  sm.initializeAsync(Config::Performance::SPRITE_LOADER_THREADS);
  (void)sm.getAtlasManager().getWhitePixel();
  (void)sm.getInvalidItemPlaceholder();
  sm.syncLUTWithAtlas();

  Rendering::MapRenderer renderer(&cd, &sm);
  renderer.setShaderDirectory(shader_dir);
  renderer.setClientVersion(&cv);
  if (!renderer.initialize(gpu.device, gpu.pipelines, gpu.staging)) {
    std::cerr << "Legacy MapRenderer::initialize failed for " << spec.otbm_name << "\n";
    return 1;
  }

  Rendering::RenderState state(&cd, shader_dir);
  Services::ViewSettings settings;
  settings.show_all_floors = true;
  settings.show_shade = true;
  settings.show_creatures = true;
  settings.show_spawns = true;
  settings.map_lighting_enabled = false;
  const Domain::Position hotspot = findDenseHotspotZ7(map);
  std::cout << spec.subdir << "/" << spec.otbm_name
            << " hotspot: (" << hotspot.x << "," << hotspot.y << ",7)\n";
  out_rgba = renderMapShot(gpu, renderer, map, state, settings, sm,
                           static_cast<float>(hotspot.x), static_cast<float>(hotspot.y),
                           7, 1.0f, ticks);
  state.releaseGpuResources();
  renderer.releaseGpuResources();
  sm.shutdownGpu();
  return 0;
}

fs::path resolveDefaultRootDir() {
#ifdef _WIN32
  char *env = nullptr;
  size_t len = 0;
  if (_dupenv_s(&env, &len, "TME_TEST_DATA_DIR") == 0 && env) {
    fs::path p = Utils::toUtf8Path(env);
    std::free(env);
    if (!p.empty()) return p;
  }
#else
  if (const char *env = std::getenv("TME_TEST_DATA_DIR"); env && env[0] != '\0') {
    return Utils::toUtf8Path(env);
  }
#endif
  return fs::path("C:/Users/karol/Desktop/Testy");
}

struct CapturedImageRecord {
  std::string filename;
  int width = kCaptureWidth;
  int height = kCaptureHeight;
};

} // namespace

int main(int argc, char **argv) {
  try {
  std::cout << std::unitbuf;
  spdlog::set_level(spdlog::level::warn);
  std::srand(42u);

  fs::path data_dir = resolveDefaultRootDir();
  fs::path out_dir = fs::current_path() / "visual_proof_out";
  std::string backend = "sdl_gpu";
  std::string driver_arg;
  bool debug_gpu = false;

  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--data-dir" && i + 1 < argc) data_dir = Utils::toUtf8Path(argv[++i]);
    else if (arg == "--out-dir" && i + 1 < argc) out_dir = Utils::toUtf8Path(argv[++i]);
    else if (arg == "--backend" && i + 1 < argc) backend = argv[++i];
    else if (arg == "--driver" && i + 1 < argc) driver_arg = argv[++i];
    else if (arg == "--debug-gpu" && i + 1 < argc) debug_gpu = (std::stoi(argv[++i]) != 0);
  }

  std::error_code ec;
  if (!fs::is_directory(data_dir, ec)) {
    std::cerr << "Missing --data-dir: " << Utils::fromUtf8Path(data_dir) << " (skip exit 77)\n";
    return 77;
  }
  fs::create_directories(out_dir, ec);

  const fs::path shader_dir = Services::StoragePaths::findBundledShadersDir();
  const fs::path bundled_root = VisualProof::findDataRoot();
  VisualProof::GpuOffscreenContext gpu(
      debug_gpu, VisualProof::normalizeGpuDriverArg(driver_arg), shader_dir);
  std::cout << "=== VisualProofCapture (" << backend << ") ===\n";
  std::cout << "GPU_DRIVER:   " << gpu.driver_name << "\n";
  std::cout << "DXGI_ADAPTER: " << gpu.dxgi_adapter << "\n";
  std::cout << "DEBUG_GPU:    " << (debug_gpu ? 1 : 0) << "\n";

  const Rendering::AnimationTicks fixed_ticks = Rendering::AnimationTicks::calculate(5000, 5000);

  std::vector<CapturedImageRecord> manifest_images;
  auto saveAndRecord = [&](const std::string &name, const std::vector<uint8_t> &rgba) {
    VisualProof::saveTopDownPng(out_dir / name, rgba, kCaptureWidth, kCaptureHeight);
    manifest_images.push_back({name, kCaptureWidth, kCaptureHeight});
    std::cout << "[CAPTURED] " << name << " (" << kCaptureWidth << "x" << kCaptureHeight << ")\n";
  };

  size_t diff_01ab = 0;
  size_t diff_04ab = 0;

  // Groups 1..7: Tibia 15.25 Protobuf (world.otbm)
  {
    const fs::path dir_1525 = data_dir / "tibia-client-15.25.0a00a0";
    if (!fs::exists(dir_1525 / "world.otbm", ec)) {
      std::cerr << "Missing 15.25 world.otbm in " << Utils::fromUtf8Path(dir_1525) << "\n";
      return 77;
    }

    Services::ClientDataService cd1525;
    Domain::ClientVersion cv1525;
    cv1525.setVersion(1525);
    cv1525.setClientPath(dir_1525);
    cv1525.setDataDirectory("1525-CrystalServer");
    auto cd_res = cd1525.load(dir_1525, {}, cv1525, Domain::ItemDataSource::Protobuf, nullptr, true);
    if (!cd_res.success) {
      std::cerr << "15.25 ClientDataService::load failed: " << cd_res.error << "\n";
      return 1;
    }
    loadLegacyMaterialsAndXml(bundled_root / "1525-CrystalServer", dir_1525, cd1525);

    auto otbm_res = IO::OtbmReader::read(dir_1525 / "world.otbm", &cd1525.getItemDefinitionStore());
    if (!otbm_res.success || !otbm_res.map) {
      std::cerr << "15.25 OtbmReader failed: " << otbm_res.error << "\n";
      return 1;
    }
    auto &map = *otbm_res.map;
    if (fs::exists(dir_1525 / "world-monster.xml"))
      (void)IO::SpawnXmlReader::read(dir_1525 / "world-monster.xml", map, IO::SpawnKindFilter::MonstersOnly);
    if (fs::exists(dir_1525 / "world-npc.xml"))
      (void)IO::SpawnXmlReader::read(dir_1525 / "world-npc.xml", map, IO::SpawnKindFilter::NpcsOnly);
    if (fs::exists(dir_1525 / "world-house.xml"))
      (void)IO::HouseXmlReader::read(dir_1525 / "world-house.xml", map);
    if (fs::exists(dir_1525 / "world-zones.xml"))
      (void)IO::ZonesXmlReader::read(dir_1525 / "world-zones.xml", map);

    Services::SpriteManager sm(cd1525.getSpriteSource(), true);
    sm.setGpuDevice(&gpu.device);
    sm.initializeAsync(Config::Performance::SPRITE_LOADER_THREADS);
    (void)sm.getAtlasManager().getWhitePixel();
    (void)sm.getInvalidItemPlaceholder();
    sm.syncLUTWithAtlas();

    Rendering::MapRenderer renderer(&cd1525, &sm);
    renderer.setShaderDirectory(shader_dir);
    renderer.setClientVersion(&cv1525);
    if (!renderer.initialize(gpu.device, gpu.pipelines, gpu.staging)) return 1;

    Rendering::RenderState state(&cd1525, shader_dir);
    Services::ViewSettings settings;
    settings.show_all_floors = true; settings.show_shade = true;
    settings.show_creatures = true; settings.show_spawns = true;
    settings.show_tooltips = false; settings.map_lighting_enabled = false;
    settings.show_wall_outline = false;
    settings.animate_items = true; settings.animate_creatures = true;

    ForceDynamicSelectionProvider force_dyn;

    renderer.setSelectionProvider(nullptr);
    const auto img_01a = renderMapShot(gpu, renderer, map, state, settings, sm, 32369.0f, 32241.0f, 7, 1.0f, fixed_ticks);
    saveAndRecord("01a_thais_cached.png", img_01a);

    renderer.setSelectionProvider(&force_dyn);
    const auto img_01b = renderMapShot(gpu, renderer, map, state, settings, sm, 32369.0f, 32241.0f, 7, 1.0f, fixed_ticks);
    saveAndRecord("01b_thais_dynamic.png", img_01b);
    renderer.setSelectionProvider(nullptr);
    diff_01ab = VisualProof::compareRgbaPixels(img_01a, img_01b).first;
    std::cout << "[PARITY 01a vs 01b] diff_pixels=" << diff_01ab << "\n";

    saveAndRecord("02_alai_flats_z5.png",
                  renderMapShot(gpu, renderer, map, state, settings, sm, 32378.0f, 32256.0f, 5, 1.0f, fixed_ticks));

    settings.map_lighting_enabled = true;
    settings.map_server_light_intensity = 96;
    settings.map_server_light_color = 215;
    settings.map_client_ambient_percent = 0;
    if (state.light_manager) state.light_manager->invalidateAll();
    saveAndRecord("03a_kazordoon_light_z11.png",
                  renderMapShot(gpu, renderer, map, state, settings, sm, 32649.0f, 31925.0f, 11, 1.0f, fixed_ticks));

    if (state.light_manager) state.light_manager->invalidateAll();
    saveAndRecord("03b_sewers_light_z8.png",
                  renderMapShot(gpu, renderer, map, state, settings, sm, 32372.0f, 32182.0f, 8, 1.0f, fixed_ticks));

    settings.map_lighting_enabled = false;
    renderer.setSelectionProvider(nullptr);
    const auto img_04a = renderMapShot(gpu, renderer, map, state, settings, sm, 32369.0f, 32241.0f, 7, 0.10f, fixed_ticks);
    saveAndRecord("04a_thais_lod_cached.png", img_04a);

    renderer.setSelectionProvider(&force_dyn);
    const auto img_04b = renderMapShot(gpu, renderer, map, state, settings, sm, 32369.0f, 32241.0f, 7, 0.10f, fixed_ticks);
    saveAndRecord("04b_thais_lod_dynamic.png", img_04b);
    renderer.setSelectionProvider(nullptr);
    diff_04ab = VisualProof::compareRgbaPixels(img_04a, img_04b).first;
    std::cout << "[PARITY 04a vs 04b] diff_pixels=" << diff_04ab << "\n";

    Services::ViewSettings ghost_vs = settings;
    ghost_vs.show_wall_outline = true; ghost_vs.show_all_floors = true;
    ghost_vs.ghost_items = true; ghost_vs.ghost_higher_floors = true;
    ghost_vs.ghost_lower_floors = true; ghost_vs.show_blocking = true;
    ghost_vs.show_technical_items = true; ghost_vs.show_special_tiles = true;
    ghost_vs.show_spawns = true; ghost_vs.show_waypoints = true;
    saveAndRecord("05_abdendriel_walls_ghost.png",
                  renderMapShot(gpu, renderer, map, state, ghost_vs, sm, 32704.0f, 31594.0f, 7, 1.0f, fixed_ticks));

    captureSilhouetteAndPreviewShot(
        gpu, out_dir / "06_thais_silhouette_preview.png", shader_dir, map, cd1525,
        sm, renderer, state, settings, {32369, 32241, 7}, fixed_ticks);
    manifest_images.push_back({"06_thais_silhouette_preview.png", kCaptureWidth, kCaptureHeight});
    std::cout << "[CAPTURED] 06_thais_silhouette_preview.png (" << kCaptureWidth << "x" << kCaptureHeight << ")\n";

    Rendering::ChunkedMapMinimapSource mm_src(&map, &cd1525);
    Rendering::MinimapRenderer mm_renderer;
    if (!mm_renderer.initialize(gpu.device, gpu.pipelines, gpu.staging)) {
      throw std::runtime_error("MinimapRenderer::initialize failed");
    }
    mm_renderer.setDataSource(&mm_src);
    mm_renderer.setFloor(7);
    mm_renderer.setShowAllFloors(true);
    mm_renderer.setViewCenter(32369.0, 32241.0);
    mm_renderer.setZoomStep(8);
    mm_renderer.update(kCaptureWidth, kCaptureHeight);
    std::vector<uint8_t> mm_rgba;
    int mm_w = 0, mm_h = 0;
    if (!mm_renderer.captureCleanRgba(mm_rgba, mm_w, mm_h)) {
      throw std::runtime_error("Minimap captureCleanRgba 1:1 failed");
    }
    saveAndRecord("07a_minimap_1to1.png", mm_rgba);

    mm_renderer.setZoomStep(0);
    mm_renderer.update(kCaptureWidth, kCaptureHeight);
    if (!mm_renderer.captureCleanRgba(mm_rgba, mm_w, mm_h)) {
      throw std::runtime_error("Minimap captureCleanRgba 1:16 failed");
    }
    saveAndRecord("07b_minimap_1to16.png", mm_rgba);
    mm_renderer.shutdown();

    {
      Rendering::IngamePreviewRenderer ingame(
          gpu.device, gpu.pipelines, gpu.staging, *renderer.getSpriteBatch(), sm, &cd1525);
      ingame.setClientVersion(&cv1525);
      const auto [p_open, p_roof] = findFloorFadePair(map, ingame, {32369, 32241, 7});
      Domain::GamePreviewState gp_state;
      gp_state.viewport = {33, 19}; gp_state.floor_fade = {500, 50};
      gp_state.lighting_enabled = true; gp_state.server_light = {96, 215};
      gp_state.client_ambient_percent = 0;
      Services::ViewSettings gp_vs = Rendering::IngamePreviewRenderer::makeCleanPreviewSettings();
      gp_vs.preview_lighting_enabled = true;
      gp_vs.preview_server_light_intensity = 96;
      gp_vs.preview_server_light_color = 215;

      Rendering::GpuRenderTarget gp_target(gpu.device.handle());
      gp_target.setClearColorHint(Config::Rendering::VIEWPORT_CLEAR.r,
                                  Config::Rendering::VIEWPORT_CLEAR.g,
                                  Config::Rendering::VIEWPORT_CLEAR.b, 1.0f);
      if (!gp_target.resize(kCaptureWidth, kCaptureHeight)) throw std::runtime_error("IngamePreview target resize failed");
      auto renderGp = [&](Domain::Position pos, int64_t now_ms) {
        gp_state.locked_pos = pos;
        gpu.staging.reset();
        if (!gpu.staging.mapBatch(true)) throw std::runtime_error("IngamePreview mapBatch failed");
        SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(gpu.device.handle());
        if (!cmd) throw std::runtime_error("IngamePreview SDL_AcquireGPUCommandBuffer failed");
        renderer.getSpriteBatch()->setCommandBuffer(cmd);
        Rendering::GpuFrameContext fc; fc.beginFrame(gpu.device.handle(), cmd, &gpu.staging);
        (void)ingame.renderGamePreviewToViewport(fc, gp_target, map, gp_state, gp_vs, kCaptureWidth, kCaptureHeight, fixed_ticks, false, now_ms);
        fc.endFrame();
        renderer.getSpriteBatch()->setCommandBuffer(nullptr);
        gpu.staging.unmapAll();
        gpu.submitAndWait(cmd);
      };
      for (const auto pos : {p_open, p_roof}) {
        renderGp(pos, 0);
        for (int i = 0; i < 64 && sm.getPendingLoadCount() > 0; ++i) {
          (void)sm.processAsyncLoads(); renderGp(pos, 0);
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
      }
      ingame.resetFloorFade();
      renderGp(p_open, 0); renderGp(p_roof, 10); renderGp(p_roof, 260);
      saveAndRecord("07c_ingame_preview.png", gpu.readTextureTopDown(gp_target.texture(), kCaptureWidth, kCaptureHeight));
      ingame.releaseGpuResources();
    }

    {
      Rendering::TeleportPreviewRenderer tp_renderer(
          gpu.device, gpu.pipelines, gpu.staging, *renderer.getSpriteBatch(), sm, &cd1525);
      Services::ViewSettings tp_vs = settings;
      tp_vs.map_lighting_enabled = false; tp_vs.show_creatures = true;
      auto renderTp = [&]() {
        gpu.staging.reset();
        if (!gpu.staging.mapBatch(true)) throw std::runtime_error("TeleportPreview mapBatch failed");
        SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(gpu.device.handle());
        if (!cmd) throw std::runtime_error("TeleportPreview SDL_AcquireGPUCommandBuffer failed");
        renderer.getSpriteBatch()->setCommandBuffer(cmd);
        Rendering::GpuFrameContext fc; fc.beginFrame(gpu.device.handle(), cmd, &gpu.staging);
        auto tex = tp_renderer.renderGamePreview(fc, 1u, map, {32369, 32241, 7}, tp_vs, fixed_ticks, kCaptureWidth, kCaptureHeight);
        fc.endFrame();
        renderer.getSpriteBatch()->setCommandBuffer(nullptr);
        gpu.staging.unmapAll();
        gpu.submitAndWait(cmd);
        return tex;
      };
      auto tp_tex = renderTp();
      for (int i = 0; i < 64 && tp_renderer.hadMissingSpritesOnLastGameRender(); ++i) {
        (void)sm.processAsyncLoads(); tp_renderer.invalidate(); tp_tex = renderTp();
        if (sm.getPendingLoadCount() == 0) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      if (!tp_tex.isValid()) throw std::runtime_error("TeleportPreviewRenderer failed");
      auto *tp_gpu_tex = reinterpret_cast<SDL_GPUTexture *>(static_cast<uintptr_t>(tp_tex.texture.raw));
      saveAndRecord("07d_teleport_preview.png", gpu.readTextureTopDown(tp_gpu_tex, kCaptureWidth, kCaptureHeight));
      tp_renderer.releaseGpuResources();
    }

    state.releaseGpuResources();
    renderer.releaseGpuResources();
    sm.shutdownGpu();
  }

  // Group 8: Tibia1098/thais.otbm full ImGui UI at 1.0x / 1.5x / 2.0x DPI
  {
    const fs::path dir_1098 = data_dir / "Tibia1098";
    if (!fs::exists(dir_1098 / "thais.otbm", ec)) {
      std::cerr << "Missing Tibia1098/thais.otbm in " << Utils::fromUtf8Path(dir_1098) << "\n";
      return 77;
    }
    VisualProof::captureFullUiAtDpiScales(gpu, dir_1098, out_dir, shader_dir);
    manifest_images.push_back({"08a_ui_100.png", kCaptureWidth, kCaptureHeight});
    manifest_images.push_back({"08b_ui_150.png", kCaptureWidth, kCaptureHeight});
    manifest_images.push_back({"08c_ui_200.png", kCaptureWidth, kCaptureHeight});
  }

  // Groups 9..10: Tibia1098/night.otbm & Tibia740/Tibia74.otbm
  const LegacyMapSpec legacy_specs[] = {
      {"Tibia1098", "night.otbm", "night-spawn.xml", "night-house.xml", 1098,
       Domain::DatFormat::Format1057, 57, 3, "1098", true, "09_tibia1098_night.png"},
      {"Tibia740", "Tibia74.otbm", "Tibia74-spawns.xml", "Tibia74-houses.xml", 740,
       Domain::DatFormat::Format74, 1, 1, "740", false, "10_tibia740.png"},
  };
  for (const auto &spec : legacy_specs) {
    std::vector<uint8_t> rgba;
    const int rc = captureLegacyMapShot(gpu, data_dir, bundled_root, shader_dir, spec, fixed_ticks, rgba);
    if (rc != 0) return rc;
    saveAndRecord(spec.out_filename, rgba);
  }

  nlohmann::json manifest;
  manifest["backend"] = backend;
  manifest["driver"] = gpu.driver_name;
  manifest["adapter"] = gpu.dxgi_adapter;
  manifest["01a_01b_diff_pixels"] = diff_01ab;
  manifest["04a_04b_diff_pixels"] = diff_04ab;
  nlohmann::json j_imgs = nlohmann::json::array();
  for (const auto &rec : manifest_images) {
    j_imgs.push_back({{"filename", rec.filename}, {"width", rec.width}, {"height", rec.height}});
  }
  manifest["images"] = std::move(j_imgs);

  std::ofstream m_out(out_dir / "capture_manifest.json", std::ios::binary | std::ios::trunc);
  m_out << manifest.dump(2) << "\n";
  m_out.flush();

  if (debug_gpu) {
    gpu.assertNoValidationErrors();
  }

  if (diff_01ab != 0 || diff_04ab != 0) {
    std::cerr << "FAILED: cached vs dynamic parity diff non-zero (01=" << diff_01ab
              << ", 04=" << diff_04ab << ")\n";
    return 1;
  }

  std::cout << "VisualProofCapture PASSED: 18/18 PNGs captured, 01a==01b (0 diff), 04a==04b (0 diff)\n";
  return 0;
  } catch (const std::exception &e) {
    std::cerr << "VisualProofCapture FAILED: " << e.what() << "\n";
    return 1;
  }
}
