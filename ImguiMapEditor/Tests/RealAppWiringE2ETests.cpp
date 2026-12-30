#include "Application/AppStateManager.h"
#include "Application/AppWiringContext.h"
#include "Application/CallbackMediator.h"
#include "Application/ClientVersionManager.h"
#include "Application/Coordination/CanvasModeCoordinator.h"
#include "Application/Coordination/CloseFlowCoordinator.h"
#include "Application/Coordination/OperationCoordinator.h"
#include "Application/DialogContainer.h"
#include "Application/EditorSession.h"
#include "Application/Frame/RenderOrchestrator.h"
#include "Application/MapOperationHandler.h"
#include "Application/MapTabManager.h"
#include "Application/PersistenceManager.h"
#include "Application/PlatformManager.h"
#include "Application/PropertiesWiring.h"
#include "Application/ReplaceMediator.h"
#include "Application/SearchMediator.h"
#include "Application/SessionLifecycleManager.h"
#include "Application/SessionWiringService.h"
#include "Application/UIComponentContainer.h"
#include "Application/UIFactory.h"
#include "Brushes/BrushSystem.h"
#include "Controllers/ReplaceController.h"
#include "Controllers/StartupController.h"
#include "Controllers/WorkspaceController.h"
#include "Core/Feedback/IFeedbackSink.h"
#include "Core/IPlatformPaths.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/Creature.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/MapInstance.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Position.h"
#include "Domain/Spawn.h"
#include "IO/Otbm/OtbmWriter.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/Map/MapBackupService.h"
#include "Services/Map/MapSavingService.h"
#include "Services/SecondaryClientData.h"
#include "Services/SettingsRegistry.h"
#include "Services/StoragePaths.h"
#include "Tests/MockFileDialogService.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "Tests/TestTempDir.h"
#include "UI/Map/MapPanel.h"
#include "UI/Windows/MinimapWindow.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <future>
#include <imgui.h>
#include <imgui_internal.h>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor;
using Core::UserFeedback::AsyncOperationSpec;
using Core::UserFeedback::IProgressReporter;
using Core::UserFeedback::JobState;
using Core::UserFeedback::Severity;
using PropertiesUiTestSupport::activateItem;
using PropertiesUiTestSupport::activePopupWindow;
using PropertiesUiTestSupport::findTabItemId;
using PropertiesUiTestSupport::findWindowByLeaf;
using PropertiesUiTestSupport::findWindowContaining;
using PropertiesUiTestSupport::require;
using PropertiesUiTestSupport::selectComboOption;
using PropertiesUiTestSupport::setInputTextValue;
using Services::UserFeedback::ModalKind;

constexpr uint32_t kSyntheticDatSig = 0x12345678u;
constexpr uint32_t kSyntheticSprSig = 0x87654321u;

struct TempPlatformPaths final : Core::IPlatformPaths {
  fs::path base_dir;
  fs::path pref_dir;
  TempPlatformPaths(fs::path base, fs::path pref)
      : base_dir(std::move(base)), pref_dir(std::move(pref)) {}
  fs::path getBaseDir() const override { return base_dir; }
  fs::path getPrefDir() const override { return pref_dir; }
};

void writeBinaryFile(const fs::path &path, std::string_view data) {
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  require(out.is_open(),
          "Failed to open file for writing: " + Utils::fromUtf8Path(path));
  out.write(data.data(), static_cast<std::streamsize>(data.size()));
  out.close();
  require(out.good(), "Failed writing file: " + Utils::fromUtf8Path(path));
}

void writeMinimalDatSprAndOtb(const fs::path &client_dir) {
  auto appendU16 = [](std::vector<uint8_t> &b, uint16_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
  };
  auto appendU32 = [](std::vector<uint8_t> &b, uint32_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 16u) & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 24u) & 0xFFu));
  };

  // Minimal Format1057 DAT: items 100 (ground), 101 (ground border), 102, 103
  std::vector<uint8_t> dat;
  appendU32(dat, kSyntheticDatSig);
  appendU16(dat, 103u);
  appendU16(dat, 0u);
  appendU16(dat, 0u);
  appendU16(dat, 0u);
  for (uint16_t id = 100u; id <= 103u; ++id) {
    if (id == 100u || id == 101u) {
      dat.push_back(0x00u); // GROUND
      appendU16(dat, 100u);
    }
    dat.push_back(0xFFu); // End of flags
    dat.push_back(1u);    // width
    dat.push_back(1u);    // height
    dat.push_back(1u);    // layers
    dat.push_back(1u);    // pattern_x
    dat.push_back(1u);    // pattern_y
    dat.push_back(1u);    // pattern_z
    dat.push_back(1u);    // frames
    appendU32(dat, static_cast<uint32_t>(id - 99u));
  }
  writeBinaryFile(client_dir / "Tibia.dat",
                  std::string_view(reinterpret_cast<const char *>(dat.data()),
                                   dat.size()));

  // Minimal extended SPR header with 4 empty sprite slots
  std::vector<uint8_t> spr;
  appendU32(spr, kSyntheticSprSig);
  appendU32(spr, 4u);
  for (int i = 0; i < 4; ++i) {
    appendU32(spr, 0u);
  }
  writeBinaryFile(client_dir / "Tibia.spr",
                  std::string_view(reinterpret_cast<const char *>(spr.data()),
                                   spr.size()));

  // Minimal valid OTBI items.otb mapping server_id == client_id for 100..103
  auto appendEsc = [](std::vector<uint8_t> &b, uint8_t v) {
    if (v == 0xFDu || v == 0xFEu || v == 0xFFu) {
      b.push_back(0xFDu);
    }
    b.push_back(v);
  };
  auto appendEscU16 = [&](std::vector<uint8_t> &b, uint16_t v) {
    appendEsc(b, static_cast<uint8_t>(v & 0xFFu));
    appendEsc(b, static_cast<uint8_t>((v >> 8u) & 0xFFu));
  };
  auto appendEscU32 = [&](std::vector<uint8_t> &b, uint32_t v) {
    appendEsc(b, static_cast<uint8_t>(v & 0xFFu));
    appendEsc(b, static_cast<uint8_t>((v >> 8u) & 0xFFu));
    appendEsc(b, static_cast<uint8_t>((v >> 16u) & 0xFFu));
    appendEsc(b, static_cast<uint8_t>((v >> 24u) & 0xFFu));
  };

  std::vector<uint8_t> otb{'O', 'T', 'B', 'I'};
  otb.push_back(0xFEu); // Root node start
  appendEsc(otb, 0x00u);
  appendEscU32(otb, 0u);
  appendEsc(otb, 0x01u); // ROOT_ATTR_VERSION
  appendEscU16(otb, 12u);
  appendEscU32(otb, 3u);  // major
  appendEscU32(otb, 57u); // minor
  appendEscU32(otb, 1u);  // build
  for (uint16_t id = 100u; id <= 103u; ++id) {
    otb.push_back(0xFEu);
    appendEsc(otb, (id == 100u || id == 101u) ? 1u : 0u); // group
    appendEscU32(otb, 0u);                                // flags
    appendEsc(otb, 0x10u);                                // ServerId
    appendEscU16(otb, 2u);
    appendEscU16(otb, id);
    appendEsc(otb, 0x11u); // ClientId
    appendEscU16(otb, 2u);
    appendEscU16(otb, id);
    otb.push_back(0xFFu);
  }
  otb.push_back(0xFFu); // Root node end
  writeBinaryFile(client_dir / "items.otb",
                  std::string_view(reinterpret_cast<const char *>(otb.data()),
                                   otb.size()));
}

void writeSyntheticDataPack(const fs::path &data_root,
                            std::string_view pack_name) {
  const fs::path pack_dir = data_root / Utils::toUtf8Path(pack_name);
  writeBinaryFile(
      pack_dir / "borders.xml",
      "<materials>\n"
      "  <border id=\"1\" type=\"optional\" group=\"1\">\n"
      "    <borderitem edge=\"n\" item=\"101\"/>\n"
      "  </border>\n"
      "</materials>\n");
  writeBinaryFile(
      pack_dir / "brushes.xml",
      "<materials>\n"
      "  <brush name=\"e2e_grass\" type=\"ground\" server_lookid=\"100\">\n"
      "    <item id=\"100\" chance=\"10\"/>\n"
      "    <border align=\"outer\" id=\"1\" ground_equivalent=\"100\"/>\n"
      "  </brush>\n"
      "</materials>\n");
  writeBinaryFile(
      pack_dir / "palettes.xml",
      "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
      "<palettes>\n"
      "  <palette name=\"Terrain\"><tileset/></palette>\n"
      "  <palette name=\"Raw\"><tileset/></palette>\n"
      "</palettes>\n");
  writeBinaryFile(
      pack_dir / "creatures.xml",
      "<creatures>\n"
      "  <creature name=\"Orc\" type=\"monster\" looktype=\"1\"/>\n"
      "</creatures>\n");
  writeBinaryFile(
      pack_dir / "materials.xml",
      "<materials>\n"
      "  <metaitem id=\"80\"/>\n"
      "  <metaitem id=\"81\"/>\n"
      "  <metaitem id=\"82\"/>\n"
      "  <metaitem id=\"83\"/>\n"
      "  <metaitem id=\"84\"/>\n"
      "  <metaitem id=\"85\"/>\n"
      "  <metaitem id=\"86\"/>\n"
      "  <metaitem id=\"87\"/>\n"
      "  <metaitem id=\"88\"/>\n"
      "  <metaitem id=\"89\"/>\n"
      "  <borders><include file=\"borders.xml\"/></borders>\n"
      "  <brushes><include file=\"brushes.xml\"/></brushes>\n"
      "  <creatures><include file=\"creatures.xml\"/></creatures>\n"
      "</materials>\n");
}

uint64_t findGuaranteedDeadPid() {
  // Keep within signed 32-bit pid_t range so POSIX ::kill(pid, 0) executes
  // cleanly on Linux CI as well as Windows OpenProcess.
  for (uint64_t candidate = 2000000000ull; candidate < 2000002000ull;
       candidate += 4ull) {
    if (!Services::MapBackupService::isMarkerProcessAlive(candidate, 0u, 0u)) {
      return candidate;
    }
  }
  throw std::runtime_error("Could not find a dead PID for crash recovery test");
}

/**
 * Real production wiring rig assembling the exact Application collaborator
 * graph (UIFactory + SessionWiringService + CloseFlowCoordinator +
 * CallbackMediator::wireAll + OperationCoordinator + FeedbackService +
 * RenderOrchestrator) inside an isolated ScopedTempDir with ZERO stubs.
 *
 * Member declaration order strictly places OperationCoordinator LAST so its
 * std::jthread joins BEFORE any collaborator unwinds on exception.
 */
struct RealAppWiringRig {
  TestHarness::ScopedTempDir tmp;
  TempPlatformPaths platform_paths;
  Services::StoragePaths storage_paths;
  TestSupport::MockFileDialogService mock_file_dialogs;
  Services::SettingsRegistry settings_registry;
  Services::UserFeedback::FeedbackService feedback_service;
  ClientVersionManager version_manager;
  AppStateManager state_manager;
  Rendering::RenderingManager rendering_manager;
  AppLogic::MapTabManager tab_manager;
  RenderOrchestrator render_orchestrator;
  Brushes::BrushSystem brush_system;
  AppLogic::CanvasModeCoordinator mode_coordinator;
  UIComponentContainer ui;
  DialogContainer dialogs;
  SearchMediator search_mediator;
  ReplaceMediator replace_mediator;
  AppLogic::SessionLifecycleManager session_lifecycle;
  std::unique_ptr<SessionWiringService> session_wiring;
  std::unique_ptr<AppLogic::CloseFlowCoordinator> close_flow;
  bool quit_requested = false;
  bool shutdown_done = false;
  // Declared LAST so ~OperationCoordinator joins worker threads first.
  AppLogic::OperationCoordinator op_coord;

  explicit RealAppWiringRig(
      std::string_view temp_prefix,
      std::chrono::milliseconds modal_delay =
          AppLogic::OperationCoordinator::kDefaultDeferredOpenDelay,
      AppLogic::OperationCoordinator::ClockFn clock_fn = {})
      : tmp(temp_prefix), platform_paths(tmp.path, tmp.path / "cfg"),
        storage_paths(&platform_paths), settings_registry(storage_paths),
        mode_coordinator(
            brush_system.getController(),
            AppLogic::CanvasModeCoordinator::makeTabSessionCallbacks(
                tab_manager)),
        op_coord(modal_delay, std::move(clock_fn)) {
    std::error_code ec;
    fs::create_directories(platform_paths.pref_dir, ec);
    require(settings_registry.load(), "SettingsRegistry::load failed");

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

    ui.map_operations->setFileDialogService(&mock_file_dialogs);
    ui.startup_controller->setFileDialogService(&mock_file_dialogs);
    ui.minimap_window->setFileDialogService(&mock_file_dialogs);
    dialogs.import_map.setFileDialogService(&mock_file_dialogs);
    dialogs.import_monsters.setFileDialogService(&mock_file_dialogs);
    dialogs.export_minimap.setFileDialogService(&mock_file_dialogs);
    dialogs.client_config.setFileDialogService(&mock_file_dialogs);
    dialogs.preferences.setFileDialogService(&mock_file_dialogs);

    feedback_service.setShowLoadWarningsDialogPreference(
        settings_registry.getAppSettings().showLoadWarningsDialog);
    feedback_service.setCallbacks({
        .set_show_load_warnings_dialog =
            [this](bool show) {
              settings_registry.getAppSettings().showLoadWarningsDialog = show;
              PersistenceManager::savePreferences(settings_registry,
                                                  &brush_system,
                                                  &version_manager);
            },
        .get_warnings_log_paths =
            [cfg = storage_paths.getUserConfigDir()]() {
              return std::vector<fs::path>{cfg / "load-warnings.log"};
            },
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
                    .quit_application = [this]() { quit_requested = true; },
                    .is_operation_blocking =
                        [this]() { return op_coord.isBlockingUi(); },
                },
        });

    CallbackMediator::wireAll(makeContext());
  }

  ~RealAppWiringRig() { cleanShutdown(); }

  RealAppWiringRig(const RealAppWiringRig &) = delete;
  RealAppWiringRig &operator=(const RealAppWiringRig &) = delete;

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

  uint32_t registerSyntheticClient(const fs::path &client_dir,
                                   std::string_view pack_name = "e2e_pack") {
    writeMinimalDatSprAndOtb(client_dir);
    writeSyntheticDataPack(tmp.path / "data", pack_name);

    Domain::ClientVersion cv;
    cv.setIndex(1u);
    cv.setVersion(1098u);
    cv.setName("Synthetic E2E 1098");
    cv.setClientPath(client_dir);
    cv.setDataSource(Domain::ItemDataSource::DAT);
    cv.setDataDirectory(std::string(pack_name));
    cv.setDatFormat(Domain::DatFormat::Format1057);
    cv.setExtendedOverride(true);
    cv.setFrameDurationsOverride(false);
    cv.setFrameGroupsOverride(false);
    cv.setDatSignature(kSyntheticDatSig);
    cv.setSprSignature(kSyntheticSprSig);
    cv.setOtbMajor(3u);
    cv.setOtbVersion(57u);

    auto &reg = settings_registry.getVersionRegistry();
    require(reg.addClient(cv), "Failed to register synthetic client profile");
    return reg.getAllVersions().back()->getIndex();
  }

  void drainOperations(int max_ms = 15000) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds{max_ms};
    while (op_coord.isRunning()) {
      require(std::chrono::steady_clock::now() < deadline,
              "Timed out waiting for OperationCoordinator to become idle");
      op_coord.tick();
      feedback_service.tick(std::chrono::steady_clock::now());
      version_manager.update(&feedback_service);
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    op_coord.tick();
  }

  void processDeferred() {
    if (close_flow) {
      close_flow->processDeferredCommit();
    }
    session_lifecycle.processDeferredActions(
        tab_manager, rendering_manager, ui.workspace_controller.get(),
        state_manager, [this]() {
          if (session_wiring) {
            session_wiring->deactivateWorkspace();
          }
        });
  }

  void renderHeadlessFrame() {
    ImGui::NewFrame();
    render_orchestrator.render(makeContext());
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
    dialogs.feedback_modal_host.cancelPendingDialogs();
    dialogs.export_minimap_controller.cancelPending();
    dialogs.import_controller.cancelPending();
    dialogs.import_monsters_controller.cancelPending();
    dialogs.cleanup_controller.cancelPending();
    dialogs.map_parity_validator_controller.stopScan();
    dialogs.spawn_validator_dialog.resetSessionState();
    feedback_service.cancelAllPendingModals();
    ui.cancelPendingFileDialogs();

    search_mediator.onClientUnloaded();
    replace_mediator.onClientUnloaded();
    if (ui.workspace_controller) {
      ui.workspace_controller->unbindSession();
    }
    PropertiesWiring::cancelAll(&dialogs);
    dialogs.set_outfit.close();
    (void)tab_manager.extractAllSessions();
    tab_manager.setClientData(nullptr);

    render_orchestrator.shutdown();
    ui.releaseGpuResources();
    rendering_manager.release();
    brush_system.getRegistry().setClientDataService(nullptr);
    brush_system.getTilesetService().setClientDataService(nullptr);
    version_manager.releaseAll();
  }
};

void writeSimpleTestMap(const fs::path &map_path) {
  std::error_code ec;
  fs::create_directories(map_path.parent_path(), ec);
  Domain::ChunkedMap map;
  map.createNew(64, 64, 1098, 2, 3, 57, "Real E2E map");
  auto *t1 = map.getOrCreateTile(10, 10, 7);
  t1->setGround(std::make_unique<Domain::Item>(100u));
  t1->addItem(std::make_unique<Domain::Item>(101u));
  t1->addItem(std::make_unique<Domain::Item>(102u));
  auto *t2 = map.getOrCreateTile(11, 10, 7);
  t2->setGround(std::make_unique<Domain::Item>(100u));
  const auto wr = IO::OtbmWriter::write(map_path, map);
  require(wr.success, "Failed writing test OTBM map: " + wr.error);
}

// ============================================================================
// Scenario 1: Full Production Lifecycle
// Startup -> Async OTBM Load (materials.xml/<metaitem>) -> Dirty Edit ->
// Real Async Save -> CloseFlow ReturnToStartup -> Reload -> Clean Shutdown
// ============================================================================
void testScenario1FullProductionLifecycle() {
  TestHarness::ScopedHeadlessImGui imgui(ImVec2(1440.0f, 900.0f));
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;

  RealAppWiringRig rig("tme_real_e2e_lifecycle");
  const fs::path client_dir = rig.tmp.path / "client";
  const uint32_t client_idx = rig.registerSyntheticClient(client_dir);
  const fs::path map_path = rig.tmp.path / "maps" / "e2e_world.otbm";
  writeSimpleTestMap(map_path);

  require(rig.state_manager.isInStartupState(), "Must begin in Startup state");

  // 1. Open through REAL MapOperationHandler -> MapLoadingService ->
  //    OperationCoordinator -> CallbackMediator -> SessionWiringService.
  rig.ui.map_operations->handleOpenRecentMap(map_path, client_idx, true, true);
  require(rig.op_coord.isRunning(),
          "Async OTBM load must run on real OperationCoordinator");
  rig.drainOperations();

  require(rig.state_manager.isInState(AppStateManager::State::Editor),
          "Must transition to Editor state after real async load");
  require(rig.tab_manager.getTabCount() == 1, "Expected 1 active tab");

  auto *cd = rig.version_manager.getClientData();
  require(cd != nullptr, "ClientVersionManager must own ClientDataService");
  require(cd->getItemDefinitionStore().isCatalogSealed(),
          "ItemDefinitionStore must be sealed after Stage-1 materials commit");

  for (uint16_t meta_id = 80u; meta_id <= 89u; ++meta_id) {
    require(cd->getItemTypeByServerId(meta_id) != nullptr,
            "MetaItem must resolve by server_id");
    bool in_items = false;
    for (const auto &entry : cd->getItemDefinitionStore().getItemTypes()) {
      if (entry.server_id == meta_id) {
        in_items = true;
        break;
      }
    }
    require(in_items,
            "MetaItem must be present in ItemDefinitionStore::getItemTypes()");
  }

  auto *session = rig.tab_manager.getActiveSession();
  require(session != nullptr && session->getMap() != nullptr,
          "Active session and map must be valid");
  size_t checked_items = 0;
  session->getMap()->forEachTile([&](const Domain::Tile *t) {
    if (!t) return;
    if (const auto *g = t->getGround()) {
      require(g->getType() == cd->getItemTypeByServerId(g->getServerId()),
              "Ground Item::type_ pointer must match ItemDefinitionStore");
      ++checked_items;
    }
    for (const auto &it : t->getItems()) {
      if (!it) continue;
      require(it->getType() == cd->getItemTypeByServerId(it->getServerId()),
              "Stacked Item::type_ pointer must match ItemDefinitionStore");
      ++checked_items;
    }
  });
  require(checked_items >= 3u, "Expected verified live items on loaded map");

  // Open session-bound dialogs to verify deactivateWorkspace closes/detaches all
  rig.dialogs.set_outfit.open(Domain::PreviewPlayerProfile{}, nullptr);
  rig.dialogs.import_map.show();
  rig.dialogs.export_minimap.show(Utils::fromUtf8Path(rig.tmp.path), "mm", 7);
  rig.dialogs.spawn_validator_dialog.open(false);
  require(rig.dialogs.set_outfit.isOpen() && rig.dialogs.import_map.isOpen() &&
              rig.dialogs.export_minimap.isOpen() &&
              rig.dialogs.spawn_validator_dialog.isOpen(),
          "Session dialogs must open prior to workspace deactivation");

  // 2. Dirty edit + CloseFlowCoordinator ReturnToStartup + REAL async save
  auto *edit_tile = session->getMap()->getOrCreateTile(11, 10, 7);
  auto added = std::make_unique<Domain::Item>(103u);
  added->setType(cd->getItemTypeByServerId(103u));
  edit_tile->addItem(std::move(added));
  session->setModified(true);
  const auto sid = session->getID();

  rig.settings_registry.getAppSettings().editorCloseAction =
      Services::EditorCloseAction::ReturnToStartupMenu;
  rig.close_flow->requestWindowClose();
  require(rig.close_flow->state() ==
              AppLogic::CloseFlowCoordinator::State::PromptingMaps,
          "CloseFlow must prompt for dirty map");

  const auto save_prompt = rig.feedback_service.frontModal();
  require(save_prompt != nullptr && save_prompt->kind == ModalKind::Choice &&
              save_prompt->title == "Unsaved Changes",
          "Expected 'Unsaved Changes' choice modal");
  require(rig.feedback_service.resolveFrontChoice(0u, save_prompt->id),
          "Resolving [Save] on Unsaved Changes failed");

  // Worker completion drains strictly on main thread in tick(), so right after
  // starting async save the OperationCoordinator MUST hold the session lock!
  require(rig.op_coord.isRunning() && rig.op_coord.getLockedSessionId() == sid,
          "Real MapSaveCoordinator::performSaveAsync must lock active session "
          "on OperationCoordinator");
  rig.drainOperations();
  require(rig.close_flow->state() ==
              AppLogic::CloseFlowCoordinator::State::ReadyToCommit,
          "CloseFlow must advance to ReadyToCommit after async save completes");

  rig.processDeferred();

  // 3. Verify clean return to Startup & P2-9 secondary-client provider intact
  require(rig.state_manager.isInStartupState() && !rig.quit_requested,
          "ReturnToStartupMenu must transition back to Startup without exit");
  require(rig.tab_manager.getTabCount() == 0, "All tabs must be closed");
  require(rig.version_manager.getClientData() == nullptr &&
              rig.version_manager.getSpriteManager() == nullptr,
          "ClientVersionManager must release primary client resources");
  require(!rig.dialogs.set_outfit.isOpen() &&
              !rig.dialogs.spawn_validator_dialog.isOpen() &&
              !rig.dialogs.spawn_validator_dialog.isScanning() &&
              !rig.dialogs.import_map.isOpen() &&
              !rig.dialogs.export_minimap.isOpen(),
          "deactivateWorkspace must close/detach session dialogs");

  // P2-9 regression: verify dialogs.preferences secondary-client provider is
  // STILL bound to version_manager after deactivateWorkspace()!
  {
    auto sec = std::make_unique<Services::SecondaryClientData>();
    const auto sres = sec->loadFromFolder(
        client_dir, rig.settings_registry.getVersionRegistry());
    require(sres.success, "Synthetic secondary client load failed: " + sres.error);
    rig.version_manager.setSecondaryClient(std::move(sec));

    rig.dialogs.preferences.show();
    rig.renderHeadlessFrame();
    rig.renderHeadlessFrame();
    ImGuiWindow *prefs_win = findWindowContaining("###PreferencesDialog");
    require(prefs_win != nullptr, "PreferencesDialog must open in Startup");
    const ImGuiID sec_tab = findTabItemId(prefs_win, 2);
    require(sec_tab != 0, "Secondary Client tab must exist");
    activateItem(prefs_win, sec_tab, [&]() { rig.renderHeadlessFrame(); });

    imgui.clipboard.clear();
    ImGui::NewFrame();
    ImGui::LogToClipboard(0);
    rig.render_orchestrator.render(rig.makeContext());
    require(imgui.clipboard.find("Secondary Client Active") !=
                std::string::npos,
            "P2-9 regression: PreferencesDialog secondary-client provider must "
            "remain bound after deactivateWorkspace()");
    activateItem(prefs_win, prefs_win->GetID(ICON_FA_XMARK " Close"),
                 [&]() { rig.renderHeadlessFrame(); });
    require(!rig.dialogs.preferences.isOpen(),
            "PreferencesDialog must close cleanly before reload");
    rig.version_manager.clearSecondaryClient();
  }

  // 4. Reload saved map a second time through the exact same REAL pipeline
  rig.ui.map_operations->handleOpenRecentMap(map_path, client_idx, true, true);
  require(rig.op_coord.isRunning(), "Second async OTBM load must run async");
  rig.drainOperations();

  require(rig.state_manager.isInState(AppStateManager::State::Editor) &&
              rig.tab_manager.getTabCount() == 1,
          "Reloaded map must re-enter Editor state with 1 tab");
  auto *cd2 = rig.version_manager.getClientData();
  auto *reloaded_map = rig.tab_manager.getActiveSession()->getMap();
  require(cd2 != nullptr && cd2->getItemDefinitionStore().isCatalogSealed() &&
              reloaded_map != nullptr,
          "Reloaded client catalog must be sealed and map valid");
  const auto *persisted_tile = reloaded_map->getTile(11, 10, 7);
  require(persisted_tile != nullptr && persisted_tile->getItemCount() == 1u &&
              persisted_tile->getItem(0)->getServerId() == 103u &&
              persisted_tile->getItem(0)->getType() ==
                  cd2->getItemTypeByServerId(103u),
          "Mutated tile item 103 must persist across async save and reload "
          "with valid ItemType*");

  // 4b. Exercise async MockFileDialogService -> MapSaveCoordinator Save As
  const fs::path save_as_path = rig.tmp.path / "maps" / "e2e_world_copy.otbm";
  rig.mock_file_dialogs.setNextSavePath(save_as_path);
  rig.ui.map_operations->handleSaveAsMap();
  rig.mock_file_dialogs.drainMainThreadCallbacks();
  require(rig.op_coord.isRunning(),
          "Save As via MockFileDialogService must run async save on OperationCoordinator");
  rig.drainOperations();
  std::error_code copy_ec;
  require(fs::is_regular_file(save_as_path, copy_ec) && !copy_ec,
          "Save As via MockFileDialogService must write target OTBM file");

  // 5. Explicit clean shutdown order (extractAllSessions before releaseAll)
  rig.cleanShutdown();
  require(rig.tab_manager.getTabCount() == 0 &&
              rig.rendering_manager.getRenderer() == nullptr &&
              rig.version_manager.getClientData() == nullptr &&
              !rig.op_coord.isRunning(),
          "Clean shutdown must release sessions, renderer, and client data");
  std::cout << "[PASS] Scenario 1: Full production lifecycle (load -> edit -> "
               "async save -> close -> reload -> shutdown)\n";
}

// ============================================================================
// Scenario 2: Real RenderOrchestrator Read-Freeze & Top-Most Modal Arbitration
// ============================================================================
void testScenario2RenderOrchestratorReadFreezeAndModalArbitration() {
  TestHarness::ScopedHeadlessImGui imgui(ImVec2(1440.0f, 900.0f));
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;

  using Clock = AppLogic::OperationCoordinator::Clock;
  auto fake_now = Clock::time_point{std::chrono::milliseconds{1000}};

  struct WorkerGate {
    std::promise<void> started;
    std::promise<void> release;
    std::shared_future<void> release_future = release.get_future().share();
    std::atomic<bool> released{false};
    void signalRelease() noexcept {
      if (!released.exchange(true)) {
        try {
          release.set_value();
        } catch (...) {
        }
      }
    }
  };
  auto gate = std::make_shared<WorkerGate>();
  struct ScopedGateRelease {
    std::shared_ptr<WorkerGate> g;
    ~ScopedGateRelease() {
      if (g) g->signalRelease();
    }
  } gate_guard{gate};

  RealAppWiringRig rig("tme_real_e2e_render_orch",
                       std::chrono::milliseconds{150},
                       [&fake_now]() { return fake_now; });
  const uint32_t client_idx =
      rig.registerSyntheticClient(rig.tmp.path / "client");
  const fs::path map_path = rig.tmp.path / "maps" / "orch_world.otbm";
  writeSimpleTestMap(map_path);

  rig.ui.map_operations->handleOpenRecentMap(map_path, client_idx, true, true);
  rig.drainOperations();
  require(rig.state_manager.isInState(AppStateManager::State::Editor) &&
              rig.tab_manager.getActiveSession() != nullptr,
          "Scenario 2 must load into Editor state");
  const auto active_sid = rig.tab_manager.getActiveSession()->getID();

  auto step = [&]() { rig.renderHeadlessFrame(); };
  step();

  // 2A: Blocking op past 150ms + queued FeedbackService modal ->
  //     ProgressModal renders, FeedbackModalHost defers without eviction!
  auto started_fut = gate->started.get_future();
  require(
      rig.op_coord.startAsync(AsyncOperationSpec{
          .title = "Exporting World",
          .initial_stage = "Writing chunks...",
          .cancellable = true,
          .determinate = true,
          .lock_session_id = active_sid,
          .worker =
              [gate](IProgressReporter &reporter) -> JobState {
                reporter.report(0.45f, "Writing chunks...");
                try {
                  gate->started.set_value();
                } catch (...) {
                }
                while (!reporter.isCancelled() &&
                       gate->release_future.wait_for(
                           std::chrono::milliseconds{2}) !=
                           std::future_status::ready) {
                }
                return reporter.isCancelled() ? JobState::Cancelled
                                              : JobState::Completed;
              },
      }),
      "Blocking operation must start on OperationCoordinator");
  require(started_fut.wait_for(std::chrono::seconds{5}) ==
              std::future_status::ready,
          "Blocking worker must enter wait state");

  rig.feedback_service.postAlert({
      .severity = Severity::Warning,
      .title = "Deferred Feedback Alert",
      .summary = "Must wait until ProgressModal closes.",
      .source = "E2E",
  });

  // Advance fake clock past 150ms deferred-open threshold
  fake_now += std::chrono::milliseconds{200};
  require(rig.op_coord.shouldShowProgressModal() &&
              rig.op_coord.getLockedSessionId() == active_sid,
          "OperationCoordinator must show ProgressModal and hold Read-Freeze lock");

  step();
  step();
  require(rig.dialogs.progress_modal.isOpen() &&
              findWindowContaining("###ProgressModal") != nullptr,
          "RenderOrchestrator must render ProgressModal past 150ms threshold");
  require(!rig.dialogs.feedback_modal_host.isModalOpen() &&
              rig.feedback_service.hasPendingModals(),
          "FeedbackModalHost must defer while ProgressModal is active without "
          "evicting pending modal");

  // Complete blocking op -> ProgressModal closes -> FeedbackModalHost renders!
  gate->signalRelease();
  rig.drainOperations();
  step();
  step();
  require(!rig.dialogs.progress_modal.isOpen(),
          "ProgressModal must close once operation finishes");
  require(rig.dialogs.feedback_modal_host.isModalOpen() &&
              findWindowContaining("###FeedbackAlertModal") != nullptr,
          "Deferred FeedbackModalHost alert must render cleanly once "
          "ProgressModal finishes");
  const auto alert_snap = rig.feedback_service.frontModal();
  require(alert_snap != nullptr &&
              rig.feedback_service.resolveFrontAlert(alert_snap->id),
          "Resolving deferred alert failed");
  step();
  require(!rig.dialogs.feedback_modal_host.isModalOpen(),
          "FeedbackModalHost must clear after resolution");

  // 2B: ExportMinimapDialog + PreferencesDialog + HotkeyEditorModal open
  //     simultaneously behind FeedbackModalHost -> ZERO eviction / ghost state!
  rig.dialogs.export_minimap.show(Utils::fromUtf8Path(rig.tmp.path), "mm_arb", 7);
  rig.dialogs.preferences.show();
  step();
  step();

  ImGuiWindow *prefs_win = findWindowContaining("###PreferencesDialog");
  require(prefs_win != nullptr && rig.dialogs.preferences.isOpen() &&
              rig.dialogs.export_minimap.isOpen(),
          "Both ExportMinimapDialog and PreferencesDialog must open");
  const ImGuiID hk_tab_id = findTabItemId(prefs_win, 1);
  require(hk_tab_id != 0, "Hotkeys tab item must exist");
  activateItem(prefs_win, hk_tab_id, step);

  ImGuiWindow *hk_body = findWindowByLeaf("##PrefsHotkeysBody");
  require(hk_body != nullptr, "##PrefsHotkeysBody must exist");
  activateItem(hk_body, hk_body->GetID(ICON_FA_KEYBOARD " Open Keyboard Editor"),
               step);
  step();
  ImGuiWindow *hk_win = findWindowContaining("###HotkeyEditorModal");
  require(hk_win != nullptr && hk_win->Active,
          "HotkeyEditorModal must open alongside PreferencesDialog");

  rig.feedback_service.postAlert({
      .severity = Severity::Info,
      .title = "Top Modal Arbitration",
      .summary = "Background dialogs must remain intact.",
      .source = "E2E",
  });
  for (int i = 0; i < 3; ++i) {
    step();
    ImGuiWindow *hk_check = findWindowContaining("###HotkeyEditorModal");
    require(rig.dialogs.feedback_modal_host.isModalOpen() &&
                activePopupWindow() != nullptr &&
                rig.dialogs.export_minimap.isOpen() &&
                rig.dialogs.preferences.isOpen() && hk_check != nullptr &&
                hk_check->Active,
            "ExportMinimapDialog, PreferencesDialog, and HotkeyEditorModal "
            "must all remain open behind FeedbackModalHost (zero eviction)");
  }

  const auto top_snap = rig.feedback_service.frontModal();
  require(top_snap != nullptr &&
              rig.feedback_service.resolveFrontAlert(top_snap->id),
          "Resolving top arbitration alert failed");
  step();
  step();
  ImGuiWindow *hk_after = findWindowContaining("###HotkeyEditorModal");
  require(!rig.dialogs.feedback_modal_host.isModalOpen() &&
              rig.dialogs.export_minimap.isOpen() &&
              rig.dialogs.preferences.isOpen() && hk_after != nullptr &&
              hk_after->Active,
          "All background work dialogs must remain intact after FeedbackModalHost "
          "closes");

  std::cout << "[PASS] Scenario 2: RenderOrchestrator Read-Freeze & top-most "
               "modal arbitration\n";
}

// ============================================================================
// Scenario 3: ReplaceMediator Unnamed SaveAs Guard + PreferencesEditorTab +
//             PreferencesSecondaryClientTab Async Load on OperationCoordinator
// ============================================================================
void testScenario3ReplaceSaveAsGuardAndPreferencesWiring() {
  TestHarness::ScopedHeadlessImGui imgui(ImVec2(1440.0f, 900.0f));
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;

  RealAppWiringRig rig("tme_real_e2e_replace_prefs");
  const fs::path client_dir = rig.tmp.path / "client";
  const uint32_t client_idx = rig.registerSyntheticClient(client_dir);
  const fs::path map_path = rig.tmp.path / "maps" / "replace_world.otbm";
  writeSimpleTestMap(map_path);

  rig.ui.map_operations->handleOpenRecentMap(map_path, client_idx, true, true);
  rig.drainOperations();
  auto *session = rig.tab_manager.getActiveSession();
  require(session != nullptr, "Scenario 3 map must load");
  const auto sid = session->getID();

  auto step = [&]() { rig.renderHeadlessFrame(); };
  step();

  // 3A: Dirty unnamed Replace rule set inside CloseFlowCoordinator
  rig.ui.replace_controller->open(sid);
  const std::array<uint16_t, 1> src_items{100u};
  require(rig.ui.replace_controller->addRulesWithSources(sid, src_items) == 1u,
          "Adding unnamed Replace rule failed");
  require(rig.replace_mediator.inspectDirtyDraft(sid).has_value(),
          "Unnamed Replace rule set must report dirty draft");

  // 3A-1: [Save] opens RuleNameDialog -> Cancel returns CloseFlow to Idle
  rig.close_flow->requestCloseTab(sid);
  require(rig.close_flow->state() ==
              AppLogic::CloseFlowCoordinator::State::CheckingDrafts,
          "CloseFlow must check dirty drafts");
  {
    const auto m = rig.feedback_service.frontModal();
    require(m != nullptr && m->kind == ModalKind::Choice &&
                rig.feedback_service.resolveFrontChoice(0u, m->id),
            "Selecting [Save] on Replace Rules prompt failed");
  }
  step();
  step();
  ImGuiWindow *rule_win = findWindowContaining("###RuleNameDialog");
  require(rule_win != nullptr && rig.dialogs.rule_name_dialog.isOpen() &&
              rig.close_flow->state() ==
                  AppLogic::CloseFlowCoordinator::State::CheckingDrafts,
          "RuleNameDialog must open while CloseFlow awaits SaveAs");

  activateItem(rule_win, rule_win->GetID(ICON_FA_XMARK " Cancel"), step);
  require(!rig.dialogs.rule_name_dialog.isOpen() &&
              rig.close_flow->state() ==
                  AppLogic::CloseFlowCoordinator::State::Idle &&
              rig.tab_manager.getTabCount() == 1,
          "Cancelling RuleNameDialog must invoke on_done(false) and reset "
          "CloseFlow to Idle without closing tab");

  // 3A-2: reset() (via onTabChanged) while RuleNameDialog SaveAs is pending ->
  //       invokes on_done(false) and returns CloseFlow to Idle (zero deadlock)
  rig.close_flow->requestCloseTab(sid);
  {
    const auto m = rig.feedback_service.frontModal();
    require(m != nullptr && rig.feedback_service.resolveFrontChoice(0u, m->id),
            "Second [Save] on Replace Rules prompt failed");
  }
  step();
  step();
  require(rig.dialogs.rule_name_dialog.isOpen(),
          "RuleNameDialog must re-open for reset() deadlock test");
  rig.replace_mediator.onTabChanged(rig.tab_manager.getActiveSession());
  step();
  require(!rig.dialogs.rule_name_dialog.isOpen() &&
              rig.close_flow->state() ==
                  AppLogic::CloseFlowCoordinator::State::Idle &&
              rig.tab_manager.getTabCount() == 1,
          "ReplaceModalCoordinator::reset() must invoke pending SaveAs "
          "callback(false) so CloseFlow returns to Idle");

  // 3A-3: Name & confirm RuleNameDialog -> saves rule set and advances close!
  rig.close_flow->requestCloseTab(sid);
  {
    const auto m = rig.feedback_service.frontModal();
    require(m != nullptr && rig.feedback_service.resolveFrontChoice(0u, m->id),
            "Third [Save] on Replace Rules prompt failed");
  }
  step();
  step();
  rule_win = findWindowContaining("###RuleNameDialog");
  require(rule_win != nullptr && rig.dialogs.rule_name_dialog.isOpen(),
          "RuleNameDialog must open for SaveAs confirmation");
  setInputTextValue(rule_win, rule_win->GetID("##RuleSetNameInput"),
                    "E2E_SavedRules", step);
  activateItem(rule_win, rule_win->GetID(ICON_FA_FLOPPY_DISK " Save"), step);

  require(!rig.dialogs.rule_name_dialog.isOpen(),
          "RuleNameDialog must close on valid Save");
  require(rig.ui.replace_controller->findRuleSet("E2E_SavedRules") != nullptr,
          "Named rule set must be persisted in ReplaceController");
  require(rig.close_flow->state() ==
              AppLogic::CloseFlowCoordinator::State::ReadyToCommit,
          "Confirming RuleNameDialog must advance CloseFlow to ReadyToCommit");
  rig.processDeferred();
  require(rig.tab_manager.getTabCount() == 0 &&
              rig.state_manager.isInStartupState(),
          "CloseFlow commit must close tab and return to Startup");

  // 3B: PreferencesEditorTab toggles sync to AppSettings + FeedbackService
  rig.dialogs.preferences.show();
  step();
  step();
  ImGuiWindow *prefs_win = findWindowContaining("###PreferencesDialog");
  ImGuiWindow *editor_body = findWindowByLeaf("##PrefsEditorBody");
  require(prefs_win != nullptr && editor_body != nullptr,
          "PreferencesDialog Editor tab must open");

  selectComboOption(
      editor_body, editor_body->GetID("When closing editor:##EditorCloseAction"),
      "Exit application", 1, step);
  require(rig.settings_registry.getAppSettings().editorCloseAction ==
              Services::EditorCloseAction::ExitApplication,
          "editorCloseAction combo must update AppSettings");

  require(rig.settings_registry.getAppSettings().showLoadWarningsDialog &&
              rig.feedback_service.showLoadWarningsDialog(),
          "showLoadWarningsDialog must default to true");
  activateItem(
      editor_body,
      editor_body->GetID(
          "Show load warnings in a dialog (otherwise write load-warnings.log)"),
      step);
  require(!rig.settings_registry.getAppSettings().showLoadWarningsDialog &&
              !rig.feedback_service.showLoadWarningsDialog(),
          "showLoadWarningsDialog toggle must sync AppSettings and "
          "FeedbackService::setShowLoadWarningsDialogPreference");

  // Suppressed warnings must log to load-warnings.log rather than enqueue a modal
  rig.feedback_service.postWarnings({
      .title = "Suppressed Test Warnings",
      .summary = "Should not open dialog",
      .warnings = {"Synthetic warning"},
      .source = "E2E",
      .respect_suppress_preference = true,
  });
  require(!rig.feedback_service.hasPendingModals(),
          "Suppressed warnings must not enqueue modal after Preferences toggle");
  const fs::path warn_log_path =
      rig.storage_paths.getUserConfigDir() / "load-warnings.log";
  std::error_code log_ec;
  require(fs::is_regular_file(warn_log_path, log_ec) && !log_ec,
          "Suppressed warnings must write load-warnings.log in user config dir");
  {
    std::ifstream in(warn_log_path, std::ios::binary);
    const std::string log_body((std::istreambuf_iterator<char>(in)),
                               std::istreambuf_iterator<char>());
    require(log_body.find("Synthetic warning") != std::string::npos,
            "load-warnings.log must contain the suppressed warning entry");
  }

  activateItem(
      editor_body,
      editor_body->GetID("Always create timestamped map backups on save"),
      step);
  require(rig.settings_registry.getAppSettings().alwaysMakeBackup,
          "alwaysMakeBackup checkbox must update AppSettings");

  // 3C: PreferencesSecondaryClientTab async load via DialogCallbackWiring +
  //     OperationCoordinator (error, cancel, and success paths!)
  const ImGuiID sec_tab_id = findTabItemId(prefs_win, 2);
  require(sec_tab_id != 0, "Secondary Client tab must exist");
  activateItem(prefs_win, sec_tab_id, step);
  ImGuiWindow *sec_body = findWindowByLeaf("##PrefsSecondaryBody");
  require(sec_body != nullptr, "##PrefsSecondaryBody must exist");

  // Error path: empty/invalid folder -> runs on OperationCoordinator, sets banner
  const fs::path bad_dir = rig.tmp.path / "empty_secondary";
  std::error_code ec;
  fs::create_directories(bad_dir, ec);
  setInputTextValue(sec_body, sec_body->GetID("##FolderPath"),
                    Utils::toGenericUtf8Path(bad_dir).c_str(), step);
  activateItem(sec_body,
               sec_body->GetID(ICON_FA_DOWNLOAD " Load Secondary Client"),
               step);
  require(rig.op_coord.isRunning(),
          "Secondary client load must execute on OperationCoordinator");
  rig.drainOperations();
  step();
  require(!rig.version_manager.hasSecondaryClient(),
          "Invalid folder must not install SecondaryClientData");
  {
    imgui.clipboard.clear();
    ImGui::NewFrame();
    ImGui::LogToClipboard(0);
    rig.render_orchestrator.render(rig.makeContext());
    require(imgui.clipboard.find("Secondary Client Load Failed") !=
                std::string::npos,
            "Failed secondary load must render inline error banner");
  }

  // Cancel path: valid client folder -> requestCancel before tick drains!
  sec_body = findWindowByLeaf("##PrefsSecondaryBody");
  setInputTextValue(sec_body, sec_body->GetID("##FolderPath"),
                    Utils::toGenericUtf8Path(client_dir).c_str(), step);
  activateItem(sec_body,
               sec_body->GetID(ICON_FA_DOWNLOAD " Load Secondary Client"),
               step);
  require(rig.op_coord.isRunning(),
          "Valid secondary load must start on OperationCoordinator");
  rig.op_coord.requestCancel();
  rig.drainOperations();
  step();
  require(!rig.version_manager.hasSecondaryClient(),
          "Cancelled secondary client load must not install client");

  // Success path: load valid synthetic client through OperationCoordinator
  sec_body = findWindowByLeaf("##PrefsSecondaryBody");
  activateItem(sec_body,
               sec_body->GetID(ICON_FA_DOWNLOAD " Load Secondary Client"),
               step);
  require(rig.op_coord.isRunning(),
          "Success secondary load must start on OperationCoordinator");
  rig.drainOperations();
  step();
  require(rig.version_manager.hasSecondaryClient() &&
              rig.version_manager.getSecondaryClient()->isLoaded() &&
              rig.version_manager.getSecondaryClient()->getItemCount() >= 4u,
          "Secondary client must load asynchronously and attach to "
          "ClientVersionManager");

  std::cout << "[PASS] Scenario 3: Replace unnamed SaveAs guard, "
               "PreferencesEditorTab sync & SecondaryClient async load\n";
}

// ============================================================================
// Scenario 4: Real OTBM + Sidecars Crash-Recovery Round-Trip
// ============================================================================
void testScenario4RealOtbmAndSidecarsCrashRecoveryRoundTrip() {
  RealAppWiringRig rig("tme_real_e2e_crash_recovery");
  const uint32_t client_idx =
      rig.registerSyntheticClient(rig.tmp.path / "client");

  const fs::path map_dir = rig.tmp.path / "recovery";
  const fs::path target_otbm = map_dir / "world_recover.otbm";
  std::error_code ec;
  fs::create_directories(map_dir, ec);

  // 1. Build a real map with tiles, town, house, and monster spawn, then save
  //    using REAL MapSavingService::save.
  Domain::ChunkedMap src_map;
  src_map.createNew(64, 64, 1098,
                    Domain::toRawOtbmVersion(Domain::OtbmVersion::V3), 3, 57,
                    "Crash recovery round-trip");
  src_map.setName("world_recover");
  src_map.addTown(1u, "Thais", Domain::Position(12, 12, 7));

  auto *house_tile = src_map.getOrCreateTile(10, 10, 7);
  house_tile->setGround(std::make_unique<Domain::Item>(100u));
  house_tile->addItem(std::make_unique<Domain::Item>(102u));
  house_tile->setHouseId(1u);

  auto *entry_tile = src_map.getOrCreateTile(10, 11, 7);
  entry_tile->setGround(std::make_unique<Domain::Item>(100u));

  auto house = std::make_unique<Domain::House>(1u);
  house->name = "Recovery Villa";
  house->entry_position = Domain::Position(10, 11, 7);
  house->rent = 500u;
  house->town_id = 1u;
  house->addTile(Domain::Position(10, 10, 7));
  src_map.addHouse(std::move(house));

  auto *spawn_tile = src_map.getOrCreateTile(15, 15, 7);
  spawn_tile->setGround(std::make_unique<Domain::Item>(100u));
  spawn_tile->setSpawn(std::make_unique<Domain::Spawn>(
      Domain::Position(15, 15, 7), 3, Domain::SpawnKind::Monster));
  spawn_tile->setCreature(
      std::make_unique<Domain::Creature>("Orc", 60, 2, false));

  Services::MapSavingService saver(nullptr,
                                   rig.ui.map_operations->getZoneCodecRegistry());
  saver.setSaveHouses(true);
  saver.setSaveSpawns(true);
  const auto save_res = saver.save(
      target_otbm, src_map,
      Services::MapSaveOptions{
          .derive_fresh_sidecar_names = true,
          .emit_empty_sidecars = true,
      });
  require(save_res.success, "Initial MapSavingService::save failed: " +
                                save_res.error);

  const fs::path house_path = map_dir / Utils::toUtf8Path(src_map.getHouseFile());
  const fs::path spawn_path = map_dir / Utils::toUtf8Path(src_map.getSpawnFile());
  require(fs::is_regular_file(target_otbm, ec) &&
              fs::is_regular_file(house_path, ec) &&
              fs::is_regular_file(spawn_path, ec),
          "Real OTBM + house + spawn sidecars must exist after save");

  // 2. Simulate interrupted overwrite: copy good files to '~' backups, corrupt
  //    targets with truncated garbage bytes, write dead-PID JSON crash marker.
  const fs::path otbm_bak = Utils::appendUtf8Suffix(target_otbm, "~");
  const fs::path house_bak = Utils::appendUtf8Suffix(house_path, "~");
  const fs::path spawn_bak = Utils::appendUtf8Suffix(spawn_path, "~");
  fs::copy_file(target_otbm, otbm_bak, fs::copy_options::overwrite_existing, ec);
  require(!ec, "Failed copying OTBM backup");
  fs::copy_file(house_path, house_bak, fs::copy_options::overwrite_existing, ec);
  require(!ec, "Failed copying house backup");
  fs::copy_file(spawn_path, spawn_bak, fs::copy_options::overwrite_existing, ec);
  require(!ec, "Failed copying spawn backup");

  writeBinaryFile(target_otbm, "CORRUPT_TRUNCATED_OTBM_HEADER");
  writeBinaryFile(house_path, "<houses><truncated");
  writeBinaryFile(spawn_path, "<spawns><truncated");

  const uint64_t dead_pid = findGuaranteedDeadPid();
  const fs::path marker_dir = Services::MapBackupService::crashRecoveryDir(
      rig.storage_paths.getUserConfigDir());
  const fs::path marker_path =
      marker_dir / std::format("saving.{}.deadbeef00000001.0.json", dead_pid);
  const std::vector<fs::path> backups{otbm_bak, house_bak, spawn_bak};
  writeBinaryFile(
      marker_path,
      Services::MapBackupService::serializeCrashMarkerJson(
          dead_pid, "2026-12-29T12:00:00Z", target_otbm, backups,
          0xdeadbeef00000001ull, 1ull));

  // 3. Run REAL StartupController::checkCrashRecovery() and choose [Recover Map]
  rig.ui.startup_controller->checkCrashRecovery(
      rig.storage_paths.getUserConfigDir());
  const auto crash_modal = rig.feedback_service.frontModal();
  require(crash_modal != nullptr && crash_modal->kind == ModalKind::Choice &&
              crash_modal->title == "Editor Crashed",
          "StartupController::checkCrashRecovery must prompt 'Editor Crashed'");
  require(rig.feedback_service.resolveFrontChoice(0u, crash_modal->id),
          "Resolving [Recover Map] failed");
  require(!fs::exists(marker_path, ec),
          "Crash marker must be deleted after successful recovery");

  // 4. Load recovered map via REAL MapLoadingService + OperationCoordinator
  rig.ui.map_operations->handleOpenRecentMap(target_otbm, client_idx, true, true);
  require(rig.op_coord.isRunning(),
          "Recovered map load must run on OperationCoordinator");
  rig.drainOperations();

  require(rig.state_manager.isInState(AppStateManager::State::Editor) &&
              rig.tab_manager.getTabCount() == 1,
          "Recovered map must load cleanly into Editor");
  const auto *rec_map = rig.tab_manager.getActiveSession()->getMap();
  require(rec_map != nullptr, "Recovered ChunkedMap must be non-null");

  const auto *rec_house_tile = rec_map->getTile(10, 10, 7);
  require(rec_house_tile != nullptr && rec_house_tile->hasGround() &&
              rec_house_tile->getGround()->getServerId() == 100u &&
              rec_house_tile->getItemCount() == 1u &&
              rec_house_tile->getItem(0)->getServerId() == 102u &&
              rec_house_tile->getHouseId() == 1u,
          "Recovered house tile items and house_id must match original");

  const auto *rec_house = rec_map->getHouse(1u);
  require(rec_house != nullptr && rec_house->name == "Recovery Villa" &&
              rec_house->rent == 500u && rec_house->town_id == 1u &&
              rec_house->entry_position == Domain::Position(10, 11, 7),
          "Recovered house sidecar metadata must match original");

  const auto *rec_spawn_tile = rec_map->getTile(15, 15, 7);
  require(rec_spawn_tile != nullptr && rec_spawn_tile->hasSpawn() &&
              rec_spawn_tile->getSpawn()->radius == 3 &&
              rec_spawn_tile->hasMonster() &&
              rec_spawn_tile->getMonster()->name == "Orc" &&
              rec_spawn_tile->getMonster()->spawn_time == 60,
          "Recovered spawn & creature sidecar must match original");

  std::cout << "[PASS] Scenario 4: Real OTBM + house/spawn sidecars "
               "crash-recovery round-trip\n";
}

// ============================================================================
// Scenario 5: PlatformManager::formatWindowTitle & syncWindowTitle
// ============================================================================
void testScenario5PlatformManagerWindowTitleSync() {
  auto map = std::make_unique<Domain::ChunkedMap>();
  map->createNew(32, 32, 1098);
  auto doc = std::make_unique<Domain::MapInstance>(std::move(map));
  AppLogic::EditorSession session(std::move(doc), 42u, nullptr);

  // Startup ignores active session; Editor with nullptr falls back to base title
  require(PlatformManager::formatWindowTitle(AppStateManager::State::Startup,
                                             nullptr) == "Tibia Map Editor",
          "Startup title with null session mismatch");
  require(PlatformManager::formatWindowTitle(AppStateManager::State::Startup,
                                             &session) == "Tibia Map Editor",
          "Startup title must stay base title even with session");
  require(PlatformManager::formatWindowTitle(AppStateManager::State::Editor,
                                             nullptr) == "Tibia Map Editor",
          "Editor title with null session mismatch");

  // Untitled clean vs dirty
  require(PlatformManager::formatWindowTitle(AppStateManager::State::Editor,
                                             &session) ==
              "Untitled - Tibia Map Editor",
          "Untitled clean title mismatch");
  session.setModified(true);
  require(PlatformManager::formatWindowTitle(AppStateManager::State::Editor,
                                             &session) ==
              "Untitled* - Tibia Map Editor",
          "Untitled dirty title must append '*'");

  // UTF-8 + semicolon + pt-BR filename clean vs dirty
  const fs::path ptbr_path = Utils::toUtf8Path(
      "C:/mapas/pasta;teste/mapa;cora\xC3\xA7\xC3\xA3o_\xC3\xAAxito.otbm");
  session.setFilePath(ptbr_path);
  session.setModified(false);
  require(PlatformManager::formatWindowTitle(AppStateManager::State::Editor,
                                             &session) ==
              "mapa;cora\xC3\xA7\xC3\xA3o_\xC3\xAAxito - Tibia Map Editor",
          "UTF-8 + ';' + pt-BR clean window title mismatch");
  session.setModified(true);
  require(PlatformManager::formatWindowTitle(AppStateManager::State::Editor,
                                             &session) ==
              "mapa;cora\xC3\xA7\xC3\xA3o_\xC3\xAAxito* - Tibia Map Editor",
          "UTF-8 + ';' + pt-BR dirty window title mismatch");

  // Exercise syncWindowTitle caching & repeat zero-change calls headlessly
  PlatformManager pm;
  require(pm.windowTitleSyncCount() == 0u && pm.lastSyncedWindowTitle().empty(),
          "Fresh PlatformManager must start with 0 title syncs");
  pm.syncWindowTitle(AppStateManager::State::Startup, nullptr);
  require(pm.windowTitleSyncCount() == 1u &&
              pm.lastSyncedWindowTitle() == "Tibia Map Editor",
          "First Startup title sync must record base title");
  pm.syncWindowTitle(AppStateManager::State::Startup, nullptr);
  require(pm.windowTitleSyncCount() == 1u,
          "Identical repeat syncWindowTitle must not re-sync");
  pm.syncWindowTitle(AppStateManager::State::Editor, &session);
  require(pm.windowTitleSyncCount() == 2u &&
              pm.lastSyncedWindowTitle() ==
                  "mapa;cora\xC3\xA7\xC3\xA3o_\xC3\xAAxito* - Tibia Map Editor",
          "Dirty Editor syncWindowTitle must update cached title");
  pm.syncWindowTitle(AppStateManager::State::Editor, &session);
  require(pm.windowTitleSyncCount() == 2u,
          "Identical Editor dirty repeat syncWindowTitle must not re-sync");
  session.setModified(false);
  pm.syncWindowTitle(AppStateManager::State::Editor, &session);
  require(pm.windowTitleSyncCount() == 3u &&
              pm.lastSyncedWindowTitle() ==
                  "mapa;cora\xC3\xA7\xC3\xA3o_\xC3\xAAxito - Tibia Map Editor",
          "Clean Editor transition must increment sync count and strip '*'");
  pm.syncWindowTitle(AppStateManager::State::Editor, &session);
  require(pm.windowTitleSyncCount() == 3u,
          "Identical clean Editor repeat must not re-sync");
  pm.syncWindowTitle(AppStateManager::State::Startup, nullptr);
  require(pm.windowTitleSyncCount() == 4u &&
              pm.lastSyncedWindowTitle() == "Tibia Map Editor",
          "Return to Startup must restore base title");

  std::cout << "[PASS] Scenario 5: PlatformManager::formatWindowTitle & "
               "syncWindowTitle\n";
}

} // namespace

int main() {
  try {
    testScenario1FullProductionLifecycle();
    testScenario2RenderOrchestratorReadFreezeAndModalArbitration();
    testScenario3ReplaceSaveAsGuardAndPreferencesWiring();
    testScenario4RealOtbmAndSidecarsCrashRecoveryRoundTrip();
    testScenario5PlatformManagerWindowTitleSync();
    std::cout << "ALL RealAppWiringE2ETests PASSED (5 scenarios)\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "RealAppWiringE2ETests FAILED: " << e.what() << "\n";
    return 1;
  }
}
