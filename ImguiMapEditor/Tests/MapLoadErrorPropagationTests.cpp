#include "Application/AppStateManager.h"
#include "Application/ClientVersionManager.h"
#include "Application/Coordination/CloseFlowCoordinator.h"
#include "Application/Coordination/OperationCoordinator.h"
#include "Application/MapClientDataSynchronizer.h"
#include "Application/MapLoadingService.h"
#include "Application/MapOperationHandler.h"
#include "Application/MapTabManager.h"
#include "Brushes/BrushRegistry.h"
#include "Controllers/ReplaceController.h"
#include "Controllers/StartupController.h"
#include "Core/Feedback/IFeedbackSink.h"
#include "Core/IPlatformPaths.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "Domain/ItemDefinitionStore.h"
#include "IO/Otbm/OtbmWriter.h"
#include "Presentation/Dialogs/StartupDashboardService.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/ConfigService.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/RecentLocationsService.h"
#include "Services/StoragePaths.h"
#include "Services/TilesetService.h"
#include "Services/ViewSettings.h"
#include "Tests/FeedbackTestSupport.h"
#include "Tests/MockFileDialogService.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/ReplaceTestFixtures.h"
#include "Tests/SyntheticClientFixtures.h"
#include "Tests/TestImGuiHarness.h"
#include "Tests/TestTempDir.h"
#include "UI/Dialogs/FeedbackModalHost.h"
#include "UI/Dialogs/Startup/StartupDialog.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include "Tests/TestEntry.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor;
using namespace MapEditor::Core::UserFeedback;
using namespace MapEditor::Services::UserFeedback;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

using LocalPlatformPaths = MapEditor::TestSupport::TempPlatformPaths;

void writeFile(const fs::path &p, std::string_view contents) {
  MapEditor::TestSupport::writeTestFile(p, contents);
}

struct ScopedRegistryUnbindGuard {
  Brushes::BrushRegistry &brushes;
  Services::TilesetService &tilesets;
  ~ScopedRegistryUnbindGuard() {
    brushes.setClientDataService(nullptr);
    tilesets.setClientDataService(nullptr);
  }
};

Domain::ClientVersion makeProfile(uint32_t index, std::string name,
                                  const fs::path &client_dir,
                                  Domain::ItemDataSource src) {
  Domain::ClientVersion cv;
  cv.setIndex(index);
  cv.setVersion(1098);
  cv.setName(std::move(name));
  cv.setClientPath(client_dir);
  cv.setDataSource(src);
  cv.setDataDirectory("1098");
  cv.setDatFormat(Domain::DatFormat::Format1057);
  cv.setOtbMajor(3);
  cv.setOtbVersion(57);
  return cv;
}

void testClientDataSynchronizerExactErrors() {
  TestHarness::ScopedTempDir tmp("tme_client_err_prop");
  LocalPlatformPaths platform_paths{tmp.path, tmp.path / "cfg"};
  Services::StoragePaths storage_paths(&platform_paths);
  Services::ClientVersionRegistry registry(storage_paths);
  Brushes::BrushRegistry brush_registry;
  Services::TilesetService tileset_service(brush_registry);
  AppLogic::MapClientDataSynchronizer sync(registry, brush_registry,
                                           tileset_service);

  auto runSyncPipeline = [&](uint32_t client_idx) -> AppLogic::ClientDataLoadOutput {
    AppLogic::ClientDataLoadOutput out;
    auto req = sync.buildWorkerRequest(client_idx, {}, std::nullopt, false,
                                       out.error);
    if (!req.has_value()) {
      return out;
    }
    const Domain::ClientVersion cv_copy = req->version_info;
    auto worker_out = AppLogic::ClientDataWorkerLoader::load(*req);
    return sync.commitWorkerOutput(std::move(worker_out), cv_copy);
  };

  // 1) Unknown client profile index
  {
    const auto out = runSyncPipeline(9999u);
    require(!out.success && !out.error.empty() &&
                out.error.find("9999") != std::string::npos,
            "Unknown client index must populate exact error string");
  }

  // 2) Missing custom items.xml refuses bundled fallback with exact path error
  {
    const fs::path dir = tmp.path / "client_custom_xml";
    writeFile(dir / "Tibia.dat", "DAT");
    writeFile(dir / "Tibia.spr", "SPR");
    writeFile(dir / "items.otb", "OTBI");
    auto cv = makeProfile(1u, "CustomXML Client", dir,
                          Domain::ItemDataSource::OTB);
    cv.setCustomItemsDbPath(dir / "items.otb");
    cv.setCustomItemsXmlPath(dir / "missing_custom_items.xml");
    require(registry.addClient(cv), "addClient failed for custom XML profile");
    const uint32_t idx = registry.getAllVersions().back()->getIndex();

    const auto out = runSyncPipeline(idx);
    require(!out.success && !out.error.empty() &&
                out.error.find("missing_custom_items.xml") != std::string::npos,
            "Missing custom items.xml must return exact error: " + out.error);
  }

  // 3) Missing custom items.otb refuses bundled fallback
  {
    const fs::path dir = tmp.path / "client_custom_otb";
    writeFile(dir / "Tibia.dat", "DAT");
    writeFile(dir / "Tibia.spr", "SPR");
    auto cv = makeProfile(2u, "CustomOTB Client", dir,
                          Domain::ItemDataSource::OTB);
    cv.setCustomItemsDbPath(dir / "nonexistent.otb");
    require(registry.addClient(cv), "addClient failed for custom OTB profile");
    const uint32_t idx = registry.getAllVersions().back()->getIndex();

    const auto out = runSyncPipeline(idx);
    require(!out.success && !out.error.empty() &&
                out.error.find("nonexistent.otb") != std::string::npos,
            "Missing custom items.otb must return exact error: " + out.error);
  }

  // 4) Protobuf client missing catalog-content.json
  uint32_t proto_idx = 0u;
  {
    const fs::path dir = tmp.path / "client_proto_missing";
    std::error_code ec;
    fs::create_directories(dir, ec);
    auto cv = makeProfile(3u, "Canary 15.25", dir,
                          Domain::ItemDataSource::Protobuf);
    cv.setVersion(1525);
    require(registry.addClient(cv), "addClient failed for Protobuf profile");
    proto_idx = registry.getAllVersions().back()->getIndex();

    const auto out = runSyncPipeline(proto_idx);
    require(!out.success && !out.error.empty() &&
                out.error.find("catalog-content.json") != std::string::npos,
            "Missing Protobuf catalog must return exact error: " + out.error);
  }

  // 5) MapLoadingService unified async pipeline propagates exact client error string
  {
    AppLogic::MapLoadingService loading(registry, brush_registry,
                                        tileset_service);
    Core::ScopedOwner owner;
    AppLogic::MapLoadingResult load_res;
    bool finished = false;
    AppLogic::OperationCoordinator op_coord;

    Domain::NewMapConfig cfg;
    cfg.map_name = "err_test.otbm";
    cfg.client_index = proto_idx;
    auto plan = loading.prepareNewMapPlan(cfg, proto_idx);
    require(plan.ok, "prepareNewMapPlan must succeed for registered profile");
    require(loading.startNewMapLoad(
                op_coord, owner.token(), nullptr, std::move(plan),
                [&](AppLogic::MapLoadingResult r) {
                  load_res = std::move(r);
                  finished = true;
                }),
            "startNewMapLoad must start async worker");
    for (int i = 0; i < 2000 && op_coord.isRunning(); ++i) {
      op_coord.tick();
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    require(!op_coord.isRunning(),
            "OperationCoordinator failed to finish in MapLoadingService error test");
    require(finished && !load_res.success && !load_res.error.empty() &&
                load_res.error.find("catalog-content.json") !=
                    std::string::npos,
            "MapLoadingService unified pipeline must propagate exact error: " +
                load_res.error);
  }

  std::cout << "[PASS] MapClientDataSynchronizer & MapLoadingService exact error propagation\n";
}

void testMapOperationHandlerFailureSurfacesAlertAndStartupBanner() {
  TestHarness::ScopedTempDir tmp("tme_map_op_err");
  LocalPlatformPaths platform_paths{tmp.path, tmp.path / "cfg"};
  Services::StoragePaths storage_paths(&platform_paths);
  Services::ConfigService config;
  config.setConfigPath(tmp.path / "config.toml");
  Services::ClientVersionRegistry registry(storage_paths);
  Services::RecentLocationsService recent;
  Services::ViewSettings view_settings;
  AppLogic::MapTabManager tab_manager;
  Brushes::BrushRegistry brush_registry;
  Services::TilesetService tileset_service(brush_registry);
  FeedbackService feedback;

  const fs::path missing_map = tmp.path / "does_not_exist.otbm";
  AppLogic::OperationCoordinator op_coord;
  AppLogic::MapOperationHandler handler(config, registry, recent,
                                        tab_manager, brush_registry,
                                        tileset_service, op_coord);
  UI::StartupDialog startup_dialog;
  handler.setFeedbackSink(&feedback);
  handler.setStartupLoadErrorCallback(
      [&startup_dialog](std::string_view msg) {
        startup_dialog.setStatusMessage(std::string(msg), true);
      });

  handler.handleOpenRecentMap(missing_map, 0u, false, true);

  const auto unconf_modal = feedback.frontModal();
  require(unconf_modal != nullptr && unconf_modal->kind == ModalKind::Alert &&
              unconf_modal->severity == Severity::Error &&
              unconf_modal->title == "Client Not Configured" &&
              !unconf_modal->message.empty(),
          "Unconfigured client failure must post an Error AlertRequest");
  require(!startup_dialog.getStatusMessage().empty() &&
              startup_dialog.isStatusError(),
          "Unconfigured client failure must propagate error status to StartupDialog");
  (void)feedback.resolveFrontAlert();
  startup_dialog.setStatusMessage("");

  // Also test entering loadMapFromPath() with a configured client whose DAT/SPR
  // are invalid -> must post "Failed to Load Map" AND update StartupDialog banner.
  const fs::path dummy_client_dir = tmp.path / "dummy_client";
  writeFile(dummy_client_dir / "Tibia.dat", "BAD_DAT");
  writeFile(dummy_client_dir / "Tibia.spr", "BAD_SPR");
  writeFile(dummy_client_dir / "items.otb", "BAD_OTB");
  auto cv = makeProfile(1u, "Corrupt Client", dummy_client_dir,
                        Domain::ItemDataSource::OTB);
  cv.setCustomItemsDbPath(dummy_client_dir / "items.otb");
  require(registry.addClient(cv), "addClient failed for dummy client");
  const uint32_t valid_idx = registry.getAllVersions().back()->getIndex();

  handler.handleOpenRecentMap(missing_map, valid_idx, true, true);
  const auto load_modal = feedback.frontModal();
  require(load_modal != nullptr && load_modal->kind == ModalKind::Alert &&
              load_modal->severity == Severity::Error &&
              load_modal->title == "Failed to Load Map" &&
              !load_modal->message.empty(),
          "loadMapFromPath failure must post 'Failed to Load Map' Error AlertRequest");
  require(!startup_dialog.getStatusMessage().empty() &&
              startup_dialog.isStatusError(),
          "loadMapFromPath failure must propagate error status to StartupDialog");

  std::cout << "[PASS] MapOperationHandler failure surfaces AlertRequest & StartupDialog status\n";
}

void testStartupInvalidSecFolderClearsStaleStatusAndSurfacesError() {
  TestHarness::ScopedTempDir tmp("tme_sec_invalid");
  LocalPlatformPaths platform_paths{tmp.path, tmp.path / "cfg"};
  Services::StoragePaths storage_paths(&platform_paths);
  Services::ConfigService config;
  config.setConfigPath(tmp.path / "config.toml");
  Services::ClientVersionRegistry registry(storage_paths);
  Services::RecentLocationsService recent;
  Services::ViewSettings view_settings;
  AppLogic::MapTabManager tab_manager;
  Brushes::BrushRegistry brush_registry;
  Services::TilesetService tileset_service(brush_registry);
  AppStateManager state_manager;
  FeedbackService feedback;
  TestSupport::MockFileDialogService file_dialogs;

  AppLogic::OperationCoordinator op_coord;
  AppLogic::MapOperationHandler map_ops(config, registry, recent,
                                        tab_manager, brush_registry,
                                        tileset_service, op_coord);
  UI::StartupDialog dialog;
  dialog.initialize(&registry, &config);
  dialog.setStatusMessage("Stale valid map status");
  dialog.setLoadEnabled(true);

  AppLogic::StartupController controller(dialog, map_ops, config, registry,
                                         recent, state_manager);
  controller.setFileDialogService(&file_dialogs);
  controller.setFeedbackSink(&feedback);

  const fs::path empty_sec_dir = tmp.path / "not_a_sec_folder";
  std::error_code ec;
  fs::create_directories(empty_sec_dir, ec);

  // Direct probe contract: empty folder must fail SEC probe with descriptive error
  const auto probe =
      Presentation::StartupDashboardService::probeSecMapFolder(empty_sec_dir);
  require(probe.status == Presentation::SecFolderProbeResult::Status::NoSecFiles &&
              !probe.map_info.valid &&
              probe.map_info.description.find(".sec") != std::string::npos,
          "probeSecMapFolder on empty dir must return NoSecFiles");

  // End-to-end StartupController Browse .sec flow via headless ImGui click
  file_dialogs.next_folder_result = {
      .outcome = Core::FileDialogOutcome::Selected,
      .paths = {empty_sec_dir},
  };
  {
    TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 720.0f));
    const std::vector<UI::RecentMapEntry> recents;
    auto step = [&]() {
      TestHarness::runImGuiFrame([&]() { dialog.render(recents, 0u); });
    };
    step();
    ImGuiWindow *toolbar_win =
        PropertiesUiTestSupport::findWindowContaining("##ToolbarCard");
    require(toolbar_win != nullptr, "StartupDialog toolbar child must exist");
    const ImGuiID btn_id =
        toolbar_win->GetID(ICON_FA_MAGNIFYING_GLASS " Browse .sec");
    PropertiesUiTestSupport::activateItem(toolbar_win, btn_id, step);
  }
  controller.update();
  file_dialogs.drainMainThreadCallbacks();

  require(!dialog.canLoadNow() && !dialog.getSelectedMapInfo().valid,
          "Invalid SEC folder must clear stale load-enabled & map selection state");
  require(dialog.getStatusMessage().find(".sec") != std::string::npos &&
              dialog.isStatusError(),
          "Invalid SEC folder must populate StartupDialog error status");
  require(config.getRecentFiles().empty() && recent.getRecentMaps().empty() &&
              controller.getRecentMaps().empty(),
          "Invalid SEC folder must never be persisted or staged in Recent Maps");
  require(feedback.hasPendingModals(),
          "Invalid SEC folder must queue an error alert modal");
  const auto sec_modal = feedback.frontModal();
  require(sec_modal != nullptr && sec_modal->title == "Invalid SEC Map Folder" &&
              sec_modal->severity == Severity::Error,
          "Invalid SEC folder modal must report Error severity and clear title");
  require(feedback.resolveFrontAlert(sec_modal->id),
          "Failed to resolve SEC error alert modal");

  controller.reportLoadError("Client load failed for Canary 15.25");
  require(dialog.getStatusMessage().find("Canary 15.25") != std::string::npos &&
              dialog.isStatusError(),
          "StartupController::reportLoadError must populate StartupDialog error status");

  std::cout << "[PASS] StartupController invalid SEC folder clears stale state & surfaces error\n";
}

void testStartupBrowseInvalidMapShowsModalAndNeverSavesRecent() {
  TestHarness::ScopedTempDir tmp("tme_startup_browse_invalid");
  LocalPlatformPaths platform_paths{tmp.path, tmp.path / "cfg"};
  Services::StoragePaths storage_paths(&platform_paths);
  Services::ConfigService config;
  config.setConfigPath(tmp.path / "config.toml");
  Services::ClientVersionRegistry registry(storage_paths);
  Services::RecentLocationsService recent;
  AppLogic::MapTabManager tab_manager;
  Brushes::BrushRegistry brush_registry;
  Services::TilesetService tileset_service(brush_registry);
  AppStateManager state_manager;
  FeedbackService feedback;
  TestSupport::MockFileDialogService file_dialogs;

  AppLogic::OperationCoordinator op_coord;
  AppLogic::MapOperationHandler map_ops(config, registry, recent, tab_manager,
                                        brush_registry, tileset_service,
                                        op_coord);
  UI::StartupDialog dialog;
  dialog.initialize(&registry, &config);
  AppLogic::StartupController controller(dialog, map_ops, config, registry,
                                         recent, state_manager);
  controller.setFileDialogService(&file_dialogs);
  controller.setFeedbackSink(&feedback);

  auto clickToolbarButton = [&](const char *label) {
    TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 720.0f));
    auto step = [&]() {
      TestHarness::runImGuiFrame(
          [&]() { dialog.render(controller.getRecentMaps(), 0u); });
    };
    step();
    ImGuiWindow *toolbar_win =
        PropertiesUiTestSupport::findWindowContaining("##ToolbarCard");
    require(toolbar_win != nullptr, "StartupDialog toolbar child must exist");
    PropertiesUiTestSupport::activateItem(toolbar_win,
                                          toolbar_win->GetID(label), step);
    controller.update();
    file_dialogs.drainMainThreadCallbacks();
  };

  // 1. Browsing an MHTML file disguised as Torena.otbm must NOT save it to
  //    Recent Maps and must show an Error alert modal via FeedbackModalHost.
  const fs::path fake_map = tmp.path / "Torena.otbm";
  {
    std::ofstream out(fake_map, std::ios::binary | std::ios::trunc);
    out << "From: <Saved by Blink>\r\n"
           "Snapshot-Content-Location: https://torena.rookgaard.pl/world/rook.otbm\r\n"
           "MIME-Version: 1.0\r\n";
    require(out.good(), "Failed to write fake MHTML OTBM fixture");
  }
  file_dialogs.next_open_result = {
      .outcome = Core::FileDialogOutcome::Selected,
      .paths = {fake_map},
  };
  clickToolbarButton(ICON_FA_FOLDER_OPEN " Browse Map");

  require(config.getRecentFiles().empty() && recent.getRecentMaps().empty() &&
              controller.getRecentMaps().empty(),
          "Invalid MHTML map must never be added to config, RecentLocationsService, or Startup list");
  require(!dialog.canLoadNow() && !dialog.getSelectedMapInfo().valid &&
              dialog.isStatusError(),
          "Invalid MHTML map must leave StartupDialog non-loadable with error status");
  require(feedback.hasPendingModals(),
          "Invalid MHTML map browse must queue an error alert modal");
  const auto alert = feedback.frontModal();
  require(alert != nullptr && alert->kind == ModalKind::Alert &&
              alert->severity == Severity::Error &&
              alert->title == "Invalid Map File" &&
              alert->message.find("Torena.otbm") != std::string::npos &&
              alert->message.find("MHTML") != std::string::npos,
          "Invalid map alert must name Torena.otbm and identify MHTML");

  // Render FeedbackModalHost and dismiss [OK].
  {
    TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 720.0f));
    UI::FeedbackModalHost modal_host;
    auto step = [&]() {
      TestHarness::runImGuiFrame([&]() { modal_host.render(feedback); });
    };
    step();
    step();
    ImGuiWindow *popup = ImGui::GetTopMostAndVisiblePopupModal();
    require(popup != nullptr && modal_host.isModalOpen(),
            "FeedbackModalHost must open Invalid Map File modal");
    PropertiesUiTestSupport::activateItem(
        popup, popup->GetID("###FeedbackOpt_0"), step);
    step();
    require(!modal_host.isModalOpen() && !feedback.hasPendingModals(),
            "Clicking OK must dismiss Invalid Map File modal");
  }

  // 2. Browsing a valid minimal OTBM file must stage it ephemerally in memory
  //    without persisting it to config/RecentLocationsService before Load Map,
  //    and reportLoadError() must evict the staged entry.
  const fs::path valid_map = tmp.path / "valid_minimal.otbm";
  {
    Domain::ChunkedMap map;
    map.createNew(64, 64, 1098, 2u, 3u, 57u, "ValidMinimal");
    Domain::ItemDefinitionStore store;
    const auto wr = IO::OtbmWriter::write(valid_map, map,
                                          Domain::OtbmVersion::V3, &store);
    require(wr.success, "Failed to write valid minimal OTBM fixture: " + wr.error);
  }
  file_dialogs.next_open_result = {
      .outcome = Core::FileDialogOutcome::Selected,
      .paths = {valid_map},
  };
  clickToolbarButton(ICON_FA_FOLDER_OPEN " Browse Map");

  require(controller.getRecentMaps().size() == 1u &&
              controller.getRecentMaps().front().ephemeral &&
              dialog.getSelectedIndex() == 0 &&
              config.getRecentFiles().empty() &&
              recent.getRecentMaps().empty(),
          "Valid browsed map must be staged ephemerally only until Load Map succeeds");

  controller.reportLoadError("Truncated OTBM stream");
  require(controller.getRecentMaps().empty() &&
              config.getRecentFiles().empty() &&
              recent.getRecentMaps().empty(),
          "reportLoadError must evict ephemerally staged map entry");
  require(dialog.getSelectedIndex() == -1 && !dialog.canLoadNow() &&
              dialog.isStatusError(),
          "reportLoadError must clear selection index, disable load, and set error status");

  // 3. Removing a persisted entry via StartupDialog Action::RemoveRecentMap
  //    must remove it from BOTH config.getRecentFiles() and RecentLocationsService.
  config.addRecentFile(Utils::fromUtf8Path(fake_map));
  recent.addRecentMap(fake_map, 0u);
  recent.saveToConfig(config);
  config.save();
  controller.refreshCaches();
  require(controller.getRecentMaps().size() == 1u &&
              config.getRecentFiles().size() == 1u &&
              recent.getRecentMaps().size() == 1u,
          "Precondition: persisted recent entry must exist in both stores");

  // Use the real RecentMapsPanel context-menu / remove flow via headless input:
  {
    TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 720.0f));
    auto step = [&]() {
      TestHarness::runImGuiFrame(
          [&]() { dialog.render(controller.getRecentMaps(), 0u); });
    };
    step();
    ImGuiWindow *list_win =
        PropertiesUiTestSupport::findWindowContaining("##RecentMapsList");
    require(list_win != nullptr, "RecentMapsList window must exist");
    const ImVec2 row_pos(list_win->Pos.x + 80.0f, list_win->Pos.y + 20.0f);
    ImGui::GetIO().AddMousePosEvent(row_pos.x, row_pos.y);
    step();
    ImGui::GetIO().AddMouseButtonEvent(1, true);
    step();
    ImGui::GetIO().AddMouseButtonEvent(1, false);
    step();
    step();
    ImGuiWindow *ctx = nullptr;
    for (ImGuiWindow *w : ImGui::GetCurrentContext()->Windows) {
      if (w && w->Active && (w->Flags & ImGuiWindowFlags_Popup)) {
        ctx = w;
        break;
      }
    }
    require(ctx != nullptr, "Recent Maps context menu must open on right-click");
    PropertiesUiTestSupport::activateItem(
        ctx, ctx->GetID("Remove from Recent Maps"), step);
    controller.update();
  }
  require(config.getRecentFiles().empty() && recent.getRecentMaps().empty() &&
              controller.getRecentMaps().empty(),
          "Remove from Recent Maps must delete entry from both config and RecentLocationsService");

  std::cout << "[PASS] StartupController Browse Map validates before staging, shows modal on invalid file, and syncs removal\n";
}

void testStartupLoadAlertsNewMapAndClearMissing() {
  TestHarness::ScopedTempDir tmp("tme_startup_alerts_matrix");
  LocalPlatformPaths platform_paths{tmp.path, tmp.path / "cfg"};
  Services::StoragePaths storage_paths(&platform_paths);
  Services::ConfigService config;
  config.setConfigPath(tmp.path / "config.toml");
  Services::ClientVersionRegistry registry(storage_paths);
  Services::RecentLocationsService recent;
  AppLogic::MapTabManager tab_manager;
  Brushes::BrushRegistry brush_registry;
  Services::TilesetService tileset_service(brush_registry);
  AppStateManager state_manager;
  FeedbackService feedback;
  TestSupport::MockFileDialogService file_dialogs;

  AppLogic::OperationCoordinator op_coord;
  AppLogic::MapOperationHandler map_ops(config, registry, recent, tab_manager,
                                        brush_registry, tileset_service,
                                        op_coord);
  UI::StartupDialog dialog;
  dialog.initialize(&registry, &config);
  AppLogic::StartupController controller(dialog, map_ops, config, registry,
                                         recent, state_manager);
  controller.setFileDialogService(&file_dialogs);
  controller.setFeedbackSink(&feedback);

  // 1. stageBrowsedMap must return -1 for a non-existent unpersisted path.
  {
    Presentation::StartupDashboardService dash(config, registry);
    require(dash.stageBrowsedMap(tmp.path / "does_not_exist.otbm") == -1,
            "stageBrowsedMap must return -1 when unpersisted path does not exist");
  }

  auto writeValidOtbm = [&](const fs::path &p, uint32_t items_major,
                            uint32_t items_minor, std::string_view name) {
    Domain::ChunkedMap map;
    map.createNew(64, 64, 1098, 2u, items_major, items_minor, std::string(name));
    Domain::ItemDefinitionStore store;
    const auto wr =
        IO::OtbmWriter::write(p, map, Domain::OtbmVersion::V3, &store);
    require(wr.success, "Failed to write OTBM fixture: " + wr.error);
  };

  auto doubleClickFirstRow = [&]() {
    TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 720.0f));
    auto step = [&]() {
      TestHarness::runImGuiFrame(
          [&]() { dialog.render(controller.getRecentMaps(), 0u); });
    };
    step();
    ImGuiWindow *list_win =
        PropertiesUiTestSupport::findWindowContaining("##RecentMapsList");
    require(list_win != nullptr, "RecentMapsList window must exist");
    PropertiesUiTestSupport::doubleClickScreenPos(
        step, list_win->Pos.x + 80.0f, list_win->Pos.y + 20.0f);
    controller.update();
  };

  auto expectAlert = [&](std::string_view expected_title,
                         std::string_view msg_substr = {}) {
    const auto modal = feedback.frontModal();
    require(modal != nullptr && modal->kind == ModalKind::Alert &&
                modal->title == expected_title,
            std::string("Expected alert modal '") +
                std::string(expected_title) + "', got: " +
                (modal ? modal->title : "<none>"));
    if (!msg_substr.empty()) {
      require(modal->message.find(msg_substr) != std::string::npos,
              std::string("Alert '") + std::string(expected_title) +
                  "' missing substring '" + std::string(msg_substr) +
                  "': " + modal->message);
    }
    require(feedback.resolveFrontAlert(modal->id),
            "Failed to resolve expected alert modal");
  };

  // 2. Double-clicking missing persisted entry shows "Map File Not Found".
  const fs::path missing_map = tmp.path / "gone_map.otbm";
  config.set("general.recent_files",
             std::vector<std::string>{Utils::fromUtf8Path(missing_map)});
  controller.refreshCaches();
  doubleClickFirstRow();
  expectAlert("Map File Not Found", "gone_map.otbm");

  // 3. Double-clicking invalid persisted entry shows "Invalid Map File".
  const fs::path invalid_map = tmp.path / "corrupt.otbm";
  writeFile(invalid_map, "NOT_AN_OTBM_HEADER");
  config.set("general.recent_files",
             std::vector<std::string>{Utils::fromUtf8Path(invalid_map)});
  controller.refreshCaches();
  doubleClickFirstRow();
  expectAlert("Invalid Map File", "corrupt.otbm");

  // 4. Double-clicking valid entry with no configured client shows "Client Not Configured".
  const fs::path valid_357_map = tmp.path / "valid_357.otbm";
  writeValidOtbm(valid_357_map, 3u, 57u, "Valid357");
  config.set("general.recent_files",
             std::vector<std::string>{Utils::fromUtf8Path(valid_357_map)});
  controller.refreshCaches();
  doubleClickFirstRow();
  expectAlert("Client Not Configured");

  // Register a ready OTB 3.58 client (passes validateClientFilesForLoad).
  const fs::path ready_client_dir = tmp.path / "ready_otb_358";
  writeFile(ready_client_dir / "Tibia.dat", "DAT");
  writeFile(ready_client_dir / "Tibia.spr", "SPR");
  writeFile(ready_client_dir / "items.otb", "OTBI");
  auto cv = makeProfile(1u, "Ready OTB 358", ready_client_dir,
                        Domain::ItemDataSource::OTB);
  cv.setOtbMajor(3u);
  cv.setOtbVersion(58u);
  cv.setCustomItemsDbPath(ready_client_dir / "items.otb");
  require(registry.addClient(cv), "addClient failed for Ready OTB 358");
  const uint32_t otb_idx = registry.getAllVersions().back()->getIndex();
  controller.refreshCaches();

  // 5. Double-clicking valid OTB 3.57 entry with OTB 3.58 client shows "Client Mismatch".
  controller.selectClientForSwitch(otb_idx);
  require(dialog.isSignatureMismatch() && !dialog.getSelectedMapInfo().is_sec,
          "Precondition: OTB 3.57 map with OTB 3.58 client must set signature_mismatch");
  doubleClickFirstRow();
  expectAlert("Client Mismatch", "Force Load");

  // 6. Double-clicking valid .sec folder with non-SRV OTB client shows tailored .sec mismatch.
  const fs::path valid_sec_dir = tmp.path / "valid_sec_folder";
  writeFile(valid_sec_dir / "1000-1000-07.sec", "");
  config.set("general.recent_files",
             std::vector<std::string>{Utils::fromUtf8Path(valid_sec_dir)});
  controller.refreshCaches();
  doubleClickFirstRow();
  // autoMatchClient finds no SRV client -> select the ready OTB client manually first.
  expectAlert("Client Not Configured");
  controller.selectClientForSwitch(otb_idx);
  require(dialog.isSignatureMismatch() && dialog.getSelectedMapInfo().is_sec,
          "Precondition: .sec folder with OTB client must set signature_mismatch");
  doubleClickFirstRow();
  expectAlert("Client Mismatch", "SEC maps require an SRV client");

  // 7. New Map after staged Browse Map clears staged entry and selects index 0 (created_map, !ephemeral).
  const fs::path staged_map = tmp.path / "staged_a.otbm";
  const fs::path created_map = tmp.path / "created_map.otbm";
  writeValidOtbm(staged_map, 3u, 57u, "StagedA");
  config.set("general.recent_files", std::vector<std::string>{});
  recent.removeRecentMap(valid_sec_dir);
  controller.refreshCaches();

  file_dialogs.next_open_result = {
      .outcome = Core::FileDialogOutcome::Selected,
      .paths = {staged_map},
  };
  file_dialogs.next_save_result = {
      .outcome = Core::FileDialogOutcome::Selected,
      .paths = {created_map},
  };
  {
    TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 720.0f));
    auto step = [&]() {
      TestHarness::runImGuiFrame(
          [&]() { dialog.render(controller.getRecentMaps(), 0u); });
    };
    step();
    ImGuiWindow *toolbar_win =
        PropertiesUiTestSupport::findWindowContaining("##ToolbarCard");
    require(toolbar_win != nullptr, "StartupDialog toolbar child must exist");
    PropertiesUiTestSupport::activateItem(
        toolbar_win, toolbar_win->GetID(ICON_FA_FOLDER_OPEN " Browse Map"),
        step);
    controller.update();
    file_dialogs.drainMainThreadCallbacks();
    require(controller.getRecentMaps().size() == 1u &&
                controller.getRecentMaps().front().ephemeral &&
                controller.getRecentMaps().front().path == staged_map,
            "Precondition: staged_a must be staged ephemerally at index 0");

    PropertiesUiTestSupport::activateItem(
        toolbar_win, toolbar_win->GetID(ICON_FA_FILE " New Map"), step);
    controller.update();
    step();
    step();

    ImGuiWindow *left_win =
        PropertiesUiTestSupport::findWindowContaining("##left");
    require(left_win != nullptr, "NewMapDialog ##left child must exist");
    PropertiesUiTestSupport::setInputTextValue(
        left_win, left_win->GetID("##mapname"), "created_map", step);

    // Select Ready OTB 358 from ##ver combo under ConfiguredClients -> otb_idx.
    ImGui::FocusWindow(left_win);
    ImGui::ActivateItemByID(left_win->GetID("##ver"));
    step();
    ImGui::ClearActiveID();
    ImGuiWindow *combo_popup = PropertiesUiTestSupport::activePopupWindow();
    require(combo_popup != nullptr, "NewMapDialog client combo popup must open");
    const ImGuiID group_id = combo_popup->GetID("ConfiguredClients");
    const ImGuiID opt_id =
        ImHashStr("Ready OTB 358 (1098) [Ready]", 0,
                  ImHashData(&otb_idx, sizeof(otb_idx), group_id));
    PropertiesUiTestSupport::activateItem(combo_popup, opt_id, step);

    ImGuiWindow *new_map_win =
        PropertiesUiTestSupport::findWindowContaining("New Map##EditorModal");
    require(new_map_win != nullptr, "New Map modal must be open");
    PropertiesUiTestSupport::activateItem(
        new_map_win, new_map_win->GetID(ICON_FA_CHECK " Create Map"), step);
    controller.update();
    file_dialogs.drainMainThreadCallbacks();
  }
  require(controller.getRecentMaps().size() == 1u &&
              !controller.getRecentMaps().front().ephemeral &&
              Utils::equalsPathIgnoreCase(
                  controller.getRecentMaps().front().path, created_map) &&
              dialog.getSelectedIndex() == 0,
          "New Map must clear earlier staged map and select persisted created_map at index 0");

  // 8. Clear Missing Maps preserves valid staged map at index 0 while clearing
  //    missing persisted entries from both config and RecentLocationsService.
  config.set("general.recent_files",
             std::vector<std::string>{Utils::fromUtf8Path(missing_map)});
  recent.removeRecentMap(created_map);
  recent.addRecentMap(missing_map, 0u);
  recent.saveToConfig(config);
  config.save();
  file_dialogs.next_open_result = {
      .outcome = Core::FileDialogOutcome::Selected,
      .paths = {staged_map},
  };
  {
    TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 720.0f));
    auto step = [&]() {
      TestHarness::runImGuiFrame(
          [&]() { dialog.render(controller.getRecentMaps(), 0u); });
    };
    step();
    ImGuiWindow *toolbar_win =
        PropertiesUiTestSupport::findWindowContaining("##ToolbarCard");
    require(toolbar_win != nullptr, "StartupDialog toolbar child must exist");
    PropertiesUiTestSupport::activateItem(
        toolbar_win, toolbar_win->GetID(ICON_FA_FOLDER_OPEN " Browse Map"),
        step);
    controller.update();
    file_dialogs.drainMainThreadCallbacks();
    require(controller.getRecentMaps().size() == 2u &&
                controller.getRecentMaps().front().ephemeral &&
                !controller.getRecentMaps()[1].exists &&
                dialog.getSelectedIndex() == 0,
            "Precondition: valid staged map at 0 and missing persisted map at 1");

    ImGuiWindow *list_win =
        PropertiesUiTestSupport::findWindowContaining("##RecentMapsList");
    require(list_win != nullptr, "RecentMapsList window must exist");
    ImGuiWindow *ctx = PropertiesUiTestSupport::openContextPopupAt(
        step, list_win->Pos.x + 80.0f, list_win->Pos.y + 20.0f);
    require(ctx != nullptr, "Recent Maps context menu must open");
    PropertiesUiTestSupport::activateItem(ctx, ctx->GetID("Clear Missing Maps"),
                                          step);
    controller.update();
  }
  require(config.getRecentFiles().empty() && recent.getRecentMaps().empty() &&
              controller.getRecentMaps().size() == 1u &&
              controller.getRecentMaps().front().ephemeral &&
              dialog.getSelectedIndex() == 0,
          "Clear Missing Maps must clear missing entries from both stores and keep staged map at index 0");

  // 9. Deleted staged map before Load Map cleans selection/load state and alerts.
  const fs::path valid_358_a = tmp.path / "valid_358_a.otbm";
  const fs::path valid_358_b = tmp.path / "valid_358_b.otbm";
  writeValidOtbm(valid_358_a, 3u, 58u, "Valid358A");
  writeValidOtbm(valid_358_b, 3u, 58u, "Valid358B");
  config.set("general.recent_files", std::vector<std::string>{});
  controller.refreshCaches();
  file_dialogs.next_open_result = {
      .outcome = Core::FileDialogOutcome::Selected,
      .paths = {valid_358_a},
  };
  {
    TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 720.0f));
    auto step = [&]() {
      TestHarness::runImGuiFrame(
          [&]() { dialog.render(controller.getRecentMaps(), 0u); });
    };
    step();
    ImGuiWindow *toolbar_win =
        PropertiesUiTestSupport::findWindowContaining("##ToolbarCard");
    require(toolbar_win != nullptr, "StartupDialog toolbar child must exist");
    PropertiesUiTestSupport::activateItem(
        toolbar_win, toolbar_win->GetID(ICON_FA_FOLDER_OPEN " Browse Map"),
        step);
    controller.update();
    file_dialogs.drainMainThreadCallbacks();
    require(controller.getRecentMaps().size() == 1u &&
                controller.getRecentMaps().front().ephemeral &&
                dialog.getSelectedIndex() == 0 && dialog.canLoadNow(),
            "Precondition: valid_358_a staged ephemerally and loadable");

    std::error_code rm_ec;
    fs::remove(valid_358_a, rm_ec);
    require(!rm_ec, "Failed to delete staged valid_358_a fixture");

    ImGuiWindow *footer_win =
        PropertiesUiTestSupport::findWindowContaining("##Footer");
    require(footer_win != nullptr, "StartupDialog footer child must exist");
    PropertiesUiTestSupport::activateItem(
        footer_win, footer_win->GetID(ICON_FA_FOLDER_OPEN " Load Map"), step);
    controller.update();
  }
  expectAlert("Map File Not Found", "valid_358_a.otbm");
  require(controller.getRecentMaps().empty() &&
              dialog.getSelectedIndex() == -1 && !dialog.canLoadNow() &&
              dialog.isStatusError(),
          "Deleted staged map before Load Map must clear selection, disable load, and set error status");

  // 9b. Browsing a non-existent path reports confirmed missing message and never stages.
  file_dialogs.next_open_result = {
      .outcome = Core::FileDialogOutcome::Selected,
      .paths = {tmp.path / "missing_browsed.otbm"},
  };
  {
    TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 720.0f));
    auto step = [&]() {
      TestHarness::runImGuiFrame(
          [&]() { dialog.render(controller.getRecentMaps(), 0u); });
    };
    step();
    ImGuiWindow *toolbar_win =
        PropertiesUiTestSupport::findWindowContaining("##ToolbarCard");
    require(toolbar_win != nullptr, "StartupDialog toolbar child must exist");
    PropertiesUiTestSupport::activateItem(
        toolbar_win, toolbar_win->GetID(ICON_FA_FOLDER_OPEN " Browse Map"),
        step);
    controller.update();
    file_dialogs.drainMainThreadCallbacks();
  }
  expectAlert("Invalid Map File", "Selected map file does not exist on disk.");
  require(controller.getRecentMaps().empty(),
          "Browsing a missing path must never stage or persist an entry");

  // 10. Fallback !canLoadNow() && !isSignatureMismatch() alert on double-click.
  writeValidOtbm(valid_358_a, 3u, 58u, "Valid358A");
  config.set("general.recent_files",
             std::vector<std::string>{Utils::fromUtf8Path(valid_358_b)});
  controller.refreshCaches();
  {
    TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 720.0f));
    auto step = [&]() {
      TestHarness::runImGuiFrame(
          [&]() { dialog.render(controller.getRecentMaps(), 0u); });
    };
    step();
    ImGuiWindow *list_win =
        PropertiesUiTestSupport::findWindowContaining("##RecentMapsList");
    require(list_win != nullptr, "RecentMapsList window must exist");
    PropertiesUiTestSupport::clickScreenPos(
        step, list_win->Pos.x + 80.0f, list_win->Pos.y + 20.0f);
    controller.update();
    require(dialog.canLoadNow() && !dialog.isSignatureMismatch(),
            "Precondition: valid_358_b matches Ready OTB 358");
  }
  dialog.setLoadEnabled(false);
  doubleClickFirstRow();
  expectAlert("Load Map", "Unable to load the selected map");

  // 11. Loading a different persisted entry evicts an abandoned staged map.
  {
    ScopedRegistryUnbindGuard unbind_guard{brush_registry, tileset_service};
    file_dialogs.next_open_result = {
        .outcome = Core::FileDialogOutcome::Selected,
        .paths = {valid_358_a},
    };
    TestHarness::ScopedHeadlessImGui imgui(ImVec2(1280.0f, 720.0f));
    auto step = [&]() {
      TestHarness::runImGuiFrame(
          [&]() { dialog.render(controller.getRecentMaps(), 0u); });
    };
    step();
    ImGuiWindow *toolbar_win =
        PropertiesUiTestSupport::findWindowContaining("##ToolbarCard");
    require(toolbar_win != nullptr, "StartupDialog toolbar child must exist");
    PropertiesUiTestSupport::activateItem(
        toolbar_win, toolbar_win->GetID(ICON_FA_FOLDER_OPEN " Browse Map"),
        step);
    controller.update();
    file_dialogs.drainMainThreadCallbacks();
    require(controller.getRecentMaps().size() == 2u &&
                controller.getRecentMaps().front().ephemeral &&
                !controller.getRecentMaps()[1].ephemeral,
            "Precondition: staged valid_358_a at 0 and persisted valid_358_b at 1");

    // Refresh frame so row 1 is rendered, then select row 1 and click Load Map.
    step();
    ImGuiWindow *list_win =
        PropertiesUiTestSupport::findWindowContaining("##RecentMapsList");
    require(list_win != nullptr, "RecentMapsList window must exist");
    PropertiesUiTestSupport::clickScreenPos(
        step, list_win->Pos.x + 80.0f, list_win->Pos.y + 72.0f);
    controller.update();
    require(dialog.getSelectedMapInfo().name == "valid_358_b" &&
                dialog.canLoadNow(),
            "Row 1 click must select persisted valid_358_b before Load Map");

    ImGuiWindow *footer_win =
        PropertiesUiTestSupport::findWindowContaining("##Footer");
    require(footer_win != nullptr, "StartupDialog footer child must exist");
    PropertiesUiTestSupport::activateItem(
        footer_win, footer_win->GetID(ICON_FA_FOLDER_OPEN " Load Map"), step);
    controller.update();
    if (op_coord.isRunning()) {
      MapEditor::TestSupport::drainCoordinator(op_coord);
    }
    if (const auto m = feedback.frontModal()) {
      (void)feedback.resolveFrontAlert(m->id);
    }
  }
  require(controller.getRecentMaps().size() == 1u &&
              !controller.getRecentMaps().front().ephemeral &&
              Utils::equalsPathIgnoreCase(
                  controller.getRecentMaps().front().path, valid_358_b) &&
              dialog.getSelectedIndex() == 0,
          "Loading persisted valid_358_b must evict abandoned staged map and reset selected index to 0");

  std::cout << "[PASS] StartupController load alerts, New Map staged eviction, and Clear Missing Maps\n";
}

void testReplaceRuleSetPersistenceFailureSurfacesFeedback() {
  TestHarness::ScopedTempDir tmp("tme_replace_persist_err");
  const Domain::ItemDefinitionStore store =
      MapEditor::Tests::ReplaceFixtures::makeBaseStore();
  MapEditor::Tests::ReplaceFixtures::FakeSession session;
  FeedbackService feedback;

  // Point rules_path at a directory so writing the TOML file fails cleanly
  const fs::path bad_rules_path = tmp.path / "rules_dir_collision";
  std::error_code ec;
  fs::create_directories(bad_rules_path, ec);

  Controllers::ReplaceController ctrl(
      [&](Controllers::ReplaceController::SessionID id)
          -> Controllers::ReplaceSessionBinding {
        return id == 1u ? session.bind(&store)
                        : Controllers::ReplaceSessionBinding{};
      },
      bad_rules_path, tmp.path / "cache", false);
  ctrl.setFeedbackSink(&feedback);
  ctrl.open(1u);

  const std::array<uint16_t, 1> src{100u};
  ctrl.addRulesWithSources(1u, src);
  const auto res = ctrl.saveRuleSetAs(1u, "BrokenSave");
  require(!res.ok, "Saving rule set over directory path must fail");
  const auto *st = ctrl.findSessionState(1u);
  require(st != nullptr && !st->banner_message.empty() &&
              st->banner_severity == Severity::Error,
          "Rule-set save failure must populate ReplaceSessionState error banner");
  const auto modal = feedback.frontModal();
  require(modal != nullptr && modal->kind == ModalKind::Alert &&
              modal->severity == Severity::Error,
          "Rule-set save failure must post an Error AlertRequest");

  std::cout << "[PASS] ReplaceController rule-set save failure surfaces banner & AlertRequest\n";
}

void testItemDefinitionStoreEnsureMetaItemPointerStability() {
  static_assert(std::is_nothrow_destructible_v<Domain::ItemDefinitionStore>);
  Domain::ItemDefinitionStore store;
  std::vector<Domain::ItemType> items;
  items.reserve(2u);
  Domain::ItemType t100;
  t100.server_id = 100u;
  t100.client_id = 100u;
  t100.group = Domain::ItemGroup::Ground;
  t100.sprite_ids = {42u};
  Domain::ItemType t101;
  t101.server_id = 101u;
  t101.client_id = 101u;
  t101.sprite_ids = {99u};
  items.push_back(t100);
  items.push_back(t101);
  store.setItems(std::move(items));
  require(!store.isCatalogSealed(), "Catalog must start unsealed after setItems");

  // Unsealed: ensureMetaItem appends directly into items_ so getItemTypes()
  // includes <metaitem> entries with 100% parity.
  for (uint16_t meta_id = 80u; meta_id <= 89u; ++meta_id) {
    store.ensureMetaItem(meta_id);
  }
  require(store.getItemCount() == 12u && store.getItemTypes().size() == 12u,
          "Unsealed ensureMetaItem must append directly into items_");
  for (uint16_t meta_id = 80u; meta_id <= 89u; ++meta_id) {
    const Domain::ItemType *m = store.getItemTypeByServerId(meta_id);
    require(m != nullptr && m->server_id == meta_id,
            "MetaItem must resolve by server_id");
    bool in_vec = false;
    for (const auto &entry : store.getItemTypes()) {
      if (entry.server_id == meta_id) {
        in_vec = true;
        break;
      }
    }
    require(in_vec, "getItemTypes() must include every <metaitem>");
  }

  store.sealCatalog();
  require(store.isCatalogSealed(), "isCatalogSealed() must be true after sealCatalog()");

  const Domain::ItemType *ptr_before = store.getItemTypeByServerId(100u);
  const size_t size_before = store.getItemTypes().size();
  require(store.getItemCount() == size_before,
          "getItemCount() must match const getItemTypes().size()");
  require(ptr_before != nullptr, "Item 100 must exist after sealCatalog()");

  // Sealed: EVERY mutator must uniformly throw std::logic_error without altering state.
  auto expectSealedThrow = [](auto &&fn, const char *op) {
    bool threw = false;
    try {
      fn();
    } catch (const std::logic_error &) {
      threw = true;
    }
    require(threw, std::string("Sealed catalog must throw std::logic_error on ") + op);
  };

  Domain::ItemType extra;
  extra.server_id = 95u;
  extra.client_id = 95u;
  expectSealedThrow([&] { store.upsertItem(extra); }, "upsertItem");
  for (uint16_t meta_id = 90u; meta_id <= 99u; ++meta_id) {
    expectSealedThrow([&] { store.ensureMetaItem(meta_id); }, "ensureMetaItem");
  }
  expectSealedThrow(
      [&] {
        (void)store.updateItemByServerId(
            100u, [](Domain::ItemType &it) { it.name = "mutated"; });
      },
      "updateItemByServerId");
  expectSealedThrow(
      [&] { store.forEachItemMutable([](Domain::ItemType &) {}); },
      "forEachItemMutable");
  expectSealedThrow(
      [&] { store.mutateBatch([](auto &) {}); }, "mutateBatch");
  expectSealedThrow([&] { store.clearBorderBindings(); }, "clearBorderBindings");
  expectSealedThrow(
      [&] { store.setRegisteredBorder(100u, true); }, "setRegisteredBorder");
  expectSealedThrow(
      [&] { store.setOptionalBorder(100u, true); }, "setOptionalBorder");
  expectSealedThrow(
      [&] { store.setBorderBaseGroundId(100u, 100u); }, "setBorderBaseGroundId");
  expectSealedThrow(
      [&] { store.markBorderBindingsApplied(); }, "markBorderBindingsApplied");

  require(store.getItemCount() == size_before &&
              store.getItemTypes().size() == size_before,
          "Sealed catalog must refuse adding new items");
  require(store.getItemTypeByServerId(90u) == nullptr &&
              store.getItemTypeByServerId(95u) == nullptr,
          "Refused items must not be indexed");
  const Domain::ItemType *ptr_after = store.getItemTypeByServerId(100u);
  require(ptr_after == ptr_before && ptr_before->server_id == 100u &&
              !ptr_before->sprite_ids.empty() && ptr_before->sprite_ids[0] == 42u,
          "Sealed catalog must preserve live ItemType* pointers without reallocation");

  store.clear();
  require(!store.isCatalogSealed(), "clear() must reset catalog_sealed_");

  // Verify mutateBatch restores server_id on violation and rebuilds client_id index.
  {
    Domain::ItemType a;
    a.server_id = 100u;
    a.client_id = 500u;
    Domain::ItemType b;
    b.server_id = 200u;
    b.client_id = 600u;
    store.setItems({a, b});

    bool bad_sid_threw = false;
    try {
      store.mutateBatch([](auto &editor) {
        (void)editor.updateByServerId(
            100u, [](Domain::ItemType &it) { it.server_id = 999u; });
      });
    } catch (const std::logic_error &) {
      bad_sid_threw = true;
    }
    require(bad_sid_threw,
            "mutateBatch must throw std::logic_error if server_id is modified");
    const Domain::ItemType *restored = store.getItemTypeByServerId(100u);
    require(restored != nullptr && restored->server_id == 100u &&
                store.getItemTypeByServerId(999u) == nullptr,
            "mutateBatch must restore original server_id on violation");

    bool found_in_batch = false;
    store.mutateBatch([&](auto &editor) {
      require(editor.updateByServerId(
                  100u, [](Domain::ItemType &it) { it.client_id = 777u; }),
              "Expected item 100 in mutateBatch");
      const auto matches = editor.findAllByClientId(777u);
      found_in_batch = (matches.size() == 1u && matches[0] == 100u);
    });
    require(found_in_batch,
            "BatchEditor::findAllByClientId must observe updated client_id inside batch");
    const Domain::ItemType *remapped = store.getItemTypeByClientId(777u);
    require(remapped != nullptr && remapped->server_id == 100u &&
                store.getItemTypeByClientId(500u) == nullptr &&
                store.getMaxClientId() == 777u,
            "mutateBatch must rebuild client_id index and max_client_id on exit");

    // Verify exception-unwind rebuild across all three mutators when a
    // callback mutates both client_id and server_id (triggering
    // std::logic_error while client_id_dirty == true).
    auto checkUnwindRebuild = [&](const char *op_name, auto &&mutator,
                                  uint32_t prev_cid, uint32_t new_cid,
                                  uint32_t bad_sid) {
      bool threw = false;
      try {
        mutator();
      } catch (const std::logic_error &) {
        threw = true;
      }
      require(threw,
              std::string(op_name) +
                  " must throw std::logic_error when server_id is mutated");
      const Domain::ItemType *by_sid = store.getItemTypeByServerId(100u);
      require(by_sid != nullptr && by_sid->server_id == 100u &&
                  store.getItemTypeByServerId(bad_sid) == nullptr,
              std::string(op_name) +
                  " must restore original server_id on unwind");
      const Domain::ItemType *by_cid = store.getItemTypeByClientId(new_cid);
      require(by_cid != nullptr && by_cid->server_id == 100u &&
                  store.getItemTypeByClientId(prev_cid) == nullptr &&
                  store.getMaxClientId() == new_cid,
              std::string(op_name) +
                  " must rebuild client_id index and max_client_id on unwind");
    };

    checkUnwindRebuild(
        "updateItemByServerId",
        [&] {
          (void)store.updateItemByServerId(100u, [](Domain::ItemType &it) {
            it.client_id = 811u;
            it.server_id = 991u;
          });
        },
        777u, 811u, 991u);

    checkUnwindRebuild(
        "forEachItemMutable",
        [&] {
          store.forEachItemMutable([](Domain::ItemType &it) {
            if (it.server_id == 100u) {
              it.client_id = 822u;
              it.server_id = 992u;
            }
          });
        },
        811u, 822u, 992u);

    checkUnwindRebuild(
        "mutateBatch",
        [&] {
          store.mutateBatch([](auto &editor) {
            (void)editor.updateByServerId(100u, [](Domain::ItemType &it) {
              it.client_id = 833u;
              it.server_id = 993u;
            });
          });
        },
        822u, 833u, 993u);
  }

  // Verify ClientDataService::setItems updates delegated max_server_id/hasServerIdSupport/epoch.
  {
    Services::ClientDataService cd;
    require(!cd.hasServerIdSupport() && cd.getMaxServerId() == 0u &&
                cd.getItemCount() == 0u,
            "Fresh ClientDataService must report empty delegated metadata");
    const uint64_t epoch0 = cd.getCatalogEpoch();
    cd.setItems({t100, t101});
    require(cd.getItemCount() == 2u && cd.getMaxServerId() == 101u &&
                cd.getMaxClientId() == 101u && cd.hasServerIdSupport() &&
                cd.getCatalogEpoch() > epoch0,
            "ClientDataService::setItems must update delegated IDs, count, and catalogEpoch");
    cd.sealCatalog();
    require(cd.getItemDefinitionStore().isCatalogSealed(),
            "ClientDataService::sealCatalog must seal underlying ItemDefinitionStore");
  }

  std::cout << "[PASS] ItemDefinitionStore sealCatalog, mutateBatch & ClientDataService parity\n";
}

void testOperationCoordinatorChainedStartPreservesModalDelay() {
  using Clock = AppLogic::OperationCoordinator::Clock;
  auto fake_now = Clock::time_point{std::chrono::milliseconds{1000}};
  bool stage2_started = false;
  bool stage2_modal_visible_immediately = false;
  float stage2_initial_fraction = 0.0f;
  bool stage2_done = false;
  AppLogic::OperationCoordinator coord(
      std::chrono::milliseconds{150}, [&fake_now]() { return fake_now; });

  require(coord.startAsync(AsyncOperationSpec{
              .title = "Loading Map",
              .initial_stage = "Stage 1",
              .initial_progress = 0.0f,
              .worker =
                  [](IProgressReporter &r) {
                    r.report(0.35f, "Stage 1 done");
                    return JobState::Completed;
                  },
              .on_complete =
                  [&](JobState st) {
                    require(st == JobState::Completed, "Stage 1 must complete");
                    stage2_started = coord.startAsync(AsyncOperationSpec{
                        .title = "Loading Map",
                        .initial_stage = "Stage 2",
                        .initial_progress = 0.40f,
                        .worker =
                            [](IProgressReporter &r) {
                              r.report(1.0f, "Stage 2 done");
                              return JobState::Completed;
                            },
                        .on_complete =
                            [&](JobState st2) {
                              require(st2 == JobState::Completed,
                                      "Stage 2 must complete");
                              stage2_done = true;
                            },
                    });
                    stage2_modal_visible_immediately =
                        coord.shouldShowProgressModal();
                    uint64_t jid = 0u, ver = 0u;
                    Core::UserFeedback::ProgressSnapshot snap{};
                    (void)coord.pollProgressSnapshot(jid, ver, snap);
                    stage2_initial_fraction = snap.fraction;
                  },
          }),
          "Stage 1 startAsync failed");

  fake_now += std::chrono::milliseconds{200};
  require(coord.shouldShowProgressModal(),
          "ProgressModal must be visible once elapsed >= 150ms");

  for (int i = 0; i < 400 && !stage2_done; ++i) {
    coord.tick();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  require(!coord.isRunning(),
          "OperationCoordinator failed to finish chained Stage 2");
  require(stage2_started && stage2_done, "Chained Stage 2 must execute");
  require(stage2_modal_visible_immediately,
          "Chaining Stage 2 inside on_complete must preserve modal visibility");
  require(stage2_initial_fraction >= 0.399f,
          "Chained Stage 2 must honor initial_progress=0.40");
  std::cout << "[PASS] OperationCoordinator chained start preserves modal delay\n";
}

void testTwoStageAsyncOtbmLoadCommitsMaterialsBeforeMapParsing() {
  TestHarness::ScopedTempDir tmp("tme_async_two_stage_otbm");
  const fs::path data_root = tmp.path / "data";
  const fs::path ver_dir = data_root / "test_pack";
  const fs::path client_dir = tmp.path / "client";
  const fs::path map_path = tmp.path / "test_world.otbm";

  MapEditor::TestSupport::writeMinimalDatAndSpr(client_dir, 102u, true);
  writeFile(ver_dir / "borders.xml",
            "<materials>\n"
            "  <border id=\"1\" type=\"optional\" group=\"1\">\n"
            "    <borderitem edge=\"n\" item=\"101\"/>\n"
            "  </border>\n"
            "</materials>\n");
  writeFile(ver_dir / "brushes.xml",
            "<materials>\n"
            "  <brush name=\"test_grass\" type=\"ground\" server_lookid=\"100\">\n"
            "    <item id=\"100\" chance=\"10\"/>\n"
            "    <border align=\"outer\" id=\"1\" ground_equivalent=\"100\"/>\n"
            "  </brush>\n"
            "</materials>\n");
  writeFile(ver_dir / "materials.xml",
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
            "</materials>\n");

  // Save a real OTBM map containing ground 100, border 101, and item 102.
  {
    Domain::ChunkedMap src_map;
    src_map.createNew(64, 64, 1098, 2, 3, 57, "Async two-stage test");
    auto *tile = src_map.getOrCreateTile(10, 10, 7);
    tile->setGround(std::make_unique<Domain::Item>(100u));
    tile->addItem(std::make_unique<Domain::Item>(101u));
    tile->addItem(std::make_unique<Domain::Item>(102u));
    const auto wr = IO::OtbmWriter::write(map_path, src_map);
    require(wr.success, "Failed to write test OTBM map: " + wr.error);
  }

  LocalPlatformPaths platform_paths{tmp.path, tmp.path / "user_cfg"};
  Services::StoragePaths storage_paths(&platform_paths);

  Services::ConfigService config;
  config.setConfigPath(tmp.path / "user_cfg" / "config.toml");
  Services::ClientVersionRegistry registry(storage_paths);
  Services::RecentLocationsService recent;
  Services::ViewSettings view_settings;
  AppLogic::MapTabManager tab_manager;
  Brushes::BrushRegistry brush_registry;
  Services::TilesetService tileset_service(brush_registry);
  FeedbackService feedback;

  Domain::ClientVersion cv;
  cv.setIndex(1u);
  cv.setVersion(1098u);
  cv.setName("Synthetic DAT 1098");
  cv.setClientPath(client_dir);
  cv.setDataSource(Domain::ItemDataSource::DAT);
  cv.setDataDirectory("test_pack");
  cv.setDatFormat(Domain::DatFormat::Format1057);
  cv.setExtendedOverride(true);
  cv.setFrameDurationsOverride(false);
  cv.setFrameGroupsOverride(false);
  require(registry.addClient(cv), "addClient failed");
  const uint32_t idx = registry.getAllVersions().back()->getIndex();

  AppLogic::OperationCoordinator op_coord;
  AppLogic::MapOperationHandler handler(config, registry, recent,
                                        tab_manager, brush_registry,
                                        tileset_service, op_coord);
  std::unique_ptr<Services::ClientDataService> loaded_cd;
  std::unique_ptr<Services::SpriteManager> loaded_sm;
  std::unique_ptr<Domain::ChunkedMap> loaded_map;
  bool callback_fired = false;
  ScopedRegistryUnbindGuard unbind_guard{brush_registry, tileset_service};
  handler.setFeedbackSink(&feedback);
  handler.setMapLoadedCallback(
      [&](std::unique_ptr<Domain::ChunkedMap> map,
          std::unique_ptr<Services::ClientDataService> cd,
          std::unique_ptr<Services::SpriteManager> sm,
          const Domain::Position &) {
        loaded_map = std::move(map);
        loaded_cd = std::move(cd);
        loaded_sm = std::move(sm);
        callback_fired = true;
      });

  handler.handleOpenRecentMap(map_path, idx, true, true);
  require(op_coord.isRunning(), "Async OTBM load must run via OperationCoordinator");
  MapEditor::TestSupport::drainCoordinator(op_coord);
  require(callback_fired && loaded_map != nullptr && loaded_cd != nullptr &&
              loaded_sm != nullptr,
          "Two-stage async OTBM load must complete and deliver map + client");

  // Verify Stage 1 committed materials.xml (<metaitem> + border metadata +
  // sealCatalog) BEFORE Stage 2 parsed the OTBM map.
  require(loaded_cd->getItemDefinitionStore().isCatalogSealed(),
          "Stage 1 commit must seal ItemDefinitionStore before Stage 2");
  require(loaded_cd->getItemTypeByServerId(80u) != nullptr &&
              loaded_cd->getItemTypeByServerId(89u) != nullptr,
          "MetaItems 80..89 must be registered during Stage 1 commit");
  const auto *border_type = loaded_cd->getItemTypeByServerId(101u);
  require(border_type != nullptr && border_type->is_registered_border &&
              border_type->border_base_ground_id == 100u,
          "Border metadata must be bound BEFORE Stage 2 OTBM parsing");

  const Domain::Tile *tile = loaded_map->getTile(10, 10, 7);
  require(tile != nullptr && tile->hasGround(), "Tile (10,10,7) must load");
  const Domain::Item *ground = tile->getGround();
  // Because Stage 1 bound border_base_ground_id=100 onto border 101 BEFORE
  // Stage 2 parsed the OTBM map, ground-typed border 101 cleanly heals over
  // base ground 100 (zero duplicate-ground warnings) and stays in ground_.
  const Domain::ItemType *expected_ground =
      loaded_cd->getItemTypeByServerId(101u);
  require(ground->getServerId() == 101u && ground->getType() == expected_ground,
          "Ground Item::getType() must point to live ItemDefinitionStore entry");
  require(!ground->getType()->sprite_ids.empty() &&
              ground->getType()->sprite_ids[0] == 2u,
          "Ground ItemType sprite_ids must be valid and readable");
  require(tile->hasOptionalBorder(),
          "Optional border flag must reconstruct during Stage 2 worker");
  require(tile->getItemCount() == 1u &&
              tile->getItems()[0]->getServerId() == 102u,
          "Item 102 must remain stacked on tile");
  for (const auto &it : tile->getItems()) {
    require(it != nullptr, "Null item on loaded tile");
    require(it->getType() == loaded_cd->getItemTypeByServerId(it->getServerId()),
            "Every stacked Item::getType() must match live ItemDefinitionStore");
  }

  std::cout << "[PASS] Two-stage async OTBM load commits materials before map parsing\n";
}

} // namespace

TME_TEST_MAIN(MapLoadErrorPropagationTests) {
  try {
    testClientDataSynchronizerExactErrors();
    testMapOperationHandlerFailureSurfacesAlertAndStartupBanner();
    testStartupInvalidSecFolderClearsStaleStatusAndSurfacesError();
    testStartupBrowseInvalidMapShowsModalAndNeverSavesRecent();
    testStartupLoadAlertsNewMapAndClearMissing();
    testReplaceRuleSetPersistenceFailureSurfacesFeedback();
    testItemDefinitionStoreEnsureMetaItemPointerStability();
    testOperationCoordinatorChainedStartPreservesModalDelay();
    testTwoStageAsyncOtbmLoadCommitsMaterialsBeforeMapParsing();
    std::cout << "ALL MapLoadErrorPropagationTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "MapLoadErrorPropagationTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
