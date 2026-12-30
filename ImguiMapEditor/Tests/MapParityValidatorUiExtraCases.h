#pragma once

#include "Application/Coordination/CloseFlowCoordinator.h"
#include "Application/Coordination/OperationCoordinator.h"
#include "Application/SessionLifecycleManager.h"
#include "Application/DialogContainer.h"
#include "Application/MapCallbackWiring.h"
#include "Application/MapOperationHandler.h"
#include "Application/MapTabManager.h"
#include "Brushes/BrushRegistry.h"
#include "Core/IPlatformPaths.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/FormatRules.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/MapParityValidatorController.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/ConfigService.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/RecentLocationsService.h"
#include "Services/StoragePaths.h"
#include "Services/TilesetService.h"
#include "Services/ViewSettings.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "Tests/TestTempDir.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <imgui.h>
#include <imgui_internal.h>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace MapParityValidatorUiExtra {

namespace fs = std::filesystem;
using namespace MapEditor;
using namespace MapEditor::Domain;
using namespace MapEditor::Domain::History;
using namespace MapEditor::Presentation;
using namespace MapEditor::Services;
using namespace MapEditor::UI;
using TestHarness::runImGuiFrame;
using TestHarness::ScopedHeadlessImGui;

inline void requireExtra(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

struct TempPlatformPaths final : Core::IPlatformPaths {
  fs::path base_dir;
  fs::path pref_dir;
  TempPlatformPaths(fs::path base, fs::path pref)
      : base_dir(std::move(base)), pref_dir(std::move(pref)) {}
  fs::path getBaseDir() const override { return base_dir; }
  fs::path getPrefDir() const override { return pref_dir; }
};

inline void clickAt(auto &&step_frame, float x, float y) {
  ImGuiIO &io = ImGui::GetIO();
  io.AddMousePosEvent(x, y);
  step_frame();
  io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
  step_frame();
  io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
  step_frame();
}

inline ImGuiWindow *findPopupContaining(std::string_view substr) {
  for (ImGuiWindow *w : ImGui::GetCurrentContext()->Windows) {
    if (w && w->Active &&
        std::string_view(w->Name).find(substr) != std::string_view::npos) {
      return w;
    }
  }
  return nullptr;
}

inline void testControllerClientReloadSafety() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));

  auto buildCat = [](bool item204_deprecated) {
    ItemDefinitionStore store;
    std::vector<ItemType> items;
    ItemType g{};
    g.server_id = 100;
    g.client_id = 100;
    g.group = ItemGroup::Ground;
    items.push_back(std::move(g));
    ItemType dep{};
    dep.server_id = 204;
    dep.client_id = 204;
    dep.group = item204_deprecated ? ItemGroup::Deprecated : ItemGroup::None;
    items.push_back(std::move(dep));
    store.setItems(std::move(items));
    return store;
  };

  auto live_catalog = std::make_unique<ItemDefinitionStore>(buildCat(true));
  uint64_t live_epoch = 1u;
  auto live_client = std::make_unique<ClientVersion>(1, 1098, "10.98", 57);
  live_client->setDataSource(ItemDataSource::OTB);
  live_client->setOtbMajor(3);

  auto live_map = std::make_unique<ChunkedMap>();
  live_map->createNew(64, 64, 1098);
  live_map->setName("ReloadSafety");
  live_map->setFormatProfile(resolveDefaultMapFormatProfile(*live_client));
  auto ver = live_map->getVersion();
  ver.items_major_version = 3;
  ver.items_minor_version = 57;
  live_map->setVersion(ver);
  Tile *t = live_map->getOrCreateTile({4, 4, 7});
  t->emplaceGround(100, live_catalog->getItemTypeByServerId(100));
  t->addItemDirect(std::make_unique<Item>(204));
  HistoryManager hist;

  MapParityValidatorController ctrl;
  ctrl.setLiveContextProvider([&]() {
    return MapParityValidatorController::LiveContext{
        .session_id = live_map ? 1u : 0u,
        .map = live_map.get(),
        .map_name = live_map ? live_map->getName() : std::string{},
        .catalog = live_catalog.get(),
        .catalog_epoch = live_epoch,
        .client_version = live_client.get(),
        .history = &hist,
    };
  });

  ctrl.open();
  requireExtra(ctrl.getLastReport().error_count == 1u,
               "Initial catalog must detect deprecated item 204 as 1 error");
  runImGuiFrame([&]() { ctrl.render(); });

  // Simulate client reload/switch: free old catalog & ClientVersion and
  // allocate fresh instances where item 204 is no longer deprecated.
  live_catalog.reset();
  live_client.reset();
  live_catalog = std::make_unique<ItemDefinitionStore>(buildCat(false));
  live_epoch = 2u;
  live_client = std::make_unique<ClientVersion>(2, 1098, "10.98-Reloaded", 57);
  live_client->setDataSource(ItemDataSource::OTB);
  live_client->setOtbMajor(3);

  requireExtra(ctrl.rescan().error_count == 0u,
               "LiveContextProvider must resolve reloaded catalog without UAF");
  runImGuiFrame([&]() { ctrl.render(); });

  // Unload map & client completely while dialog stays open -> safe null handling
  live_map.reset();
  live_catalog.reset();
  live_client.reset();
  runImGuiFrame([&]() { ctrl.render(); });
  requireExtra(ctrl.rescan().empty(),
               "Unloading map/client while open must safely clear cache without UAF");
  ctrl.close();

  // [Stop] during initial scan must NOT auto-restart on subsequent render() frames,
  // and fixIssue / fixAllSafe must post StatusBar feedback via IFeedbackSink.
  {
    ItemDefinitionStore cat = buildCat(true);
    ClientVersion cv(1, 1098, "10.98", 57);
    cv.setDataSource(ItemDataSource::OTB);
    cv.setOtbMajor(3);

    ChunkedMap map;
    map.createNew(512, 512, 1098);
    map.setName("StopNonRestartMap");
    map.setFormatProfile(resolveDefaultMapFormatProfile(cv));
    auto v = map.getVersion();
    v.items_major_version = 3;
    v.items_minor_version = 57;
    map.setVersion(v);
    // Populate 8 chunks so a 0ns initial budget stops mid-scan.
    for (int32_t cx = 0; cx < 8; ++cx) {
      Tile *ct = map.getOrCreateTile({cx * 32 + 2, 2, 7});
      ct->emplaceGround(100, cat.getItemTypeByServerId(100));
      if (cx < 3) {
        ct->addItemDirect(std::make_unique<Item>(204));
      }
    }
    HistoryManager local_hist;
    Services::UserFeedback::FeedbackService feedback;

    MapParityValidatorController stop_ctrl;
    stop_ctrl.setFeedbackSink(&feedback);
    stop_ctrl.setLiveContextProvider([&]() {
      return MapParityValidatorController::LiveContext{
          .session_id = 77u,
          .map = &map,
          .map_name = map.getName(),
          .catalog = &cat,
          .catalog_epoch = 1u,
          .client_version = &cv,
          .history = &local_hist,
      };
    });

    stop_ctrl.getDialog().open();
    stop_ctrl.startRescan(std::chrono::nanoseconds(0));
    requireExtra(stop_ctrl.isScanning(),
                 "0ns initial budget over 8 chunks must leave scan running");
    stop_ctrl.stopScan();
    requireExtra(!stop_ctrl.isScanning(), "stopScan must cancel active scan");

    for (int frame = 0; frame < 3; ++frame) {
      runImGuiFrame([&]() { stop_ctrl.render(); });
      requireExtra(!stop_ctrl.isScanning(),
                   "Stopping initial parity scan must NOT auto-restart on render()");
    }

    // Explicit rescan resumes and completes.
    stop_ctrl.startRescan(std::chrono::milliseconds(500));
    for (int i = 0; i < 32 && stop_ctrl.isScanning(); ++i) {
      stop_ctrl.processFrame(std::chrono::milliseconds(500));
    }
    requireExtra(!stop_ctrl.isScanning() &&
                     stop_ctrl.getLastReport().error_count == 3u,
                 "Rescan must detect 3 deprecated items");

    const uint32_t first_id = stop_ctrl.getLastReport().issues.front().id;
    feedback.clearStatus();
    const auto fix1 = stop_ctrl.fixIssue(first_id);
    requireExtra(fix1.anyChanged(), "fixIssue must fix deprecated item");
    const auto st1 = feedback.activeStatus();
    requireExtra(st1.has_value() &&
                     st1->severity == Core::UserFeedback::Severity::Success &&
                     st1->summary.find("Fixed parity issue") != std::string::npos,
                 "fixIssue must post Success status via IFeedbackSink");

    for (int i = 0; i < 32 && stop_ctrl.isScanning(); ++i) {
      stop_ctrl.processFrame(std::chrono::milliseconds(500));
    }
    feedback.clearStatus();
    const auto fix_all = stop_ctrl.fixAllSafe();
    requireExtra(fix_all.issues_fixed == 2u,
                 "fixAllSafe must fix remaining 2 deprecated items");
    const auto st2 = feedback.activeStatus();
    requireExtra(st2.has_value() &&
                     st2->severity == Core::UserFeedback::Severity::Success &&
                     st2->summary.find("Fixed 2 parity issue(s)") !=
                         std::string::npos,
                 "fixAllSafe must post Success status via IFeedbackSink");

    for (int i = 0; i < 32 && stop_ctrl.isScanning(); ++i) {
      stop_ctrl.processFrame(std::chrono::milliseconds(500));
    }
    feedback.clearStatus();
    const auto fix_none = stop_ctrl.fixAllSafe();
    requireExtra(!fix_none.anyChanged(),
                 "Second fixAllSafe on clean map must make no changes");
    const auto st3 = feedback.activeStatus();
    requireExtra(st3.has_value() &&
                     st3->severity == Core::UserFeedback::Severity::Info &&
                     st3->summary.find("No auto-fixable parity issues found.") !=
                         std::string::npos,
                 "fixAllSafe with 0 fixable issues must post Info status via IFeedbackSink");
    stop_ctrl.close();
  }
}

inline void testDirectSaveBeforeCloseAndSaveAllWithoutModal() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  TestHarness::ScopedTempDir tmp("tme-direct-save-continuations");
  TempPlatformPaths platform_paths{tmp.path, tmp.path / "cfg"};
  StoragePaths storage_paths(&platform_paths);

  ConfigService config;
  config.setConfigPath(tmp.path / "cfg" / "config.toml");
  ClientVersionRegistry versions(storage_paths);
  RecentLocationsService recent;
  ViewSettings view_settings;
  AppLogic::MapTabManager tabs;
  Brushes::BrushRegistry brushes;
  TilesetService tilesets(brushes);
  AppLogic::OperationCoordinator op_coord;
  AppLogic::MapOperationHandler ops(config, versions, recent,
                                    tabs, brushes, tilesets, op_coord);
  ops.setStoragePaths(storage_paths);
  DialogContainer dialogs;

  auto makeCanaryErrorMap = [&](const std::string &name, const fs::path &path) {
    auto m = std::make_unique<ChunkedMap>();
    m->createNew(64, 64, 1525, toRawOtbmVersion(OtbmVersion::V5), 0, 0);
    m->setName(name);
    m->setFilename(MapEditor::Utils::fromUtf8Path(path));
    m->setFormatProfile(MapFormatProfile{
        .server_family = ServerFamily::Canary,
        .otbm_version = OtbmVersion::V5,
        .spawn_mode = SpawnStorageMode::SplitMonsterNpc,
        .zone_system_id = std::string(ZoneSystems::kCanary),
        .fluid_mapping = FluidMapping::Canary,
    });
    return m;
  };
  auto makeCleanMap = [&](const std::string &name, const fs::path &path) {
    auto m = std::make_unique<ChunkedMap>();
    m->createNew(64, 64, 1098, toRawOtbmVersion(OtbmVersion::V3), 3, 57);
    m->setName(name);
    m->setFilename(MapEditor::Utils::fromUtf8Path(path));
    return m;
  };

  const fs::path p0 = tmp.path / "tab0_inactive_err.otbm";
  const fs::path p1 = tmp.path / "tab1_active_clean.otbm";
  const fs::path p2 = tmp.path / "tab2_err.otbm";
  tabs.openMap(makeCanaryErrorMap("tab0_err", p0), p0);
  tabs.openMap(makeCleanMap("tab1_clean", p1), p1);
  tabs.getSession(0)->setModified(true);
  tabs.getSession(1)->setModified(true);
  tabs.setActiveTab(1); // Tab 0 is INACTIVE, Tab 1 is ACTIVE!

  Services::UserFeedback::FeedbackService feedback;
  AppLogic::SessionLifecycleManager lifecycle;
  AppLogic::CloseFlowCoordinator close_flow({
      .tab_manager = &tabs,
      .session_lifecycle = &lifecycle,
      .feedback_sink = &feedback,
      .hooks =
          AppLogic::CloseFlowCoordinator::ActionHooks{
              .save_session_async =
                  [&](AppLogic::EditorSession::SessionID sid,
                      std::function<void(bool)> cb) {
                    ops.saveSessionAsync(sid, std::move(cb));
                  },
          },
  });
  auto drainOps = [&]() {
    for (int i = 0; i < 3000 && op_coord.isRunning(); ++i) {
      op_coord.tick();
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    requireExtra(!op_coord.isRunning(), "OperationCoordinator failed to finish");
  };

  // 1) Inactive-tab Save-Before-Close saves Tab 0 immediately via real Save button click
  //    (no Pre-Save Gate modal) and closes Tab 0 only.
  close_flow.requestCloseTabByIndex(0);
  {
    auto step = [&]() {
      runImGuiFrame([&]() { dialogs.feedback_modal_host.render(feedback); });
    };
    step();
    step();
    ImGuiWindow *popup = ImGui::GetTopMostAndVisiblePopupModal();
    requireExtra(popup != nullptr && dialogs.feedback_modal_host.isModalOpen(),
                 "FeedbackModalHost must open Unsaved Changes choice for dirty inactive tab");
    PropertiesUiTestSupport::activateItem(
        popup, popup->GetID("###FeedbackOpt_0"), step);
    step();
    requireExtra(!dialogs.feedback_modal_host.isModalOpen(),
                 "Clicking Save button on Unsaved Changes modal must dismiss popup");
    drainOps();
    close_flow.processDeferredCommit();
  }
  requireExtra(fs::exists(p0) && !tabs.getSession(0)->isModified() &&
                   !fs::exists(p1) && tabs.getSession(1)->isModified() &&
                   lifecycle.extractDeferredSessions(tabs) &&
                   tabs.getTabCount() == 1 &&
                   tabs.getSession(0)->getMap()->getName() == "tab1_clean",
               "Direct Save-Before-Close must save & close Tab 0 immediately and leave active Tab 1 untouched");

  // 2) Save All executes across all 3 tabs without any Pre-Save Gate modal
  std::error_code ec;
  fs::remove(p0, ec);
  tabs.openMap(makeCleanMap("tab0_clean", p0), p0);
  tabs.openMap(makeCanaryErrorMap("tab2_err", p2), p2);
  tabs.getSession(0)->setModified(true);
  tabs.getSession(1)->setModified(true);
  tabs.getSession(2)->setModified(true);

  ops.handleSaveAllMaps();
  drainOps();
  requireExtra(fs::exists(p0) && !tabs.getSession(0)->isModified() &&
                   fs::exists(p1) && !tabs.getSession(1)->isModified() &&
                   fs::exists(p2) && !tabs.getSession(2)->isModified(),
               "Save All must save all dirty tabs directly without any modal");
}

} // namespace MapParityValidatorUiExtra
