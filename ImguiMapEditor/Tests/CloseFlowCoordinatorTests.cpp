#include "Application/AppStateManager.h"
#include "Application/ClientVersionManager.h"
#include "Application/Coordination/CloseFlowCoordinator.h"
#include "Application/Coordination/OperationCoordinator.h"
#include "Application/MapLoadingService.h"
#include "Application/MapSaveCoordinator.h"
#include "Application/MapTabManager.h"
#include "Application/PlatformManager.h"
#include "Application/SessionLifecycleManager.h"
#include "Brushes/BrushRegistry.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/ClientConfigurationController.h"
#include "Presentation/Dialogs/EntityPropertiesController.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Services/AppSettings.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/TilesetService.h"
#include "Tests/FeedbackTestSupport.h"
#include "Tests/MockFileDialogService.h"
#include "Tests/TestTempDir.h"
#include "UI/Dialogs/Properties/EntityPropertiesWindow.h"
#include "Utils/PathUtf8.h"
#include "Tests/TestEntry.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor;
using namespace MapEditor::AppLogic;
using namespace MapEditor::Core::UserFeedback;
using namespace MapEditor::Services::UserFeedback;

void require(bool cond, const std::string &msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

std::unique_ptr<Domain::ChunkedMap> makeTestMap(const std::string &name) {
  auto map = std::make_unique<Domain::ChunkedMap>();
  map->createNew(64, 64, 1098,
                 Domain::toRawOtbmVersion(Domain::OtbmVersion::V3), 3, 57);
  map->setName(name);
  return map;
}

void testSingleDirtyTabSaveDiscardCancel() {
  MapTabManager tabs;
  SessionLifecycleManager lifecycle;
  AppStateManager state_mgr;
  state_mgr.transition(AppStateManager::State::Editor);
  Services::AppSettings settings;
  FeedbackService feedback;

  tabs.openMap(makeTestMap("alpha"), Utils::toUtf8Path("alpha.otbm"));
  tabs.getSession(0)->setModified(true);

  std::vector<EditorSession::SessionID> saved_sids;
  CloseFlowCoordinator flow({
      .tab_manager = &tabs,
      .session_lifecycle = &lifecycle,
      .state_manager = &state_mgr,
      .app_settings = &settings,
      .feedback_sink = &feedback,
      .hooks =
          CloseFlowCoordinator::ActionHooks{
              .save_session_async =
                  [&](EditorSession::SessionID sid,
                      std::function<void(bool)> cb) {
                    saved_sids.push_back(sid);
                    if (auto *s = tabs.findSessionById(sid)) {
                      s->setModified(false);
                    }
                    cb(true);
                  },
          },
  });

  // 1) Cancel via option 2 aborts with 0 tabs closed.
  flow.requestCloseTab(tabs.getSession(0)->getID());
  require(flow.state() == CloseFlowCoordinator::State::PromptingMaps,
          "Single dirty tab must enter PromptingMaps");
  require(flow.isTabMutationFrozen(),
          "Tab mutations must be frozen while prompting");
  const auto modal = feedback.frontModal();
  require(modal != nullptr && modal->kind == ModalKind::Choice &&
              modal->options.size() == 3u && modal->subtitle.empty(),
          "Single dirty map must show 3-option choice with empty multi-map subtitle");
  require(feedback.resolveFrontChoice(2u, modal->id), "Cancel resolution failed");
  flow.processDeferredCommit();
  require(flow.state() == CloseFlowCoordinator::State::Idle &&
              !lifecycle.extractDeferredSessions(tabs) &&
              tabs.getTabCount() == 1 && saved_sids.empty(),
          "Cancel must abort flow with 0 tabs closed");

  // 2) Discard via option 1 commits close without saving.
  flow.requestCloseTab(tabs.getSession(0)->getID());
  const auto modal2 = feedback.frontModal();
  require(modal2 != nullptr && feedback.resolveFrontChoice(1u, modal2->id),
          "Discard resolution failed");
  require(flow.state() == CloseFlowCoordinator::State::ReadyToCommit,
          "Discard must advance single-tab close to ReadyToCommit");
  flow.processDeferredCommit();
  require(flow.state() == CloseFlowCoordinator::State::Idle &&
              lifecycle.extractDeferredSessions(tabs) &&
              tabs.getTabCount() == 0 && saved_sids.empty(),
          "Discard must commit close tab 0 without saving");

  // 3) Save via option 0 saves session and commits close.
  tabs.openMap(makeTestMap("alpha_save"), Utils::toUtf8Path("alpha_save.otbm"));
  tabs.getSession(0)->setModified(true);
  flow.requestCloseTab(tabs.getSession(0)->getID());
  const auto modal3 = feedback.frontModal();
  require(modal3 != nullptr && feedback.resolveFrontChoice(0u, modal3->id),
          "Save resolution failed");
  require(flow.state() == CloseFlowCoordinator::State::ReadyToCommit,
          "Successful Save must reach ReadyToCommit");
  flow.processDeferredCommit();
  require(saved_sids.size() == 1u && lifecycle.extractDeferredSessions(tabs) &&
              tabs.getTabCount() == 0,
          "Save must save tab 0 and commit close");

  std::cout << "[PASS] Single dirty tab Save/Discard/Cancel\n";
}

void testThreeDirtyTabsSequentialPriorityFrontAndFocus() {
  MapTabManager tabs;
  AppStateManager state_mgr;
  state_mgr.transition(AppStateManager::State::Editor);
  Services::AppSettings settings;
  FeedbackService feedback;

  tabs.openMap(makeTestMap("m1"), Utils::toUtf8Path("m1.otbm"));
  tabs.openMap(makeTestMap("m2"), Utils::toUtf8Path("m2.otbm"));
  tabs.openMap(makeTestMap("m3"), Utils::toUtf8Path("m3.otbm"));
  tabs.getSession(0)->setModified(true);
  tabs.getSession(1)->setModified(true);
  tabs.getSession(2)->setModified(true);
  tabs.setActiveTab(2);

  // Queue an unrelated Normal-priority alert BEFORE starting close flow;
  // CloseFlowCoordinator must use ModalPriority::Front to prompt ahead of it!
  feedback.postAlert({
      .severity = Severity::Info,
      .priority = ModalPriority::Normal,
      .title = "Background Notice",
      .summary = "Queued before close flow.",
      .source = "Test",
  });

  std::vector<int> focused_tabs;
  std::vector<EditorSession::SessionID> saved_sids;
  int workspace_closes = 0;

  CloseFlowCoordinator flow({
      .tab_manager = &tabs,
      .state_manager = &state_mgr,
      .app_settings = &settings,
      .feedback_sink = &feedback,
      .hooks =
          CloseFlowCoordinator::ActionHooks{
              .save_session_async =
                  [&](EditorSession::SessionID sid,
                      std::function<void(bool)> cb) {
                    saved_sids.push_back(sid);
                    if (auto *s = tabs.findSessionById(sid)) {
                      s->setModified(false);
                    }
                    cb(true);
                  },
              .focus_tab =
                  [&](int idx) {
                    focused_tabs.push_back(idx);
                    tabs.setActiveTab(idx);
                  },
              .commit_workspace_close = [&](uint32_t) { ++workspace_closes; },
          },
  });

  flow.requestCloseAllMaps();

  // Map 1 of 3 (front of queue ahead of Background Notice!)
  const auto m1 = feedback.frontModal();
  require(m1 != nullptr && m1->kind == ModalKind::Choice &&
              m1->subtitle == "Map 1 of 3" && tabs.getActiveTabIndex() == 0,
          "Step 1 must preempt Normal queue with 'Map 1 of 3' and focus tab 0");

  // Duplicate trigger while prompting must be ignored!
  const size_t pending_before = feedback.pendingModalCount();
  flow.requestCloseAllMaps();
  flow.requestEditorWindowClose();
  flow.requestCloseTab(tabs.getSession(1)->getID());
  require(feedback.pendingModalCount() == pending_before,
          "Duplicate close requests while active must be ignored");

  // Save Map 1 -> chains Map 2 of 3 (still at Front ahead of Background Notice!)
  require(feedback.resolveFrontChoice(0u, m1->id), "Save Map 1 failed");
  const auto m2 = feedback.frontModal();
  require(m2 != nullptr && m2->kind == ModalKind::Choice &&
              m2->subtitle == "Map 2 of 3" && tabs.getActiveTabIndex() == 1,
          "Step 2 must chain 'Map 2 of 3' at ModalPriority::Front and focus tab 1");

  // Discard Map 2 -> chains Map 3 of 3
  require(feedback.resolveFrontChoice(1u, m2->id), "Discard Map 2 failed");
  const auto m3 = feedback.frontModal();
  require(m3 != nullptr && m3->kind == ModalKind::Choice &&
              m3->subtitle == "Map 3 of 3" && tabs.getActiveTabIndex() == 2,
          "Step 3 must chain 'Map 3 of 3' at ModalPriority::Front and focus tab 2");

  // Save Map 3 -> reaches ReadyToCommit
  require(feedback.resolveFrontChoice(0u, m3->id), "Save Map 3 failed");
  require(flow.state() == CloseFlowCoordinator::State::ReadyToCommit &&
              workspace_closes == 0,
          "Commit must be deferred until processDeferredCommit()");
  flow.processDeferredCommit();
  require(workspace_closes == 1 && saved_sids.size() == 2u &&
              saved_sids[0] == tabs.getSession(0)->getID() &&
              saved_sids[1] == tabs.getSession(2)->getID() &&
              focused_tabs == std::vector<int>({0, 1, 2}),
          "Sequential 3-map Save/Discard/Save must save maps 1 & 3 and commit once");

  // Queued Background Notice must still be intact behind the resolved Front flow!
  const auto remaining = feedback.frontModal();
  require(remaining != nullptr && remaining->title == "Background Notice",
          "Normal-priority alert queued earlier must remain intact after Front flow");

  std::cout << "[PASS] 3 dirty tabs sequential ModalPriority::Front & duplicate guard\n";
}

void testAbortOnSaveFailureLeavesZeroTabsClosed() {
  MapTabManager tabs;
  AppStateManager state_mgr;
  state_mgr.transition(AppStateManager::State::Editor);
  FeedbackService feedback;

  tabs.openMap(makeTestMap("one"), Utils::toUtf8Path("one.otbm"));
  tabs.openMap(makeTestMap("two"), Utils::toUtf8Path("two.otbm"));
  tabs.getSession(0)->setModified(true);
  tabs.getSession(1)->setModified(true);

  std::function<void(bool)> pending_save_cb;
  int workspace_closes = 0;

  CloseFlowCoordinator flow({
      .tab_manager = &tabs,
      .state_manager = &state_mgr,
      .feedback_sink = &feedback,
      .hooks =
          CloseFlowCoordinator::ActionHooks{
              .save_session_async =
                  [&](EditorSession::SessionID, std::function<void(bool)> cb) {
                    pending_save_cb = std::move(cb);
                  },
              .commit_workspace_close = [&](uint32_t) { ++workspace_closes; },
          },
  });

  flow.requestCloseAllMaps();
  // Discard Map 1 of 2
  const auto m1 = feedback.frontModal();
  require(m1 != nullptr && feedback.resolveFrontChoice(1u, m1->id),
          "Discard Map 1 failed");
  // Save Map 2 of 2 (async pending)
  const auto m2 = feedback.frontModal();
  require(m2 != nullptr && feedback.resolveFrontChoice(0u, m2->id),
          "Save Map 2 trigger failed");
  require(flow.state() == CloseFlowCoordinator::State::SavingMap &&
              flow.isTabMutationFrozen() && static_cast<bool>(pending_save_cb),
          "Async save must hold coordinator in SavingMap with frozen tabs");

  // Re-entrancy while SavingMap must also be ignored
  flow.requestExit();
  require(flow.state() == CloseFlowCoordinator::State::SavingMap,
          "Duplicate request during SavingMap must be ignored");

  // Simulate save failure / Save As cancel -> aborts entire flow with 0 tabs closed!
  pending_save_cb(false);
  flow.processDeferredCommit();
  require(flow.state() == CloseFlowCoordinator::State::Idle &&
              workspace_closes == 0 && tabs.getTabCount() == 2,
          "Save failure on Map 2 must abort entire flow with 0 tabs closed");

  std::cout << "[PASS] Abort on save failure leaves 0 tabs closed\n";
}

void testEditorCloseActionModes() {
  MapTabManager tabs;
  AppStateManager state_mgr;
  state_mgr.transition(AppStateManager::State::Editor);
  Services::AppSettings settings;
  FeedbackService feedback;
  tabs.openMap(makeTestMap("clean"), Utils::toUtf8Path("clean.otbm"));

  int workspace_closes = 0;
  int quits = 0;
  int config_close_calls = 0;

  CloseFlowCoordinator flow({
      .tab_manager = &tabs,
      .state_manager = &state_mgr,
      .app_settings = &settings,
      .feedback_sink = &feedback,
      .hooks =
          CloseFlowCoordinator::ActionHooks{
              .close_client_config_dialog = [&]() { ++config_close_calls; },
              .commit_workspace_close = [&](uint32_t) { ++workspace_closes; },
              .quit_application = [&]() { ++quits; },
          },
  });

  // Default: ReturnToStartupMenu -> closes workspace without quitting and
  // invokes close_client_config_dialog on workspace exit.
  settings.editorCloseAction = Services::EditorCloseAction::ReturnToStartupMenu;
  flow.requestWindowClose();
  require(flow.state() == CloseFlowCoordinator::State::ReadyToCommit,
          "Clean editor ReturnToStartupMenu must commit immediately");
  flow.processDeferredCommit();
  require(workspace_closes == 1 && config_close_calls == 1 && quits == 0,
          "ReturnToStartupMenu must close workspace & notify client config without quitting");

  // CloseAllMaps also invokes close_client_config_dialog on workspace exit.
  flow.requestCloseAllMaps();
  flow.processDeferredCommit();
  require(workspace_closes == 2 && config_close_calls == 2 && quits == 0,
          "CloseAllMaps must invoke close_client_config_dialog on workspace exit");

  // ExitApplication on clean maps -> quits immediately without extra modals!
  settings.editorCloseAction = Services::EditorCloseAction::ExitApplication;
  flow.requestEditorWindowClose();
  require(flow.state() == CloseFlowCoordinator::State::ReadyToCommit,
          "ExitApplication on clean maps must commit immediately");
  flow.processDeferredCommit();
  require(quits == 1 && workspace_closes == 2,
          "ExitApplication must quit application");

  std::cout << "[PASS] EditorCloseAction ReturnToStartupMenu vs ExitApplication\n";
}

void testClientSwitchPreflightAndCompatPopupGuard() {
  TestSupport::IsolatedStorageEnv iso("tme_cf_switch_preflight");
  Services::ClientVersionRegistry registry(iso.storage_paths);
  MapTabManager tabs;
  AppStateManager state_mgr;
  state_mgr.transition(AppStateManager::State::Editor);
  FeedbackService feedback;

  tabs.openMap(makeTestMap("active_map"), Utils::toUtf8Path("active_map.otbm"));
  tabs.getSession(0)->setModified(true);

  int workspace_closes = 0;
  uint32_t last_target_client = 999u;

  CloseFlowCoordinator flow({
      .tab_manager = &tabs,
      .state_manager = &state_mgr,
      .version_registry = &registry,
      .feedback_sink = &feedback,
      .hooks =
          CloseFlowCoordinator::ActionHooks{
              .commit_workspace_close =
                  [&](uint32_t target) {
                    ++workspace_closes;
                    last_target_client = target;
                  },
          },
  });

  // 1) Invalid target client index fails preflight BEFORE touching open maps!
  flow.requestClientSwitch(4242u);
  require(flow.state() == CloseFlowCoordinator::State::Idle &&
              workspace_closes == 0,
          "Invalid target client must fail preflight cleanly");
  const auto err = feedback.frontModal();
  require(err != nullptr && err->kind == ModalKind::Alert &&
              err->title == "Cannot Switch Client" &&
              err->message.find("4242") != std::string::npos,
          "Preflight failure must post 'Cannot Switch Client' AlertRequest");
  require(feedback.resolveFrontAlert(err->id), "Alert dismiss failed");

  // 2) Generic switch (MapCompatibilityPopup intent mismatch -> nullopt) MUST
  // prompt dirty map before closing workspace!
  flow.requestClientSwitch(std::nullopt);
  require(flow.state() == CloseFlowCoordinator::State::PromptingMaps &&
              workspace_closes == 0,
          "MapCompatibilityPopup client switch must guard dirty open maps");
  const auto choice = feedback.frontModal();
  require(choice != nullptr && choice->kind == ModalKind::Choice,
          "MapCompatibilityPopup switch must post ChoiceRequest");
  require(feedback.resolveFrontChoice(1u, choice->id), "Discard failed");
  flow.processDeferredCommit();
  require(workspace_closes == 1 && last_target_client == 0u,
          "Confirmed MapCompatibilityPopup switch must commit workspace close");

  std::cout << "[PASS] Client switch preflight & MapCompatibilityPopup dirty guard\n";
}

void testWindowTitleSyncFormatting() {
  MapTabManager tabs;
  require(PlatformManager::formatWindowTitle(AppStateManager::State::Startup,
                                             nullptr) == "Tibia Map Editor",
          "Startup title must be 'Tibia Map Editor'");

  tabs.openMap(makeTestMap("world"), Utils::toUtf8Path("mapa;coracao.otbm"));
  auto *session = tabs.getActiveSession();
  require(PlatformManager::formatWindowTitle(AppStateManager::State::Editor,
                                             session) ==
              "mapa;coracao - Tibia Map Editor",
          "Clean Editor title must include map stem");
  session->setModified(true);
  require(PlatformManager::formatWindowTitle(AppStateManager::State::Editor,
                                             session) ==
              "mapa;coracao* - Tibia Map Editor",
          "Dirty Editor title must include trailing '*'");

  std::cout << "[PASS] PlatformManager window title formatting\n";
}

void testClientSwitchDefersConfigCloseAndClearLoadedContext() {
  TestSupport::IsolatedStorageEnv iso("tme_client_switch_defer");
  auto &tmp = iso.tmp;
  {
    std::ofstream dat(tmp.path / "Tibia.dat", std::ios::binary);
    dat << "dat";
    std::ofstream spr(tmp.path / "Tibia.spr", std::ios::binary);
    spr << "spr";
  }

  Services::ClientVersionRegistry registry(iso.storage_paths);
  Domain::ClientVersion cv(1u, 1098u, "Valid 10.98", 57u);
  cv.setDataSource(Domain::ItemDataSource::DAT);
  cv.setClientPath(tmp.path);
  cv.setMetadataFile("Tibia.dat");
  cv.setSpritesFile("Tibia.spr");
  require(registry.addClient(cv), "Failed to add valid test client profile");

  Presentation::ClientConfigurationController cc_ctrl;
  cc_ctrl.init(&registry, nullptr, nullptr);
  cc_ctrl.open(1u, &cv);
  require(cc_ctrl.status().active_loaded_index == 1u,
          "Opened ClientConfigurationController must track active_loaded_index");

  MapTabManager tabs;
  AppStateManager state_mgr;
  state_mgr.transition(AppStateManager::State::Editor);
  FeedbackService feedback;
  tabs.openMap(makeTestMap("dirty_map"), Utils::toUtf8Path("dirty_map.otbm"));
  tabs.getSession(0)->setModified(true);

  int config_close_calls = 0;
  int workspace_closes = 0;
  uint32_t committed_target = 0u;

  CloseFlowCoordinator flow({
      .tab_manager = &tabs,
      .state_manager = &state_mgr,
      .version_registry = &registry,
      .feedback_sink = &feedback,
      .hooks =
          CloseFlowCoordinator::ActionHooks{
              .close_client_config_dialog =
                  [&]() {
                    ++config_close_calls;
                    cc_ctrl.close();
                  },
              .commit_workspace_close =
                  [&](uint32_t target) {
                    ++workspace_closes;
                    committed_target = target;
                  },
          },
  });

  // 1) Cancelling dirty map during requestClientSwitch MUST keep
  // ClientConfigurationDialog open and NOT invoke close_client_config_dialog().
  flow.requestClientSwitch(1u);
  require(flow.state() == CloseFlowCoordinator::State::PromptingMaps &&
              config_close_calls == 0 && cc_ctrl.status().is_open,
          "requestClientSwitch must defer close_client_config_dialog until commit");
  const auto map_modal = feedback.frontModal();
  require(map_modal != nullptr && feedback.resolveFrontChoice(2u, map_modal->id),
          "Cancelling dirty map during client switch failed");
  flow.processDeferredCommit();
  require(flow.state() == CloseFlowCoordinator::State::Idle &&
              config_close_calls == 0 && workspace_closes == 0 &&
              cc_ctrl.status().is_open,
          "Cancelling dirty map during requestClientSwitch must keep ClientConfigurationDialog open");

  // 2) Confirming client switch (Discard dirty map) commits once and closes
  // ClientConfigurationDialog strictly during processDeferredCommit().
  flow.requestClientSwitch(1u);
  const auto map_modal2 = feedback.frontModal();
  require(map_modal2 != nullptr && config_close_calls == 0 &&
              feedback.resolveFrontChoice(1u, map_modal2->id),
          "Discard dirty map during client switch failed");
  require(flow.state() == CloseFlowCoordinator::State::ReadyToCommit &&
              config_close_calls == 0 && workspace_closes == 0,
          "Client config close and workspace close must wait for processDeferredCommit");
  flow.processDeferredCommit();
  require(config_close_calls == 1 && workspace_closes == 1 &&
              committed_target == 1u && !cc_ctrl.status().is_open,
          "Committed client switch must close ClientConfigurationDialog and commit target");

  // 3) clearLoadedClientContext resets active_loaded_index & reload_required.
  cc_ctrl.open(1u, &cv);
  cc_ctrl.clearLoadedClientContext();
  require(cc_ctrl.status().active_loaded_index == 0u &&
              !cc_ctrl.status().reload_required,
          "clearLoadedClientContext must reset active_loaded_index and reload_required");

  std::cout << "[PASS] Client switch defers ClientConfigurationDialog close & clearLoadedClientContext\n";
}

void testCloseTabPreservesSiblingDirtyEntityPropertiesAndSaveTokenCancelUnblocks() {
  // 1) Intent::CloseTab on tab B must preserve dirty EntityProperties open on tab A.
  {
    MapTabManager tabs;
    SessionLifecycleManager lifecycle;
    AppStateManager state_mgr;
    state_mgr.transition(AppStateManager::State::Editor);
    FeedbackService feedback;

    auto map_a = makeTestMap("tab_a");
    const Domain::Position pos_a{5, 5, 7};
    auto *tile_a = map_a->getOrCreateTile(pos_a);
    tile_a->addItem(std::make_unique<Domain::Item>(2376));
    const uint64_t item_a_id = tile_a->getItem(0)->getInstanceId();
    tabs.openMap(std::move(map_a), Utils::toUtf8Path("tab_a.otbm"));
    tabs.openMap(makeTestMap("tab_b"), Utils::toUtf8Path("tab_b.otbm"));

    auto *sess_a = tabs.getSession(0);
    auto *sess_b = tabs.getSession(1);
    const auto sid_a = sess_a->getID();
    const auto sid_b = sess_b->getID();

    UI::EntityPropertiesWindow ep_window;
    Presentation::EntityPropertiesController ep_ctrl;
    ep_ctrl.setFeedbackSink(&feedback);
    const Services::Properties::PropertyTarget target_a{
        Services::Properties::PropertyTargetKind::Item, pos_a, item_a_id};
    require(ep_ctrl.openForTarget(
                target_a,
                Presentation::EntityPropertiesController::OpenContext{
                    .window = &ep_window,
                    .map = sess_a->getMap(),
                    .uniqueness_index = &sess_a->getUniquenessIndex(),
                    .session_id = sid_a,
                    .map_mutation_epoch = sess_a->getMapMutationEpoch(),
                    .show_notifications = false,
                    .document = sess_a,
                    .history = sess_a,
                    .feedback = &feedback,
                }),
            "Failed to open EntityProperties on tab A");
    ep_ctrl.getItemEditMutable().action_id = 4242;
    require(ep_ctrl.isOpen() && ep_ctrl.hasUnsavedChanges(),
            "Tab A EntityProperties must be open and dirty");

    CloseFlowCoordinator flow({
        .tab_manager = &tabs,
        .session_lifecycle = &lifecycle,
        .state_manager = &state_mgr,
        .feedback_sink = &feedback,
    });

    flow.requestCloseTab(sid_b);
    require(flow.state() == CloseFlowCoordinator::State::ReadyToCommit,
            "Closing clean tab B must proceed directly to ReadyToCommit");
    flow.processDeferredCommit();
    require(lifecycle.extractDeferredSessions(tabs),
            "Tab B close must queue deferred extraction");
    Rendering::RenderingManager dummy_rm;
    lifecycle.destroyPendingSessions(dummy_rm);
    require(tabs.getTabCount() == 1 && tabs.getSession(0)->getID() == sid_a &&
                ep_ctrl.isOpen() && ep_ctrl.hasUnsavedChanges(),
            "Closing sibling tab B must NOT close or discard dirty EntityProperties on tab A");
  }

  // 2) MapSaveCoordinator::cancelPendingDialogs() during pending Save-As dialog
  //    invokes SaveCompletionGuard(false) so CloseFlowCoordinator resets to Idle.
  {
    TestSupport::IsolatedStorageEnv iso("tme_cf_save_guard_cancel");
    Services::ClientVersionRegistry versions(iso.storage_paths);
    MapTabManager tabs;
    Brushes::BrushRegistry brushes;
    Services::TilesetService tilesets(brushes);
    OperationCoordinator op_coord;
    MapLoadingService loader(versions, brushes, tilesets);
    MapSaveCoordinator save_coord(tabs, loader, op_coord);
    FeedbackService feedback;
    TestSupport::MockFileDialogService mock_dialogs(
        TestSupport::MockFileDialogService::DispatchMode::ManualResolve);
    save_coord.setFileDialogService(&mock_dialogs);
    save_coord.setFeedbackSink(&feedback);

    // Open an untitled modified tab (Save prompts async Save As dialog)
    tabs.openMap(makeTestMap("untitled_cancel"), {});
    tabs.getSession(0)->setModified(true);
    const auto sid = tabs.getSession(0)->getID();

    SessionLifecycleManager lifecycle;
    AppStateManager state_mgr;
    state_mgr.transition(AppStateManager::State::Editor);
    CloseFlowCoordinator flow({
        .tab_manager = &tabs,
        .session_lifecycle = &lifecycle,
        .state_manager = &state_mgr,
        .feedback_sink = &feedback,
        .hooks =
            CloseFlowCoordinator::ActionHooks{
                .save_session_async =
                    [&](EditorSession::SessionID target_sid,
                        std::function<void(bool)> on_done) {
                      save_coord.saveSessionAsync(target_sid, std::move(on_done));
                    },
            },
    });
    save_coord.setIsCloseFlowActiveCallback([&]() { return flow.isActive(); });

    flow.requestCloseTab(sid);
    const auto modal = feedback.frontModal();
    require(modal != nullptr && feedback.resolveFrontChoice(0u, modal->id),
            "Selecting [Save] on untitled dirty tab failed");
    require(flow.state() == CloseFlowCoordinator::State::SavingMap &&
                mock_dialogs.pending_saves.size() == 1u,
            "CloseFlow must wait in SavingMap while async Save As dialog is open");

    // Invalidate file_dialog_owner_ token -> resolve stale callback -> guard fires false -> Idle!
    save_coord.cancelPendingDialogs();
    mock_dialogs.resolveNextSave(Core::FileDialogResult{
        Core::FileDialogOutcome::Selected, {iso.tmp.path / "never.otbm"}, {}});
    require(flow.state() == CloseFlowCoordinator::State::Idle &&
                !flow.isTabMutationFrozen() && tabs.getTabCount() == 1,
            "Cancelled MapSaveCoordinator token must fire SaveCompletionGuard(false) and return CloseFlow to Idle");
  }

  std::cout << "[PASS] CloseTab preserves sibling EntityProperties & MapSaveCoordinator cancel guard unblocks CloseFlow\n";
}

} // namespace

TME_TEST_MAIN(CloseFlowCoordinatorTests) {
  try {
    testSingleDirtyTabSaveDiscardCancel();
    testThreeDirtyTabsSequentialPriorityFrontAndFocus();
    testAbortOnSaveFailureLeavesZeroTabsClosed();
    testEditorCloseActionModes();
    testClientSwitchPreflightAndCompatPopupGuard();
    testWindowTitleSyncFormatting();
    testClientSwitchDefersConfigCloseAndClearLoadedContext();
    testCloseTabPreservesSiblingDirtyEntityPropertiesAndSaveTokenCancelUnblocks();
    std::cout << "ALL CloseFlowCoordinatorTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "CloseFlowCoordinatorTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
