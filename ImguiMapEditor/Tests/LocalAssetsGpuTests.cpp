#include "Application/AppStateManager.h"
#include "Application/AppWiringContext.h"
#include "Application/CallbackMediator.h"
#include "Application/ClientVersionManager.h"
#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Application/Coordination/CloseFlowCoordinator.h"
#include "Application/Coordination/OperationCoordinator.h"
#include "Application/DialogContainer.h"
#include "Application/EditorSession.h"
#include "Application/MapOperationHandler.h"
#include "Application/MapTabManager.h"
#include "Application/PropertiesWiring.h"
#include "Application/ReplaceMediator.h"
#include "Application/SearchMediator.h"
#include "Application/SessionLifecycleManager.h"
#include "Application/SessionWiringService.h"
#include "Application/UIComponentContainer.h"
#include "Application/UIFactory.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushSystem.h"
#include "Controllers/ReplaceController.h"
#include "Controllers/WorkspaceController.h"
#include "Core/Config.h"
#include "Core/IPlatformPaths.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/Creature.h"
#include "Domain/ITileOverrideProvider.h"
#include "Domain/ItemType.h"
#include "IO/Protobuf/ProtobufSpriteStore.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuHandles.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuReadback.h"
#include "Rendering/Core/GpuRenderTarget.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Map/TileRenderer.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include "Rendering/Resources/AtlasManager.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Sprites/UiSpriteFactory.h"
#include "Rendering/Tile/ChunkRenderingStrategy.h"
#include "Services/ClientDataService.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/ConfigService.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/RecentLocationsService.h"
#include "Services/SettingsRegistry.h"
#include "Services/StoragePaths.h"
#include "Services/TilesetService.h"
#include "Services/ViewSettings.h"
#include "Tests/GpuTestContext.h"
#include "Tests/LocalAssetsFixture.h"
#include "Tests/RenderCacheTestHelpers.h"
#include "Tests/TestImGuiHarness.h"
#include "Tests/TestTempDir.h"
#include "UI/Map/MapPanel.h"
#include "UI/Windows/IngameBoxWindow.h"
#include "Utils/PathUtf8.h"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_init.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor;
using TestSupport::RenderCacheHelpers::countPixelDiffs;
using TestSupport::RenderCacheHelpers::readTarget;
using TestSupport::RenderCacheHelpers::renderCachedChunk;
using TestSupport::RenderCacheHelpers::renderDynamicChunk;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

void testLargeSprite1525Gpu(TestSupport::GpuTestContext &ctx,
                            const fs::path &catalog_path) {
  std::string err;
  auto store = IO::ProtobufSpriteStore::createFromCatalogFile(catalog_path, err);
  require(store != nullptr, "Local ProtobufSpriteStore failed: " + err);

  std::array<uint32_t, 4> sample_ids{0, 0, 0, 0};
  for (const auto &sheet : store->sheets()) {
    if (sheet.spriteType < 4 && sample_ids[sheet.spriteType] == 0) {
      const uint32_t id = (sheet.firstSpriteId == 0 && sheet.lastSpriteId >= 1)
                              ? 1u
                              : sheet.firstSpriteId;
      if (id != 0) {
        sample_ids[sheet.spriteType] = id;
      }
    }
  }
  for (uint8_t t = 0; t < 4; ++t) {
    require(sample_ids[t] != 0,
            "Missing local spriteType " + std::to_string(t));
  }

  constexpr std::array<std::pair<int, int>, 4> expected_dims{
      {{32, 32}, {32, 64}, {64, 32}, {64, 64}}};

  Rendering::AtlasManager atlas;
  require(atlas.initialize(ctx.device()), "Local AtlasManager init failed");
  Services::UiSpriteFactory ui_factory(store);
  ui_factory.setGpuDevice(&ctx.device());
  Rendering::OverlaySpriteCache overlay(store, &ctx.device());

  for (size_t t = 0; t < 4; ++t) {
    const uint32_t id = sample_ids[t];
    auto dec = store->loadDecodedSprite(id);
    require(dec && dec->valid(),
            "Local decode failed for sprite " + std::to_string(id));
    require(dec->width == expected_dims[t].first &&
                dec->height == expected_dims[t].second,
            "Local sprite dims mismatch");

    const auto *reg =
        atlas.addSprite(id, dec->rgba_data.data(), dec->width, dec->height);
    require(reg && reg->pixel_width == dec->width &&
                reg->pixel_height == dec->height,
            "Local AtlasManager upload dims mismatch");

    auto &ov = overlay.getTextureOrPlaceholder(id);
    require(ov.getWidth() == dec->width && ov.getHeight() == dec->height,
            "Local OverlaySpriteCache dims mismatch");
    std::vector<uint8_t> ov_px;
    require(Rendering::GpuReadback::downloadTextureRgba(
                ctx.device(),
                reinterpret_cast<SDL_GPUTexture *>(static_cast<uintptr_t>(ov.id())),
                ov.getWidth(), ov.getHeight(), ov_px),
            "GpuReadback failed for OverlaySpriteCache texture");
    require(ov_px.size() == dec->rgba_data.size() && ov_px == dec->rgba_data,
            "OverlaySpriteCache GPU pixels mismatch decoded sprite " +
                std::to_string(id));
  }

  Domain::ItemType multi;
  multi.client_id = 9999;
  multi.width = 2;
  multi.height = 2;
  multi.sprite_ids = {sample_ids[0], sample_ids[2], sample_ids[1],
                      sample_ids[3]};
  auto *comp_tex = ui_factory.getItemTexture(&multi);
  require(comp_tex && comp_tex->getWidth() == 96 && comp_tex->getHeight() == 96,
          "Local UiSpriteFactory 2x2 mixed dimensions mismatch");
  std::vector<uint8_t> comp_px;
  require(Rendering::GpuReadback::downloadTextureRgba(
              ctx.device(),
              reinterpret_cast<SDL_GPUTexture *>(
                  static_cast<uintptr_t>(comp_tex->id())),
              comp_tex->getWidth(), comp_tex->getHeight(), comp_px),
          "GpuReadback failed for UiSpriteFactory composite texture");
  require(comp_px.size() == 96u * 96u * 4u,
          "UiSpriteFactory composite readback byte count mismatch");
  size_t non_zero_alpha = 0u;
  for (size_t i = 3u; i < comp_px.size(); i += 4u) {
    if (comp_px[i] > 0u) ++non_zero_alpha;
  }
  require(non_zero_alpha > 0u,
          "UiSpriteFactory composite GPU readback produced empty/transparent image");
  require(atlas.getAtlasVersion() == 1,
          "Local sample upload should fit inside initial pre-allocated layers");

  overlay.clearCache();
  ui_factory.clearCache();
  atlas.shutdown();
  std::cout << "[LocalAssets 15.25 GPU] Verified 32x32, 32x64, 64x32, 64x64 "
               "sprites through AtlasManager + UiSpriteFactory + "
               "OverlaySpriteCache\n";
}

void testReal1525IdleAnimatedCreatureParity(
    TestSupport::GpuTestContext &ctx, Rendering::GpuPipelineCache &pipelines,
    Rendering::GpuStagingRing &staging, const fs::path &client_dir) {
  Services::ClientDataService cd;
  Domain::ClientVersion cv;
  cv.setVersion(1525);
  cv.setClientPath(client_dir);
  auto res = cd.load(client_dir, {}, cv, Domain::ItemDataSource::Protobuf,
                     nullptr, true);
  require(res.success, "Failed to load 15.25 client data: " + res.error);

  uint32_t anim_look = 0;
  for (uint32_t id = 1; id < 2000; ++id) {
    const auto *od = cd.getOutfitData(id);
    if (od && od->has_frame_groups && od->idle_frames > 1 &&
        !od->idle_sprite_ids.empty() && od->layers >= 2) {
      anim_look = id;
      break;
    }
  }
  require(anim_look != 0, "No idle-animated colorized outfit found in 15.25");

  TestHarness::ScopedTempDir tmp("tme_local_assets_creatures");
  const fs::path tmp_xml = tmp.path / "creatures.xml";
  {
    std::ofstream out(tmp_xml);
    out << "<creatures><creature name=\"TestHero\" type=\"monster\" looktype=\""
        << anim_look
        << "\" lookhead=\"94\" lookbody=\"114\" looklegs=\"79\" lookfeet=\"95\" "
           "lookaddons=\"0\"/></creatures>\n";
  }
  require(cd.loadCreatureData(tmp_xml), "Failed to load temp creatures.xml");

  Services::SpriteManager sm(cd.getSpriteSource(), true);
  sm.setGpuDevice(&ctx.device());
  require(sm.initializeAsync(2), "SpriteManager::initializeAsync failed");

  Domain::ChunkedMap map;
  auto *tile = map.getOrCreateTile(2, 2, 7);
  auto creature = std::make_unique<Domain::Creature>();
  creature->name = "TestHero";
  creature->direction = 2;
  tile->setCreature(std::move(creature));

  Rendering::SpriteBatch batch;
  require(batch.initialize(ctx.device(), pipelines, staging),
          "SpriteBatch::initialize failed");
  Services::ViewSettings settings;
  settings.show_creatures = true;
  Rendering::TileRenderer tr(batch, sm, &cd, &settings);
  Rendering::ChunkRenderingStrategy strategy(tr, batch, sm);
  Rendering::RenderState state(&cd);
  require(state.ensureGpuInitialized(ctx.device(), pipelines),
          "RenderState::ensureGpuInitialized failed");

  constexpr int W = 128, H = 128;
  Rendering::GpuRenderTarget rt_c(ctx.device().handle());
  Rendering::GpuRenderTarget rt_d(ctx.device().handle());
  require(rt_c.resize(W, H) && rt_d.resize(W, H),
          "GpuRenderTarget::resize failed");
  const glm::mat4 mvp =
      glm::ortho(0.0f, float(W), float(H), 0.0f, -1.0f, 1.0f);
  const uint64_t vkey =
      Rendering::ChunkRenderingStrategy::computeViewKey(settings);
  const Domain::Chunk *chunk = map.getChunk(0, 0, 7);
  std::vector<uint32_t> missing;
  int rendered = 0;

  uint32_t orig_base = 0;
  std::vector<std::vector<uint8_t>> frames;
  for (int64_t ms : {int64_t(0), int64_t(450), int64_t(900)}) {
    Rendering::AnimationTicks ticks{};
    ticks.global_ms = ms;
    ticks.creature_ms = ms;

    auto *cached = renderCachedChunk(ctx, pipelines, staging, strategy, batch,
                                     sm, state, *chunk, 7, vkey, ticks, true,
                                     true, rt_c, mvp, missing, rendered);
    require(cached && !cached->creature_animated_patches.empty(),
            "Expected creature_animated_patches for lookType=" +
                std::to_string(anim_look));
    if (ms == 0) {
      orig_base = cached->base_instance;
    } else {
      require(cached->base_instance == orig_base, "Idle creature rebuilt chunk");
    }

    renderDynamicChunk(ctx, staging, strategy, batch, sm, state, *chunk, 7,
                       vkey, ticks, true, true, rt_d, mvp, missing, rendered);
    auto px_c = readTarget(ctx, rt_c);
    auto px_d = readTarget(ctx, rt_d);
    require(countPixelDiffs(px_c, px_d) == 0,
            "Idle creature parity failed at ms=" + std::to_string(ms));
    frames.push_back(std::move(px_c));
  }
  require(countPixelDiffs(frames[0], frames[1]) > 0 ||
              countPixelDiffs(frames[1], frames[2]) > 0,
          "Idle creature pixels did not change across timestamps");
  state.releaseGpuResources();
  batch.shutdown();
  sm.shutdownGpu();
  std::cout << "[LocalAssets 15.25 GPU] Idle-animated colorized creature parity "
               "verified (lookType="
            << anim_look << ")\n";
}

fs::path findBundledDataDir() {
  std::error_code ec;
  const Services::StoragePaths sp;
  const fs::path bundled = sp.getBundledDataDir();
  if (fs::is_directory(bundled / "1525-CrystalServer", ec)) {
    return bundled;
  }
  const fs::path exe = sp.getExecutableDir();
  const fs::path cwd = fs::current_path(ec);
  for (const auto &cand : {cwd / "data", exe / "data", exe / ".." / "data",
                           exe / ".." / ".." / "data", cwd / ".." / "data"}) {
    ec.clear();
    if (fs::is_directory(cand / "1525-CrystalServer", ec)) {
      return cand.lexically_normal();
    }
  }
  return bundled;
}

struct LocalPlatformPaths final : Core::IPlatformPaths {
  fs::path base_dir;
  fs::path pref_dir;
  LocalPlatformPaths(fs::path base, fs::path pref)
      : base_dir(std::move(base)), pref_dir(std::move(pref)) {}
  fs::path getBaseDir() const override { return base_dir; }
  fs::path getPrefDir() const override { return pref_dir; }
};

struct ForceDynamicOverrideProvider final : Domain::ITileOverrideProvider {
  [[nodiscard]] bool hasOverridesInChunk(int32_t, int32_t,
                                         int16_t) const noexcept override {
    return true;
  }
  [[nodiscard]] const Domain::Tile *
  findOverrideTile(int32_t, int32_t, int16_t) const noexcept override {
    return nullptr;
  }
};

struct RealGpuWorldRig {
  TestHarness::ScopedTempDir tmp;
  LocalPlatformPaths platform_paths;
  Services::StoragePaths storage_paths;
  Services::SettingsRegistry settings_registry;
  Services::UserFeedback::FeedbackService feedback_service;
  ClientVersionManager version_manager;
  AppStateManager state_manager;
  Rendering::RenderingManager rendering_manager;
  AppLogic::MapTabManager tab_manager;
  Brushes::BrushSystem brush_system;
  AppLogic::CanvasModeCoordinator mode_coordinator;
  UIComponentContainer ui;
  DialogContainer dialogs;
  SearchMediator search_mediator;
  ReplaceMediator replace_mediator;
  AppLogic::SessionLifecycleManager session_lifecycle;
  std::unique_ptr<SessionWiringService> session_wiring;
  std::unique_ptr<AppLogic::CloseFlowCoordinator> close_flow;
  bool shutdown_done = false;
  // MUST BE LAST: joins background worker threads before any collaborator unwinds.
  AppLogic::OperationCoordinator op_coord;

  RealGpuWorldRig(std::string_view prefix, const fs::path &shader_dir)
      : tmp(prefix), platform_paths(tmp.path, tmp.path / "cfg"),
        storage_paths(&platform_paths), settings_registry(storage_paths),
        mode_coordinator(
            brush_system.getController(),
            AppLogic::CanvasModeCoordinator::makeTabSessionCallbacks(
                tab_manager)) {
    std::error_code ec;
    fs::create_directories(platform_paths.pref_dir, ec);
    require(settings_registry.load(), "SettingsRegistry::load failed");

    rendering_manager.setShaderDirectory(shader_dir);
    require(rendering_manager.initializeGpu(
                nullptr, Rendering::GpuDevice::Options{.debug_mode = true}),
            "RenderingManager::initializeGpu(headless) failed");
    rendering_manager.setTechnicalItemRegistry(
        &settings_registry.getTechnicalItems());
    brush_system.setConfigService(&settings_registry.getConfig());

    ui = UIFactory::create(UIFactoryContext{
        .settings_registry = settings_registry,
        .tab_manager = tab_manager,
        .mode_coordinator = mode_coordinator,
        .state_manager = state_manager,
        .brush_system = brush_system,
        .operation_coordinator = op_coord,
        .rendering_manager = &rendering_manager,
        .platform_manager = nullptr,
        .feedback_sink = &feedback_service,
        .storage_paths_override = storage_paths,
        .enable_visual_disk_cache = false,
    });

    session_wiring =
        std::make_unique<SessionWiringService>(SessionWiringService::Context{
            .version_manager = &version_manager,
            .rendering_manager = &rendering_manager,
            .tab_manager = &tab_manager,
            .view_settings = &settings_registry.getViewSettings(),
            .settings_registry = &settings_registry,
            .state_manager = &state_manager,
            .brush_system = &brush_system,
            .ui = &ui,
            .dialogs = &dialogs,
            .search_mediator = &search_mediator,
            .replace_mediator = &replace_mediator,
        });

    close_flow = std::make_unique<AppLogic::CloseFlowCoordinator>(
        AppLogic::CloseFlowCoordinator::Dependencies{
            .tab_manager = &tab_manager,
            .session_lifecycle = &session_lifecycle,
            .state_manager = &state_manager,
            .version_registry = &settings_registry.getVersionRegistry(),
            .app_settings = &settings_registry.getAppSettings(),
            .feedback_sink = &feedback_service,
            .hooks =
                AppLogic::CloseFlowCoordinator::ActionHooks{
                    .is_operation_blocking =
                        [this]() { return op_coord.isRunning(); },
                },
        });

    CallbackMediator::wireAll(makeContext());
  }

  ~RealGpuWorldRig() { cleanShutdown(); }

  RealGpuWorldRig(const RealGpuWorldRig &) = delete;
  RealGpuWorldRig &operator=(const RealGpuWorldRig &) = delete;

  [[nodiscard]] AppWiringContext makeContext() noexcept {
    return AppWiringContext{
        .state_manager = &state_manager,
        .version_manager = &version_manager,
        .tab_manager = &tab_manager,
        .settings_registry = &settings_registry,
        .brush_system = &brush_system,
        .mode_coordinator = &mode_coordinator,
        .rendering_manager = &rendering_manager,
        .platform_manager = nullptr,
        .feedback_service = &feedback_service,
        .ui = &ui,
        .dialogs = &dialogs,
        .session_lifecycle = &session_lifecycle,
        .session_wiring = session_wiring.get(),
        .close_flow = close_flow.get(),
        .operation_coordinator = &op_coord,
        .search_mediator = &search_mediator,
        .replace_mediator = &replace_mediator,
    };
  }

  void cleanShutdown() noexcept {
    if (shutdown_done) {
      return;
    }
    shutdown_done = true;
    op_coord.shutdown();
    if (close_flow) {
      close_flow->cancel();
    }
    dialogs.client_config_controller.close();
    dialogs.export_minimap_controller.cancelPending();
    dialogs.import_controller.cancelPending();
    dialogs.import_monsters_controller.cancelPending();
    dialogs.cleanup_controller.cancelPending();
    dialogs.map_parity_validator_controller.stopScan();
    dialogs.spawn_validator_dialog.resetSessionState();
    feedback_service.cancelAllPendingModals();
    ui.cancelPendingFileDialogs();

    if (rendering_manager.isGpuInitialized()) {
      if (auto *dev = rendering_manager.getGpuDevice(); dev && dev->isValid()) {
        (void)dev->waitForIdle();
      }
    }

    search_mediator.onClientUnloaded();
    replace_mediator.onClientUnloaded();
    if (ui.workspace_controller) {
      ui.workspace_controller->unbindSession();
    }
    PropertiesWiring::cancelAll(&dialogs);
    dialogs.set_outfit.close();
    (void)tab_manager.extractAllSessions();
    tab_manager.setClientData(nullptr);

    ui.releaseGpuResources();
    rendering_manager.release();
    brush_system.getRegistry().setClientDataService(nullptr);
    brush_system.getTilesetService().setClientDataService(nullptr);
    version_manager.releaseAll();
    rendering_manager.shutdownGpu();
  }
};

[[nodiscard]] bool hasNonUniformPixels(const std::vector<uint8_t> &rgba) {
  if (rgba.size() < 8u) {
    return false;
  }
  const uint8_t r0 = rgba[0], g0 = rgba[1], b0 = rgba[2], a0 = rgba[3];
  for (size_t i = 4u; i + 3u < rgba.size(); i += 4u) {
    if (rgba[i] != r0 || rgba[i + 1u] != g0 || rgba[i + 2u] != b0 ||
        rgba[i + 3u] != a0) {
      return true;
    }
  }
  return false;
}

bool testAsyncWorldOtbmLoadAndRender1525(const fs::path &client_dir,
                                         const fs::path &shader_dir) {
  const fs::path world_otbm = client_dir / "world.otbm";
  std::error_code ec;
  if (!fs::is_regular_file(world_otbm, ec)) {
    return false;
  }

  const fs::path data_root = findBundledDataDir();
  const fs::path pack_dir = data_root / "1525-CrystalServer";
  require(fs::is_regular_file(pack_dir / "materials.xml", ec),
          "Expected bundled data/1525-CrystalServer/materials.xml at " +
              Utils::fromUtf8Path(data_root));

  TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  RealGpuWorldRig rig("tme_local_async_world_1525", shader_dir);

  Domain::ClientVersion cv;
  cv.setIndex(3u);
  cv.setVersion(1525u);
  cv.setName("Tibia 15.25");
  cv.setClientPath(client_dir);
  cv.setDataSource(Domain::ItemDataSource::Protobuf);
  cv.setDataDirectory(Utils::fromUtf8Path(pack_dir));
  cv.setMetadataFile("assets/catalog-content.json");
  cv.setSpritesFile("assets/catalog-content.json");
  cv.setOtbMajor(4u);
  cv.setOtbVersion(4u);
  auto &registry = rig.settings_registry.getVersionRegistry();
  require(registry.addClient(cv), "Failed to register 15.25 client profile");
  const uint32_t idx = registry.getAllVersions().back()->getIndex();

  auto renderMapFrame = [&](Rendering::MapRenderer &renderer,
                            const Domain::ChunkedMap &map,
                            Rendering::RenderState &state, int vw, int vh,
                            const Rendering::AnimationTicks &ticks) {
    auto *dev = rig.rendering_manager.getGpuDevice();
    auto *staging = rig.rendering_manager.getStagingRing();
    require(dev != nullptr && dev->isValid() && staging != nullptr,
            "RenderingManager GPU context invalid");
    staging->reset();
    require(staging->mapBatch(true), "GpuStagingRing::mapBatch failed");
    SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(dev->handle());
    if (!cmd) {
      staging->unmapAll();
      throw std::runtime_error(
          std::string("SDL_AcquireGPUCommandBuffer failed: ") + SDL_GetError());
    }
    Rendering::GpuFrameContext fc;
    fc.beginFrame(dev->handle(), cmd, staging);
    renderer.render(fc, map, state, vw, vh, ticks);
    fc.endFrame();
    staging->unmapAll();
    Rendering::GpuFence fence(
        dev->handle(), SDL_SubmitGPUCommandBufferAndAcquireFence(cmd));
    require(static_cast<bool>(fence),
            std::string("SDL_SubmitGPUCommandBufferAndAcquireFence failed: ") +
                SDL_GetError());
    SDL_GPUFence *raw_fence = fence.get();
    require(SDL_WaitForGPUFences(dev->handle(), true, &raw_fence, 1u),
            std::string("SDL_WaitForGPUFences failed: ") + SDL_GetError());
  };

  auto renderIngameBoxFrame = [&](Domain::ChunkedMap &map,
                                  Rendering::MapRenderer &renderer,
                                  const Domain::Position &cursor_pos,
                                  const Rendering::AnimationTicks &ticks) {
    auto *dev = rig.rendering_manager.getGpuDevice();
    auto *pipelines = rig.rendering_manager.getPipelineCache();
    auto *staging = rig.rendering_manager.getStagingRing();
    require(dev != nullptr && pipelines != nullptr && staging != nullptr,
            "RenderingManager GPU resources missing for IngameBoxWindow");
    staging->reset();
    require(staging->mapBatch(true),
            "GpuStagingRing::mapBatch failed for IngameBoxWindow");
    SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(dev->handle());
    if (!cmd) {
      staging->unmapAll();
      throw std::runtime_error(
          std::string("SDL_AcquireGPUCommandBuffer failed: ") + SDL_GetError());
    }
    Rendering::GpuFrameContext fc;
    fc.beginFrame(dev->handle(), cmd, staging);
    rig.ui.ingame_box_window->setGpuContext(dev, pipelines, staging, &fc);
    struct ClearFrameCtxGuard {
      UI::IngameBoxWindow *win;
      Rendering::GpuDevice *d;
      Rendering::GpuPipelineCache *p;
      Rendering::GpuStagingRing *s;
      ~ClearFrameCtxGuard() {
        if (win) win->setGpuContext(d, p, s, nullptr);
      }
    } clear_fc{rig.ui.ingame_box_window.get(), dev, pipelines, staging};
    bool open_flag = true;
    rig.ui.ingame_box_window->setOpen(true);
    TestHarness::runImGuiFrame([&]() {
      rig.ui.ingame_box_window->render(
          &map, &renderer, rig.settings_registry.getViewSettings(), cursor_pos,
          &open_flag, &ticks);
    });
    rig.ui.ingame_box_window->setGpuContext(dev, pipelines, staging, nullptr);
    clear_fc.win = nullptr;
    fc.endFrame();
    staging->unmapAll();
    Rendering::GpuFence fence(
        dev->handle(), SDL_SubmitGPUCommandBufferAndAcquireFence(cmd));
    require(static_cast<bool>(fence),
            std::string("IngameBoxWindow submit failed: ") + SDL_GetError());
    SDL_GPUFence *raw_fence = fence.get();
    require(SDL_WaitForGPUFences(dev->handle(), true, &raw_fence, 1u),
            std::string("IngameBoxWindow wait fence failed: ") +
                SDL_GetError());
    require(open_flag, "IngameBoxWindow must stay open after headless render");
  };

  auto loadAndRenderCycle = [&](int pass_num) -> AppLogic::EditorSession::SessionID {
    rig.ui.map_operations->handleOpenRecentMap(world_otbm, idx, false, true);
    require(rig.op_coord.isRunning(),
            "Real 15.25 world.otbm load must start on OperationCoordinator");

    float prev_frac = 0.0f;
    uint64_t poll_jid = 0u;
    uint64_t poll_ver = 0u;
    Core::UserFeedback::ProgressSnapshot snap{};
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds{60};
    while (rig.op_coord.isRunning()) {
      require(std::chrono::steady_clock::now() < deadline,
              "Timed out waiting for async 15.25 world.otbm load");
      if (rig.op_coord.pollProgressSnapshot(poll_jid, poll_ver, snap)) {
        require(snap.fraction >= prev_frac - 1e-4f,
                "Two-stage async world.otbm progress regressed");
        prev_frac = std::max(prev_frac, snap.fraction);
      }
      rig.op_coord.tick();
      std::this_thread::sleep_for(std::chrono::milliseconds{2});
    }
    rig.op_coord.tick();

    require(rig.state_manager.isInState(AppStateManager::State::Editor) &&
                rig.tab_manager.getTabCount() == 1,
            "SessionWiringService::activateLoadedMap must enter Editor with 1 tab");

    auto *session = rig.tab_manager.getActiveSession();
    auto *cd = rig.version_manager.getClientData();
    auto *sm = rig.version_manager.getSpriteManager();
    auto *renderer = rig.rendering_manager.getRenderer();
    require(session != nullptr && session->getMap() != nullptr &&
                cd != nullptr && sm != nullptr && renderer != nullptr &&
                renderer->isInitialized(),
            "Wired session, client data, sprite manager, and MapRenderer must "
            "all be live after activateLoadedMap");
    auto *render_state = rig.rendering_manager.getRenderState(session->getID());
    require(render_state != nullptr,
            "RenderingManager must allocate RenderState for active session");
    require(cd->getItemDefinitionStore().isCatalogSealed(),
            "ItemDefinitionStore must be sealed after 15.25 load");
    require(cd->getItemTypeByServerId(80u) != nullptr &&
                cd->getItemTypeByServerId(89u) != nullptr,
            "Real 1525-CrystalServer/materials.xml metaitems 80..89 must exist");

    const Domain::Position cam_center = rig.ui.map_panel->getCameraCenter();
    const int cx = cam_center.x / Config::Performance::CHUNK_SIZE;
    const int cy = cam_center.y / Config::Performance::CHUNK_SIZE;
    size_t verified_items = 0;
    for (int dy = -1; dy <= 1; ++dy) {
      for (int dx = -1; dx <= 1; ++dx) {
        const Domain::Chunk *ch =
            session->getMap()->getChunk(cx + dx, cy + dy, cam_center.z);
        if (!ch) continue;
        ch->forEachTile([&](const Domain::Tile *t) {
          if (!t) return;
          if (const auto *g = t->getGround()) {
            require(g->getType() == cd->getItemTypeByServerId(g->getServerId()),
                    "Ground Item::getType() mismatch on wired 15.25 world.otbm");
            ++verified_items;
          }
          for (const auto &it : t->getItems()) {
            if (!it) continue;
            require(it->getType() == cd->getItemTypeByServerId(it->getServerId()),
                    "Stacked Item::getType() mismatch on wired 15.25 world.otbm");
            ++verified_items;
          }
        });
      }
    }
    require(verified_items > 100u,
            "Expected >100 verified live ItemType* pointers near camera center");

    auto &vs = rig.settings_registry.getViewSettings();
    vs.current_floor = cam_center.z;
    vs.zoom = 1.0f;
    renderer->setCameraPosition(static_cast<float>(cam_center.x),
                                static_cast<float>(cam_center.y));
    renderer->setFloor(cam_center.z);
    renderer->setZoom(1.0f);

    constexpr int W = 512, H = 512;
    Rendering::AnimationTicks ticks{};

    // 1. Drain async sprite loads completely (5s timeout) across cached renders
    //    so every visible sprite & outfit layer is resident in the atlas.
    renderer->setTileOverrideProvider(nullptr);
    const auto sprite_deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds{5};
    int zero_pending_frames = 0;
    while (zero_pending_frames < 2) {
      renderMapFrame(*renderer, *session->getMap(), *render_state, W, H, ticks);
      rig.version_manager.update();
      if (sm->getPendingLoadCount() == 0u) {
        ++zero_pending_frames;
      } else {
        zero_pending_frames = 0;
        require(std::chrono::steady_clock::now() < sprite_deadline,
                "Timed out waiting for async sprites to drain (remaining=" +
                    std::to_string(sm->getPendingLoadCount()) + ")");
        std::this_thread::sleep_for(std::chrono::milliseconds{5});
      }
    }
    require(sm->getPendingLoadCount() == 0u,
            "SpriteManager must have 0 pending loads before parity readback");
    require(renderer->getTexture() != nullptr,
            "MapRenderer cached render must produce valid output texture");
    std::vector<uint8_t> cached_px;
    require(Rendering::GpuReadback::downloadTextureRgba(
                *rig.rendering_manager.getGpuDevice(), renderer->getTexture(),
                static_cast<uint32_t>(W), static_cast<uint32_t>(H), cached_px),
            "GpuReadback failed for cached MapRenderer pass");
    require(hasNonUniformPixels(cached_px),
            "Cached MapRenderer pass rendered blank/uniform output");

    // 2. Dynamic GPU path via REAL MapRenderer::render (override provider)
    ForceDynamicOverrideProvider force_dynamic;
    renderer->setTileOverrideProvider(&force_dynamic);
    renderMapFrame(*renderer, *session->getMap(), *render_state, W, H, ticks);
    renderer->setTileOverrideProvider(nullptr);
    std::vector<uint8_t> dynamic_px;
    require(Rendering::GpuReadback::downloadTextureRgba(
                *rig.rendering_manager.getGpuDevice(), renderer->getTexture(),
                static_cast<uint32_t>(W), static_cast<uint32_t>(H), dynamic_px),
            "GpuReadback failed for dynamic MapRenderer pass");
    require(hasNonUniformPixels(dynamic_px),
            "Dynamic MapRenderer pass rendered blank/uniform output");
    const size_t parity_diffs = countPixelDiffs(cached_px, dynamic_px);
    require(parity_diffs == 0u,
            "Golden Rule violation: cached vs dynamic MapRenderer differed by " +
                std::to_string(parity_diffs) + " pixel(s) on real 15.25 world.otbm");

    // 3. Dismiss expected load warnings (Redux parity) and verify zero Error modals/status
    while (auto modal = rig.feedback_service.frontModal()) {
      require(modal->kind == Services::UserFeedback::ModalKind::Warnings,
              "Real 15.25 load/render must not enqueue unexpected Alert/Choice modals: " +
                  modal->title + " - " + modal->message);
      require(rig.feedback_service.resolveFrontWarnings(modal->id),
              "Failed to dismiss expected load warnings modal");
    }
    if (const auto active_status = rig.feedback_service.activeStatus()) {
      require(active_status->severity != Core::UserFeedback::Severity::Error,
              "Unexpected Severity::Error status during 15.25 load/render: " +
                  active_status->summary);
    }

    // 4. REAL IngameBoxWindow headless render over the live wired MapRenderer
    renderIngameBoxFrame(*session->getMap(), *renderer, cam_center, ticks);
    renderIngameBoxFrame(*session->getMap(), *renderer, cam_center, ticks);

    std::cout << "[LocalAssets 15.25 GPU] Pass #" << pass_num
              << " real wired load + MapRenderer(cached+dynamic) + "
                 "IngameBoxWindow verified ("
              << verified_items << " live ItemType* pointers, center=("
              << cam_center.x << "," << cam_center.y << "," << cam_center.z
              << "))\n";
    return session->getID();
  };

  // Pass 1: Cold load -> SessionWiringService::activateLoadedMap -> GPU render
  const auto first_sid = loadAndRenderCycle(1);

  // Full workspace teardown via REAL SessionWiringService::closeAllAndReturnToStartup
  // (exercises unbindSession + destroyPendingSessions + deactivateWorkspace!)
  rig.session_wiring->closeAllAndReturnToStartup(rig.session_lifecycle);
  require(rig.state_manager.isInStartupState() &&
              rig.tab_manager.getTabCount() == 0 &&
              rig.version_manager.getClientData() == nullptr &&
              rig.version_manager.getSpriteManager() == nullptr &&
              rig.rendering_manager.getRenderer() == nullptr &&
              rig.rendering_manager.getRenderState(first_sid) == nullptr,
          "SessionWiringService::closeAllAndReturnToStartup / "
          "deactivateWorkspace must cleanly release all workspace GPU & "
          "client resources");

  // Pass 2: ABA Reload world.otbm a second time and render again!
  const auto second_sid = loadAndRenderCycle(2);
  require(second_sid != first_sid,
          "Reloaded session must receive a fresh SessionID (ABA safety)");

  rig.cleanShutdown();
  return true;
}

} // namespace

int main() {
  try {
    const auto root_dir =
        TestSupport::LocalAssets::requireLocalAssetsRootOrSkip(
            "LocalAssetsGpuTests");
    if (!root_dir.has_value()) {
      return TestSupport::LocalAssets::kSkipReturnCode;
    }

    const fs::path client_dir = *root_dir / "tibia-client-15.25.0a00a0";
    const fs::path catalog_path = client_dir / "assets" / "catalog-content.json";
    std::error_code ec;
    if (!fs::exists(catalog_path, ec)) {
      return TestSupport::LocalAssets::reportSkippedDataset(
          "LocalAssetsGpuTests",
          "tibia-client-15.25.0a00a0/assets/catalog-content.json not found under " +
              MapEditor::Utils::fromUtf8Path(*root_dir));
    }

    const auto shader_dir = Services::StoragePaths{}.findBundledShadersDir();
    {
      TestSupport::GpuTestContext ctx(true);
      Rendering::GpuPipelineCache pipelines;
      require(pipelines.initialize(ctx.device().handle(), shader_dir),
              "GpuPipelineCache::initialize failed");
      Rendering::GpuStagingRing staging;
      require(staging.initialize(ctx.device().handle()),
              "GpuStagingRing::initialize failed");

      testLargeSprite1525Gpu(ctx, catalog_path);
      testReal1525IdleAnimatedCreatureParity(ctx, pipelines, staging, client_dir);

      staging.shutdown();
      pipelines.shutdown();
      ctx.assertZeroValidationErrors();
    }

    bool ran_world = false;
    {
      // Capture SDL_GPU / D3D12 validation messages without creating a second
      // competing SDL_GPUDevice (which would trigger false D3D12 live-object
      // warnings on the shared per-adapter ID3D12Device when rig shuts down).
      struct ScopedGpuValidationCapture {
        SDL_LogOutputFunction prev_fn = nullptr;
        void *prev_userdata = nullptr;
        SDL_LogPriority prev_prio = SDL_LOG_PRIORITY_INFO;
        bool video_init = false;
        std::mutex mu;
        std::vector<std::string> errors;

        ScopedGpuValidationCapture() {
          video_init = SDL_InitSubSystem(SDL_INIT_VIDEO);
          SDL_GetLogOutputFunction(&prev_fn, &prev_userdata);
          prev_prio = SDL_GetLogPriority(SDL_LOG_CATEGORY_GPU);
          SDL_SetLogPriority(SDL_LOG_CATEGORY_GPU, SDL_LOG_PRIORITY_INFO);
          SDL_SetLogOutputFunction(&logHook, this);
        }
        ~ScopedGpuValidationCapture() {
          SDL_SetLogOutputFunction(prev_fn, prev_userdata);
          SDL_SetLogPriority(SDL_LOG_CATEGORY_GPU, prev_prio);
          if (video_init) {
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
          }
        }
        static void SDLCALL logHook(void *ud, int cat, SDL_LogPriority prio,
                                    const char *msg) {
          auto *self = static_cast<ScopedGpuValidationCapture *>(ud);
          if (!self) return;
          if (self->prev_fn) self->prev_fn(self->prev_userdata, cat, prio, msg);
          if (cat != SDL_LOG_CATEGORY_GPU || !msg) return;
          const std::string_view sv(msg);
          if (sv.find("WinPixEventRuntime.dll") != std::string_view::npos) {
            return;
          }
          if (prio >= SDL_LOG_PRIORITY_ERROR ||
              (prio == SDL_LOG_PRIORITY_WARN &&
               (sv.find("D3D12") != std::string_view::npos ||
                sv.find("validation") != std::string_view::npos ||
                sv.find("Validation") != std::string_view::npos ||
                sv.find("VUID-") != std::string_view::npos ||
                sv.find("ERROR") != std::string_view::npos ||
                sv.find("WARNING") != std::string_view::npos ||
                sv.find("SDL_GPU") != std::string_view::npos))) {
            std::lock_guard<std::mutex> lock(self->mu);
            self->errors.emplace_back(msg);
          }
        }
        void assertZeroErrors() {
          std::lock_guard<std::mutex> lock(mu);
          if (errors.empty()) return;
          std::string joined = "SDL_GPU validation errors detected (" +
                               std::to_string(errors.size()) + "):\n";
          for (const auto &e : errors) joined += "  " + e + "\n";
          throw std::runtime_error(joined);
        }
      } validation_capture;

      ran_world = testAsyncWorldOtbmLoadAndRender1525(client_dir, shader_dir);
      validation_capture.assertZeroErrors();
    }

    std::cout << "LocalAssetsGpuTests PASSED (" << (ran_world ? 3 : 2)
              << " local GPU asset checks executed)\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "LocalAssetsGpuTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
