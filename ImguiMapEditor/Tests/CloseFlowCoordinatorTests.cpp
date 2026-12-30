#include "Application/AppStateManager.h"
#include "Application/ClientVersionManager.h"
#include "Application/Coordination/CloseFlowCoordinator.h"
#include "Application/Coordination/OperationCoordinator.h"
#include "Application/MapLoadingService.h"
#include "Application/MapSaveCoordinator.h"
#include "Application/MapTabManager.h"
#include "Application/PlatformManager.h"
#include "Application/ReplaceModalCoordinator.h"
#include "Application/SessionLifecycleManager.h"
#include "Brushes/BrushRegistry.h"
#include "Core/Feedback/IDirtyDraftGuard.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/ClientConfigurationController.h"
#include "Presentation/Dialogs/EntityPropertiesController.h"
#include "Services/AppSettings.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/TilesetService.h"
#include "Tests/FeedbackTestSupport.h"
#include "Tests/MockFileDialogService.h"
#include "Tests/TestTempDir.h"
#include "UI/Dialogs/Properties/EntityPropertiesWindow.h"
#include "UI/Dialogs/Replace/RuleNameDialog.h"
#include "Utils/PathUtf8.h"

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

class MockDirtyDraftGuard final : public IDirtyDraftGuard {
public:
  DraftGuardScope scope = DraftGuardScope::AppWide;
  bool dirty = false;
  bool save_succeeds = true;
  std::optional<uint64_t> bound_session_id;
  std::string name = "Mock Draft";
  std::string detail = "1 unsaved change";
  std::string save_lbl = "Save";
  int save_calls = 0;
  int discard_calls = 0;

  DraftGuardScope guardScope() const noexcept override { return scope; }

  std::optional<DirtyDraftInfo>
  inspectDirtyDraft(std::optional<uint64_t> session_id_filter) const override {
    if (!dirty) {
      return std::nullopt;
    }
    if (scope == DraftGuardScope::SessionScoped && session_id_filter.has_value() &&
        bound_session_id.has_value() && *session_id_filter != *bound_session_id) {
      return std::nullopt;
    }
    return DirtyDraftInfo{
        .display_name = name,
        .detail_line = detail,
        .save_label = save_lbl,
    };
  }

  void saveDirtyDraft(std::optional<uint64_t> /*session_id_filter*/,
                      std::function<void(bool saved)> on_done) override {
    ++save_calls;
    if (save_succeeds) {
      dirty = false;
    }
    if (on_done) {
      on_done(save_succeeds);
    }
  }

  void discardDirtyDraft(std::optional<uint64_t> /*session_id_filter*/) override {
    ++discard_calls;
    dirty = false;
  }
};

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

  MockDirtyDraftGuard app_guard;
  app_guard.scope = DraftGuardScope::AppWide;
  app_guard.dirty = true;
  app_guard.name = "Client Configuration";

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
  flow.registerDirtyDraftGuard(&app_guard);

  // Default: ReturnToStartupMenu -> closes workspace (does not quit, does not
  // prompt AppWide guard since app stays running in Startup!) and invokes
  // close_client_config_dialog on workspace exit.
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

  // ExitApplication -> checks AppWide dirty draft guard, then quits!
  settings.editorCloseAction = Services::EditorCloseAction::ExitApplication;
  flow.requestEditorWindowClose();
  require(flow.state() == CloseFlowCoordinator::State::CheckingDrafts &&
              flow.isTabMutationFrozen(),
          "ExitApplication must prompt AppWide dirty draft guard with frozen tab mutations");
  const auto draft_modal = feedback.frontModal();
  require(draft_modal != nullptr &&
              draft_modal->message.find("Client Configuration") !=
                  std::string::npos,
          "Dirty AppWide draft modal must display guard name");
  require(feedback.resolveFrontChoice(0u, draft_modal->id),
          "Save AppWide draft failed");
  flow.processDeferredCommit();
  require(quits == 1 && workspace_closes == 2 && app_guard.save_calls == 1,
          "ExitApplication must save AppWide draft and quit application");

  std::cout << "[PASS] EditorCloseAction ReturnToStartupMenu vs ExitApplication\n";
}

void testStartupExitWithRealClientConfigDirtyDraftGuard() {
  TestSupport::IsolatedStorageEnv iso("tme_cf_startup_cc");
  Services::ClientVersionRegistry registry(iso.storage_paths);

  Presentation::ClientConfigurationController cc_ctrl;
  cc_ctrl.init(&registry, nullptr, nullptr);
  cc_ctrl.open();
  (void)cc_ctrl.addClient(); // marks draft store dirty!
  require(cc_ctrl.inspectDirtyDraft(std::nullopt).has_value(),
          "Open ClientConfigurationController with added draft must be dirty");

  AppStateManager state_mgr; // Starts in Startup state
  FeedbackService feedback;
  int quits = 0;

  CloseFlowCoordinator flow({
      .state_manager = &state_mgr,
      .feedback_sink = &feedback,
      .hooks =
          CloseFlowCoordinator::ActionHooks{
              .quit_application = [&]() { ++quits; },
          },
  });
  flow.registerDirtyDraftGuard(&cc_ctrl);

  // Startup X / Exit -> prompts for dirty Client Configuration draft!
  flow.requestWindowClose();
  require(flow.state() == CloseFlowCoordinator::State::CheckingDrafts,
          "Startup close with dirty ClientConfiguration must enter CheckingDrafts");
  const auto m1 = feedback.frontModal();
  require(m1 != nullptr && m1->kind == ModalKind::Choice &&
              m1->message.find("Client Configuration") != std::string::npos,
          "Startup close must prompt Client Configuration dirty guard");

  // Cancel keeps app alive
  require(feedback.resolveFrontChoice(2u, m1->id), "Cancel draft failed");
  flow.processDeferredCommit();
  require(quits == 0 && cc_ctrl.status().is_open,
          "Cancelling Startup exit must keep app & ClientConfig open");

  // Retry and Discard -> discards draft, closes dialog, quits app!
  flow.requestExit();
  const auto m2 = feedback.frontModal();
  require(m2 != nullptr && feedback.resolveFrontChoice(1u, m2->id),
          "Discard draft failed");
  flow.processDeferredCommit();
  require(quits == 1 && !cc_ctrl.status().is_open && !cc_ctrl.status().has_dirty,
          "Discarding Startup ClientConfig draft must close dialog and quit");

  std::cout << "[PASS] Startup exit with real ClientConfigurationController IDirtyDraftGuard\n";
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

void testUnregisterDraftGuardWhilePromptQueuedOrOpen() {
  AppStateManager state_mgr;
  state_mgr.transition(AppStateManager::State::Editor);
  FeedbackService feedback;
  int quits = 0;

  CloseFlowCoordinator flow({
      .state_manager = &state_mgr,
      .feedback_sink = &feedback,
      .hooks =
          CloseFlowCoordinator::ActionHooks{
              .quit_application = [&]() { ++quits; },
          },
  });

  // 1) Unregister & destroy currently-open guard + queued guard before clicking Discard.
  {
    auto g_open = std::make_unique<MockDirtyDraftGuard>();
    g_open->scope = DraftGuardScope::AppWide;
    g_open->dirty = true;
    g_open->name = "Open Draft";

    auto g_queued = std::make_unique<MockDirtyDraftGuard>();
    g_queued->scope = DraftGuardScope::AppWide;
    g_queued->dirty = true;
    g_queued->name = "Queued Draft";

    auto g_last = std::make_unique<MockDirtyDraftGuard>();
    g_last->scope = DraftGuardScope::AppWide;
    g_last->dirty = true;
    g_last->name = "Last Draft";

    flow.registerDirtyDraftGuard(g_open.get());
    flow.registerDirtyDraftGuard(g_queued.get());
    flow.registerDirtyDraftGuard(g_last.get());

    flow.requestExit();
    const auto m_open = feedback.frontModal();
    require(m_open != nullptr &&
                m_open->message.find("Open Draft") != std::string::npos,
            "First draft prompt must be Open Draft");

    // Unregister and free both the active and queued guards while the modal is open!
    flow.unregisterDirtyDraftGuard(g_queued.get());
    g_queued.reset();
    flow.unregisterDirtyDraftGuard(g_open.get());
    g_open.reset();

    // Selecting Discard on the stale modal must skip safely and advance to Last Draft.
    require(feedback.resolveFrontChoice(1u, m_open->id),
            "Discard on unregistered guard modal failed");
    const auto m_last = feedback.frontModal();
    require(m_last != nullptr &&
                m_last->message.find("Last Draft") != std::string::npos,
            "Flow must skip destroyed queued guard and advance directly to Last Draft");
    require(feedback.resolveFrontChoice(0u, m_last->id),
            "Save on Last Draft failed");
    flow.processDeferredCommit();
    require(quits == 1 && g_last->save_calls == 1,
            "Flow must commit cleanly after skipping unregistered guards");

    flow.unregisterDirtyDraftGuard(g_last.get());
  }

  // 2) Unregister & destroy currently-open guard before clicking Save.
  {
    auto g_open = std::make_unique<MockDirtyDraftGuard>();
    g_open->scope = DraftGuardScope::AppWide;
    g_open->dirty = true;
    g_open->name = "Ephemeral Save Draft";

    auto g_next = std::make_unique<MockDirtyDraftGuard>();
    g_next->scope = DraftGuardScope::AppWide;
    g_next->dirty = true;
    g_next->name = "Surviving Draft";

    flow.registerDirtyDraftGuard(g_open.get());
    flow.registerDirtyDraftGuard(g_next.get());

    flow.requestExit();
    const auto m_open = feedback.frontModal();
    require(m_open != nullptr &&
                m_open->message.find("Ephemeral Save Draft") != std::string::npos,
            "Prompt must open for Ephemeral Save Draft");

    flow.unregisterDirtyDraftGuard(g_open.get());
    g_open.reset();

    // Selecting Save on the unregistered guard must not dereference it and must advance.
    require(feedback.resolveFrontChoice(0u, m_open->id),
            "Save on unregistered guard modal failed");
    const auto m_next = feedback.frontModal();
    require(m_next != nullptr &&
                m_next->message.find("Surviving Draft") != std::string::npos,
            "Save on unregistered guard must advance to Surviving Draft");
    require(feedback.resolveFrontChoice(1u, m_next->id),
            "Discard on Surviving Draft failed");
    flow.processDeferredCommit();
    require(quits == 2 && g_next->discard_calls == 1,
            "Flow must commit cleanly after Save callback skipped unregistered guard");

    flow.unregisterDirtyDraftGuard(g_next.get());
  }

  std::cout << "[PASS] Unregistering draft guard while prompt queued/open is UAF-safe\n";
}

void testClientSwitchDefersConfigCloseAndGuardsDirtyConfig() {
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
  cc_ctrl.open(1u, nullptr);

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
  flow.registerDirtyDraftGuard(&cc_ctrl);

  // 1) Clean ClientConfigurationDialog + dirty map: cancelling dirty map MUST keep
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

  // 2) Dirty ClientConfigurationDialog + dirty map: client switch must guard the
  // unsaved Client Configuration draft before prompting maps or closing the dialog.
  (void)cc_ctrl.addClient();
  require(cc_ctrl.inspectDirtyDraft(std::nullopt).has_value(),
          "ClientConfigurationController draft must be dirty after addClient");
  flow.requestClientSwitch(1u);
  require(flow.state() == CloseFlowCoordinator::State::CheckingDrafts &&
              config_close_calls == 0 && cc_ctrl.status().is_open,
          "Client switch must guard dirty ClientConfigurationDialog draft");
  const auto draft_modal = feedback.frontModal();
  require(draft_modal != nullptr &&
              draft_modal->message.find("Client Configuration") !=
                  std::string::npos,
          "Client switch must prompt Client Configuration dirty draft");
  require(feedback.resolveFrontChoice(2u, draft_modal->id),
          "Cancel dirty Client Configuration prompt failed");
  flow.processDeferredCommit();
  require(config_close_calls == 0 && workspace_closes == 0 &&
              cc_ctrl.status().is_open && cc_ctrl.status().has_dirty,
          "Cancelling dirty draft during client switch must keep dialog open and dirty");

  // 3) Confirming client switch (Discard draft + Discard dirty map) commits once and
  // closes ClientConfigurationDialog strictly during processDeferredCommit().
  flow.requestClientSwitch(1u);
  const auto draft_modal2 = feedback.frontModal();
  require(draft_modal2 != nullptr &&
              feedback.resolveFrontChoice(1u, draft_modal2->id),
          "Discard dirty Client Configuration failed");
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

  std::cout << "[PASS] Client switch defers ClientConfigurationDialog close & guards dirty config\n";
}

void testCheckingDraftsFreezeAndGuardCancelNoDeadlock() {
  MapTabManager tabs;
  AppStateManager state_mgr;
  state_mgr.transition(AppStateManager::State::Editor);
  FeedbackService feedback;

  auto map = makeTestMap("deadlock_check");
  const Domain::Position pos_a{5, 5, 7};
  const Domain::Position pos_b{6, 6, 7};
  auto *tile_a = map->getOrCreateTile(pos_a);
  auto item_a = std::make_unique<Domain::Item>(2376);
  item_a->setUniqueId(1000u);
  tile_a->addItem(std::move(item_a));
  auto *tile_b = map->getOrCreateTile(pos_b);
  tile_b->addItem(std::make_unique<Domain::Item>(2376));
  const uint64_t item_b_id = tile_b->getItem(0)->getInstanceId();

  tabs.openMap(std::move(map), Utils::toUtf8Path("deadlock_check.otbm"));
  auto *sess = tabs.getSession(0);
  sess->getUniquenessIndex().rebuild(*sess->getMap());
  const auto sid = sess->getID();

  int quits = 0;
  CloseFlowCoordinator flow({
      .tab_manager = &tabs,
      .state_manager = &state_mgr,
      .feedback_sink = &feedback,
      .hooks =
          CloseFlowCoordinator::ActionHooks{
              .quit_application = [&]() { ++quits; },
          },
  });

  // 1) ReplaceModalCoordinator::reset() must invoke pending on_done(false)
  // so CloseFlowCoordinator never deadlocks in State::CheckingDrafts.
  UI::Dialogs::RuleNameDialog rule_name_dlg;
  ReplaceModalCoordinator replace_modals;
  replace_modals.bind({.rule_name_dialog = &rule_name_dlg,
                       .feedback_sink = &feedback});

  class AsyncReplaceSaveGuard final : public IDirtyDraftGuard {
  public:
    ReplaceModalCoordinator *modals = nullptr;
    uint64_t sid = 0u;
    bool dirty = true;

    DraftGuardScope guardScope() const noexcept override {
      return DraftGuardScope::SessionScoped;
    }
    std::optional<DirtyDraftInfo>
    inspectDirtyDraft(std::optional<uint64_t>) const override {
      if (!dirty) return std::nullopt;
      return DirtyDraftInfo{.display_name = "Replace Rules",
                            .detail_line = "Unnamed dirty rules",
                            .save_label = "Save"};
    }
    void saveDirtyDraft(std::optional<uint64_t> /*session_id_filter*/,
                        std::function<void(bool saved)> on_done) override {
      modals->openSaveAsForCallback(sid, std::move(on_done));
    }
    void discardDirtyDraft(std::optional<uint64_t> /*session_id_filter*/) override {
      dirty = false;
    }
  };

  AsyncReplaceSaveGuard rep_guard;
  rep_guard.modals = &replace_modals;
  rep_guard.sid = sid;
  flow.registerDirtyDraftGuard(&rep_guard);

  flow.requestExit();
  require(flow.state() == CloseFlowCoordinator::State::CheckingDrafts &&
              flow.isTabMutationFrozen(),
          "CheckingDrafts must freeze tab mutations");
  const auto rep_choice = feedback.frontModal();
  require(rep_choice != nullptr &&
              feedback.resolveFrontChoice(0u, rep_choice->id),
          "Selecting Save on Replace draft guard failed");
  require(flow.state() == CloseFlowCoordinator::State::CheckingDrafts &&
              flow.isTabMutationFrozen(),
          "Coordinator must stay in CheckingDrafts with frozen tabs while Save As is pending");

  // External reset() during pending Save As MUST invoke on_done(false) -> Idle!
  replace_modals.reset();
  require(flow.state() == CloseFlowCoordinator::State::Idle &&
              !flow.isTabMutationFrozen(),
          "ReplaceModalCoordinator::reset() must resolve pending callback(false) and unblock CloseFlowCoordinator");
  flow.unregisterDirtyDraftGuard(&rep_guard);

  // 2) EntityPropertiesController::cancel() while ValidationWarningQueue modal
  // is pending must invoke pending_draft_save_cb_(false) -> no deadlock!
  UI::EntityPropertiesWindow ep_window;
  Presentation::EntityPropertiesController ep_ctrl;
  ep_ctrl.setFeedbackSink(&feedback);
  const Services::Properties::PropertyTarget target_b{
      Services::Properties::PropertyTargetKind::Item, pos_b, item_b_id};
  require(ep_ctrl.openForTarget(
              target_b,
              Presentation::EntityPropertiesController::OpenContext{
                  .window = &ep_window,
                  .map = sess->getMap(),
                  .uniqueness_index = &sess->getUniquenessIndex(),
                  .session_id = sid,
                  .map_mutation_epoch = sess->getMapMutationEpoch(),
                  .show_notifications = false,
                  .document = sess,
                  .history = sess,
                  .feedback = &feedback,
              }),
          "Failed to open EntityPropertiesController on item B");
  ep_ctrl.getItemEditMutable().unique_id = 1000; // duplicates item A -> warning modal

  flow.registerDirtyDraftGuard(&ep_ctrl);
  flow.requestExit();
  require(flow.state() == CloseFlowCoordinator::State::CheckingDrafts &&
              flow.isTabMutationFrozen(),
          "EntityProperties dirty guard must enter CheckingDrafts with frozen tabs");
  const auto ep_choice = feedback.frontModal();
  require(ep_choice != nullptr &&
              feedback.resolveFrontChoice(0u, ep_choice->id),
          "Selecting Apply on EntityProperties draft guard failed");
  require(ep_ctrl.hasPendingWarning() &&
              flow.state() == CloseFlowCoordinator::State::CheckingDrafts,
          "Duplicate Unique ID warning must hold coordinator in CheckingDrafts");

  // External cancel() MUST fire pending_draft_save_cb_(false) -> Idle!
  ep_ctrl.cancel(&ep_window, nullptr);
  require(flow.state() == CloseFlowCoordinator::State::Idle &&
              !flow.isTabMutationFrozen(),
          "EntityPropertiesController::cancel() must resolve pending callback(false) and unblock CloseFlowCoordinator");
  feedback.cancelAllPendingModals();
  flow.unregisterDirtyDraftGuard(&ep_ctrl);

  // Subsequent Exit request succeeds immediately (proving zero deadlock).
  flow.requestExit();
  flow.processDeferredCommit();
  require(quits == 1, "Subsequent requestExit() must succeed after abort");

  std::cout << "[PASS] CheckingDrafts freezes tabs & guard reset/cancel never deadlocks\n";
}

void testClientConfigSaveDirtyDraftValidationAlertAndClearLoadedContext() {
  TestSupport::IsolatedStorageEnv iso("tme_cf_cc_save_alert");
  Services::ClientVersionRegistry registry(iso.storage_paths);
  FeedbackService feedback;
  Domain::ClientVersion loaded_cv(1u, 1098u, "Loaded 10.98", 57u);

  Presentation::ClientConfigurationController cc_ctrl;
  cc_ctrl.init(&registry, nullptr, nullptr);
  cc_ctrl.setFeedbackSink(&feedback);
  cc_ctrl.open(1u, &loaded_cv);
  require(cc_ctrl.status().active_loaded_index == 1u,
          "Opened ClientConfigurationController must track active_loaded_index");

  // clearLoadedClientContext clears active loaded index & reload_required cleanly.
  cc_ctrl.clearLoadedClientContext();
  require(cc_ctrl.status().active_loaded_index == 0u &&
              !cc_ctrl.status().reload_required,
          "clearLoadedClientContext must reset active_loaded_index and reload_required");

  // Add an invalid draft (empty name) -> saveDirtyDraft must fail AND post Error alert!
  const uint32_t bad_idx = cc_ctrl.addClient();
  cc_ctrl.selectClient(bad_idx);
  cc_ctrl.setTextField(Services::ClientConfig::ClientConfigTextField::Name, "");

  bool callback_invoked = false;
  bool callback_saved = true;
  cc_ctrl.saveDirtyDraft(std::nullopt, [&](bool saved) {
    callback_invoked = true;
    callback_saved = saved;
  });
  require(callback_invoked && !callback_saved,
          "Invalid ClientConfiguration draft must invoke saveDirtyDraft callback(false)");
  const auto alert = feedback.frontModal();
  require(alert != nullptr && alert->kind == ModalKind::Alert &&
              alert->severity == Severity::Error && !alert->message.empty(),
          "Failed ClientConfigurationController::saveDirtyDraft must surface validation AlertRequest");

  std::cout << "[PASS] ClientConfigurationController saveDirtyDraft validation alert & clearLoadedClientContext\n";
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
    require(ep_ctrl.isOpen() && ep_ctrl.inspectDirtyDraft(sid_a).has_value(),
            "Tab A EntityProperties must be open and dirty");

    CloseFlowCoordinator flow({
        .tab_manager = &tabs,
        .session_lifecycle = &lifecycle,
        .state_manager = &state_mgr,
        .feedback_sink = &feedback,
    });
    flow.registerDirtyDraftGuard(&ep_ctrl);

    flow.requestCloseTab(sid_b);
    require(flow.state() == CloseFlowCoordinator::State::ReadyToCommit,
            "Closing clean tab B must proceed directly to ReadyToCommit");
    flow.processDeferredCommit();
    require(lifecycle.extractDeferredSessions(tabs),
            "Tab B close must queue deferred extraction");
    Rendering::RenderingManager dummy_rm;
    lifecycle.destroyPendingSessions(dummy_rm);
    require(tabs.getTabCount() == 1 && tabs.getSession(0)->getID() == sid_a &&
                ep_ctrl.isOpen() && ep_ctrl.inspectDirtyDraft(sid_a).has_value(),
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
    save_coord.setStoragePaths(iso.storage_paths);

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

int main() {
  try {
    testSingleDirtyTabSaveDiscardCancel();
    testThreeDirtyTabsSequentialPriorityFrontAndFocus();
    testAbortOnSaveFailureLeavesZeroTabsClosed();
    testEditorCloseActionModes();
    testStartupExitWithRealClientConfigDirtyDraftGuard();
    testClientSwitchPreflightAndCompatPopupGuard();
    testWindowTitleSyncFormatting();
    testUnregisterDraftGuardWhilePromptQueuedOrOpen();
    testClientSwitchDefersConfigCloseAndGuardsDirtyConfig();
    testCheckingDraftsFreezeAndGuardCancelNoDeadlock();
    testClientConfigSaveDirtyDraftValidationAlertAndClearLoadedContext();
    testCloseTabPreservesSiblingDirtyEntityPropertiesAndSaveTokenCancelUnblocks();
    std::cout << "ALL CloseFlowCoordinatorTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "CloseFlowCoordinatorTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
