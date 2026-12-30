#include "Application/AppStateManager.h"
#include "Application/Coordination/CloseFlowCoordinator.h"
#include "Application/MapTabManager.h"
#include "Application/ReplaceMediator.h"
#include "Application/SessionLifecycleManager.h"
#include "Controllers/ReplaceController.h"
#include "Core/Feedback/IDirtyDraftGuard.h"
#include "Core/Feedback/IFeedbackSink.h"
#include "Core/KeyCodes.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/BrowseTileController.h"
#include "Presentation/Dialogs/EntityPropertiesController.h"
#include "Presentation/Dialogs/MapPropertiesController.h"
#include "Services/AppSettings.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/HotkeyRegistry.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/Replace/RuleModel.h"
#include "Services/ViewSettings.h"
#include "Tests/PropertiesUiTestFixture.h"
#include "Tests/TestImGuiHarness.h"
#include "Tests/TestTempDir.h"
#include "UI/Dialogs/Properties/EntityPropertiesWindow.h"
#include "UI/Dialogs/Properties/MapPropertiesDialog.h"
#include "UI/Dialogs/Replace/ReplaceDialog.h"
#include "UI/Dialogs/Replace/RuleNameDialog.h"
#include "UI/Widgets/HotkeyEditorModal.h"
#include "UI/Windows/BrowseTile/BrowseTileWindow.h"
#include "Utils/PathUtf8.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <imgui.h>
#include <imgui_internal.h>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::AppLogic;
using namespace MapEditor::Core;
using namespace MapEditor::Core::UserFeedback;
using namespace MapEditor::Domain;
using namespace MapEditor::Presentation;
using namespace MapEditor::Services;
using namespace MapEditor::Services::Properties;
using namespace MapEditor::Services::UserFeedback;
using namespace MapEditor::UI;
using PropertiesUiTestSupport::activateItem;
using PropertiesUiTestSupport::findWindowByLeaf;
using PropertiesUiTestSupport::findWindowContaining;
using PropertiesUiTestSupport::MockDocumentSession;
using PropertiesUiTestSupport::pressKey;
using PropertiesUiTestSupport::PropertiesTestFixture;
using PropertiesUiTestSupport::require;
using PropertiesUiTestSupport::setInputTextValue;
using TestHarness::runImGuiFrame;
using TestHarness::ScopedHeadlessImGui;

std::unique_ptr<ChunkedMap> makeTestMap(const std::string &name) {
  auto map = std::make_unique<ChunkedMap>();
  map->createNew(64, 64, 1098, toRawOtbmVersion(OtbmVersion::V3), 3, 57);
  map->setName(name);
  return map;
}

void requireApplyDiscardCancelChoice(const std::shared_ptr<const ModalSnapshot> &m,
                                     std::string_view context) {
  require(m != nullptr && m->kind == ModalKind::Choice &&
              m->options.size() == 3u && m->options[0].label == "Apply" &&
              m->options[1].label == "Discard" &&
              m->options[2].label == "Cancel",
          std::string(context) + " must prompt [Apply] [Discard] [Cancel]");
}

void testMapPropertiesDirtyGuardAndCloseFlow() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  MapTabManager tabs;
  AppStateManager state_mgr;
  state_mgr.transition(AppStateManager::State::Editor);
  FeedbackService feedback;

  tabs.openMap(makeTestMap("alpha"), MapEditor::Utils::toUtf8Path("alpha.otbm"));
  tabs.openMap(makeTestMap("beta"), MapEditor::Utils::toUtf8Path("beta.otbm"));
  auto *sess1 = tabs.getSession(0);
  auto *sess2 = tabs.getSession(1);
  const auto sid1 = sess1->getID();
  const auto sid2 = sess2->getID();

  MapPropertiesDialog dlg;
  MapPropertiesController ctrl;
  ctrl.setFeedbackSink(&feedback);

  uint64_t active_sid = sid1;
  auto step = [&]() {
    auto *active_doc = (active_sid == sid1) ? sess1 : sess2;
    runImGuiFrame([&]() {
      ctrl.processFrame({.dialog = &dlg, .document = active_doc,
                         .history = active_doc, .active_session_id = active_sid,
                         .show_notifications = false, .feedback = &feedback});
    });
  };

  require(ctrl.open({.dialog = &dlg, .map = sess1->getMap(), .session_id = sid1,
                     .document = sess1, .history = sess1,
                     .feedback = &feedback}) &&
              ctrl.guardScope() == DraftGuardScope::SessionScoped,
          "MapPropertiesController must open as SessionScoped");
  step();
  require(std::string_view(dlg.windowTitle()) ==
                  "Map Properties###MapPropertiesDialog" &&
              !ctrl.inspectDirtyDraft(sid1).has_value(),
          "Clean MapPropertiesDialog must not show '*' or report dirty draft");

  ImGuiWindow *right_w = findWindowByLeaf("##MapPropsRight");
  setInputTextValue(right_w, right_w->GetID("##desc"), "Modified world desc",
                    step);
  require(dlg.hasPendingChanges() &&
              std::string_view(dlg.windowTitle()) ==
                  "Map Properties*###MapPropertiesDialog",
          "Dirty MapPropertiesDialog must append '*' to title");
  const auto draft_info = ctrl.inspectDirtyDraft(sid1);
  require(draft_info.has_value() && draft_info->save_label == "Apply" &&
              !ctrl.inspectDirtyDraft(sid2).has_value(),
          "MapProperties inspectDirtyDraft must filter strictly by session_id");

  // Esc while dirty prompts [Apply] [Discard] [Cancel]; Cancel preserves edits
  ImGuiWindow *dlg_win = findWindowContaining("###MapPropertiesDialog");
  require(dlg_win != nullptr, "MapPropertiesDialog window must exist");
  ImGui::FocusWindow(dlg_win);
  pressKey(step, ImGuiKey_Escape);
  require(ctrl.isOpen() && dlg.isOpen(),
          "Esc while dirty must keep MapPropertiesDialog open");
  const auto esc_m = feedback.frontModal();
  requireApplyDiscardCancelChoice(esc_m, "MapProperties dirty Esc");
  require(feedback.resolveFrontChoice(2u, esc_m->id) && ctrl.isOpen() &&
              dlg.hasPendingChanges(),
          "Cancelling prompt must keep MapPropertiesDialog open with edits");

  // Titlebar X while dirty also prompts instead of silently discarding
  dlg_win = findWindowContaining("###MapPropertiesDialog");
  activateItem(dlg_win, dlg_win->GetID("#CLOSE"), step);
  require(ctrl.isOpen() && dlg.isOpen(),
          "Titlebar X while dirty must keep MapPropertiesDialog open");
  const auto x_m = feedback.frontModal();
  requireApplyDiscardCancelChoice(x_m, "MapProperties dirty X");
  require(feedback.escapeFrontModal(x_m->id) && ctrl.isOpen(),
          "Escaping X prompt must keep MapPropertiesDialog open");

  // Tab switch while dirty -> Apply commits to bound session 1 and closes
  active_sid = sid2;
  step();
  const auto tab_m = feedback.frontModal();
  requireApplyDiscardCancelChoice(tab_m, "MapProperties dirty tab switch");
  require(feedback.resolveFrontChoice(0u, tab_m->id) && !ctrl.isOpen() &&
              !dlg.isOpen() &&
              sess1->getMap()->getDescription() == "Modified world desc" &&
              sess2->getMap()->getDescription().empty(),
          "Apply on tab-switch must commit to bound session 1 only and close");

  // CloseFlowCoordinator integration (SessionScoped): ignore sid2, guard sid1
  active_sid = sid1;
  sess1->setModified(false);
  require(ctrl.open({.dialog = &dlg, .map = sess1->getMap(), .session_id = sid1,
                     .document = sess1, .history = sess1,
                     .feedback = &feedback}),
          "Re-open MapProperties for CloseFlowCoordinator");
  step();
  right_w = findWindowByLeaf("##MapPropsRight");
  setInputTextValue(right_w, right_w->GetID("##desc"), "CloseFlow desc", step);

  SessionLifecycleManager lifecycle;
  CloseFlowCoordinator flow({
      .tab_manager = &tabs,
      .session_lifecycle = &lifecycle,
      .state_manager = &state_mgr,
      .feedback_sink = &feedback,
  });
  flow.registerDirtyDraftGuard(&ctrl);

  flow.requestCloseTab(sid2);
  require(flow.state() == CloseFlowCoordinator::State::ReadyToCommit,
          "Closing unrelated tab must bypass session 1's MapProperties guard");
  flow.processDeferredCommit();
  require(lifecycle.extractDeferredSessions(tabs) && tabs.getTabCount() == 1 &&
              tabs.getSession(0)->getID() == sid1 && ctrl.isOpen(),
          "Closing unrelated tab must leave MapProperties open");

  flow.requestCloseTab(sid1);
  require(flow.state() == CloseFlowCoordinator::State::CheckingDrafts,
          "CloseFlow must enter CheckingDrafts for dirty MapProperties");
  const auto cf_m = feedback.frontModal();
  require(cf_m != nullptr && cf_m->options[0].label == "Apply" &&
              feedback.resolveFrontChoice(1u, cf_m->id),
          "CloseFlow Discard for MapProperties failed");
  flow.processDeferredCommit();
  require(!ctrl.isOpen() && !dlg.isOpen() &&
              sess1->getMap()->getDescription() == "Modified world desc" &&
              lifecycle.extractDeferredSessions(tabs) && tabs.getTabCount() == 0,
          "Discard in CloseFlow must discard draft and commit tab close");

  std::cout << "[PASS] MapProperties dirty guard & CloseFlow integration\n";
}

void testEntityPropertiesDirtyGuardAndCloseFlow() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  PropertiesTestFixture fx;
  MapTabManager tabs;
  tabs.setClientData(&fx.cd);
  AppStateManager state_mgr;
  state_mgr.transition(AppStateManager::State::Editor);
  FeedbackService feedback;

  auto map1 = makeTestMap("entity_one");
  const Position p_a{4, 4, 7}, p_b{6, 6, 7};
  Tile *t_a = map1->getOrCreateTile(p_a);
  t_a->setGround(fx.makeItem(100));
  t_a->addItem(fx.makeItem(2376));
  const uint64_t sword_a = t_a->getItem(0)->getInstanceId();
  Tile *t_b = map1->getOrCreateTile(p_b);
  t_b->setGround(fx.makeItem(100));
  t_b->addItem(fx.makeItem(2376));
  const uint64_t sword_b = t_b->getItem(0)->getInstanceId();

  tabs.openMap(std::move(map1), MapEditor::Utils::toUtf8Path("entity_one.otbm"));
  tabs.openMap(makeTestMap("entity_two"),
               MapEditor::Utils::toUtf8Path("entity_two.otbm"));
  auto *sess1 = tabs.getSession(0);
  auto *sess2 = tabs.getSession(1);
  const auto sid1 = sess1->getID();
  const auto sid2 = sess2->getID();

  EntityPropertiesWindow win;
  EntityPropertiesController ctrl;
  ctrl.setFeedbackSink(&feedback);

  uint64_t active_sid = sid1;
  auto makeOpenCtx = [&](EditorSession *s) {
    return EntityPropertiesController::OpenContext{
        .window = &win, .map = s->getMap(),
        .client_data = &fx.cd, .brushes = &fx.brushes, .session_id = s->getID(),
        .map_mutation_epoch = s->getMapMutationEpoch(),
        .show_notifications = false, .document = s, .history = s,
        .feedback = &feedback};
  };
  auto step = [&]() {
    auto *active_doc = (active_sid == sid1) ? sess1 : sess2;
    runImGuiFrame([&]() {
      ctrl.processFrame({.window = &win,
                         .document = active_doc, .history = active_doc,
                         .client_data = &fx.cd, .brushes = &fx.brushes,
                         .active_session_id = active_sid,
                         .show_notifications = false, .feedback = &feedback});
    });
  };

  const PropertyTarget tgt_a{PropertyTargetKind::Item, p_a, sword_a};
  const PropertyTarget tgt_b{PropertyTargetKind::Item, p_b, sword_b};

  require(ctrl.openForTarget(tgt_a, makeOpenCtx(sess1)) &&
              ctrl.guardScope() == DraftGuardScope::SessionScoped,
          "Open EntityProperties on item A as SessionScoped");
  step();
  require(win.currentWindowTitle() ==
                  "Item Properties###EntityPropertiesWindow" &&
              !win.hasUnsavedChanges() &&
              !ctrl.inspectDirtyDraft(sid1).has_value(),
          "Clean EntityPropertiesWindow must not show '*'");

  ctrl.getItemEditMutable().action_id = 1234;
  step();
  require(win.hasUnsavedChanges() &&
              win.currentWindowTitle() ==
                  "Item Properties*###EntityPropertiesWindow" &&
              ctrl.inspectDirtyDraft(sid1).has_value() &&
              !ctrl.inspectDirtyDraft(sid2).has_value(),
          "Dirty EntityPropertiesWindow must append '*' and filter session");

  // Esc while dirty prompts [Apply] [Discard] [Cancel]
  ImGui::ClearActiveID();
  step();
  ImGuiWindow *ep_win = findWindowContaining("###EntityPropertiesWindow");
  require(ep_win != nullptr, "EntityPropertiesWindow must exist");
  ImGui::FocusWindow(ep_win);
  pressKey(step, ImGuiKey_Escape);
  require(ctrl.isOpen() && win.isOpen(),
          "Esc while dirty must keep EntityPropertiesWindow open");
  const auto esc_m = feedback.frontModal();
  requireApplyDiscardCancelChoice(esc_m, "EntityProperties dirty Esc");
  require(feedback.resolveFrontChoice(2u, esc_m->id), "Cancel Esc failed");

  // External openForTarget(tgt_b) while dirty on tgt_a -> Apply commits A & opens B
  require(!ctrl.openForTarget(tgt_b, makeOpenCtx(sess1)) &&
              ctrl.getTarget() == tgt_a,
          "External openForTarget while dirty must defer to confirmation");
  const auto ext_m = feedback.frontModal();
  requireApplyDiscardCancelChoice(ext_m, "EntityProperties external openForTarget");
  require(feedback.resolveFrontChoice(0u, ext_m->id) && ctrl.isOpen() &&
              ctrl.getTarget() == tgt_b &&
              sess1->getMap()->getTile(p_a)->getItem(0)->getActionId() == 1234u,
          "Apply on external openForTarget must commit item A and open item B");

  // Tab switch while dirty on item B -> Discard closes without mutating item B
  step();
  ctrl.getItemEditMutable().action_id = 5678;
  active_sid = sid2;
  step();
  const auto tab_m = feedback.frontModal();
  requireApplyDiscardCancelChoice(tab_m, "EntityProperties dirty tab switch");
  require(feedback.resolveFrontChoice(1u, tab_m->id) && !ctrl.isOpen() &&
              !win.isOpen() &&
              sess1->getMap()->getTile(p_b)->getItem(0)->getActionId() == 0u,
          "Discard on tab-switch must close without mutating item B");

  // CloseFlowCoordinator: invalid AID aborts saveDirtyDraft; valid AID commits
  active_sid = sid1;
  sess1->setModified(false);
  require(ctrl.openForTarget(tgt_b, makeOpenCtx(sess1)), "Re-open item B");
  step();
  ctrl.getItemEditMutable().action_id = 50; // invalid AID

  SessionLifecycleManager lifecycle;
  CloseFlowCoordinator flow({
      .tab_manager = &tabs,
      .session_lifecycle = &lifecycle,
      .state_manager = &state_mgr,
      .feedback_sink = &feedback,
  });
  flow.registerDirtyDraftGuard(&ctrl);

  flow.requestCloseTab(sid1);
  const auto inv_m = feedback.frontModal();
  require(inv_m != nullptr && feedback.resolveFrontChoice(0u, inv_m->id),
          "Resolve Apply on invalid AID");
  flow.processDeferredCommit();
  require(flow.state() == CloseFlowCoordinator::State::Idle && ctrl.isOpen() &&
              ctrl.getValidation().hasErrors() &&
              !lifecycle.extractDeferredSessions(tabs) && tabs.getTabCount() == 2,
          "Validation error in saveDirtyDraft must abort CloseFlow");

  ctrl.getItemEditMutable().action_id = 4321;
  flow.requestCloseTab(sid1);
  const auto val_m = feedback.frontModal();
  require(val_m != nullptr && feedback.resolveFrontChoice(0u, val_m->id) &&
              !ctrl.isOpen() &&
              sess1->getMap()->getTile(p_b)->getItem(0)->getActionId() == 4321u,
          "Valid saveDirtyDraft must commit item B and close dialog");
  const auto map_m = feedback.frontModal();
  require(map_m != nullptr && feedback.resolveFrontChoice(1u, map_m->id),
          "Discard modified map after Apply");
  flow.processDeferredCommit();
  require(lifecycle.extractDeferredSessions(tabs) && tabs.getTabCount() == 1 &&
              tabs.getSession(0)->getID() == sid2,
          "Tab 0 must close cleanly after draft Apply + map resolution");

  std::cout << "[PASS] EntityProperties dirty guard & CloseFlow integration\n";
}

void testHotkeyEditorModalDirtyGuardAndCloseFlow() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  TestHarness::ScopedTempDir tmp("tme_hotkey_dirty_guard");
  HotkeyRegistry reg =
      HotkeyRegistry::loadOrCreateDefaults(tmp.path / "hotkeys.toml");
  FeedbackService feedback;

  HotkeyEditorModal modal;
  modal.setHotkeyRegistry(&reg);
  modal.setFeedbackSink(&feedback);
  require(modal.guardScope() == DraftGuardScope::AppWide,
          "HotkeyEditorModal must be AppWide");

  auto step = [&]() {
    runImGuiFrame([&]() { (void)modal.render(&reg, &feedback); });
  };

  modal.open(reg);
  step();
  require(modal.isOpen() && !modal.isDraftDirty() &&
              std::string_view(modal.popupTitle()) ==
                  HotkeyEditorModal::kPopupTitle &&
              !modal.inspectDirtyDraft(std::nullopt).has_value(),
          "Fresh HotkeyEditorModal must be clean");

  // Capture physical Ctrl+Shift+K -> marks draft dirty and appends '*'
  ImGuiIO &io = ImGui::GetIO();
  io.AddKeyEvent(ImGuiMod_Ctrl, true);
  io.AddKeyEvent(ImGuiMod_Shift, true);
  io.AddKeyEvent(ImGuiKey_K, true);
  step();
  io.AddKeyEvent(ImGuiKey_K, false);
  io.AddKeyEvent(ImGuiMod_Shift, false);
  io.AddKeyEvent(ImGuiMod_Ctrl, false);
  step();

  require(modal.isDraftDirty() &&
              std::string_view(modal.popupTitle()) ==
                  HotkeyEditorModal::kDirtyPopupTitle &&
              modal.inspectDirtyDraft(std::nullopt).has_value(),
          "Modified shortcut must mark HotkeyEditorModal dirty with '*' title");

  // Esc while dirty prompts [Apply] [Discard] [Cancel]; Cancel keeps draft
  pressKey(step, ImGuiKey_Escape);
  require(modal.isOpen(), "Esc while dirty must keep HotkeyEditorModal open");
  const auto esc_m = feedback.frontModal();
  requireApplyDiscardCancelChoice(esc_m, "HotkeyEditorModal dirty Esc");
  require(feedback.resolveFrontChoice(2u, esc_m->id) && modal.isOpen() &&
              modal.isDraftDirty(),
          "Cancel must preserve dirty hotkey draft");

  // Selecting another action in ##HotkeyList while dirty prompts guard
  ImGuiWindow *list_win = findWindowByLeaf("##HotkeyList");
  require(list_win != nullptr, "##HotkeyList must be rendered");
  activateItem(list_win, ImHashStr("##sel", 0, list_win->GetID(1)), step);
  const auto sw_m = feedback.frontModal();
  requireApplyDiscardCancelChoice(sw_m, "HotkeyEditorModal action switch");
  require(modal.draft().selected_index == 0 &&
              feedback.resolveFrontChoice(1u, sw_m->id) &&
              modal.draft().selected_index == 1 && !modal.isDraftDirty(),
          "Discard on action switch must switch to index 1 cleanly");

  // Dirty action 1 and verify AppWide CloseFlowCoordinator guard on Exit
  const std::string action1_id = modal.draft().bindings[1].action_id;
  const KeyMod orig_mods = modal.draft().bindings[1].mods;
  modal.togglePendingMod(KeyMod::Alt);
  require(modal.isDraftDirty(), "Toggling modifier must mark draft dirty");

  AppStateManager state_mgr;
  state_mgr.transition(AppStateManager::State::Editor);
  AppSettings settings;
  int workspace_closes = 0;
  int quits = 0;
  CloseFlowCoordinator flow({
      .state_manager = &state_mgr,
      .app_settings = &settings,
      .feedback_sink = &feedback,
      .hooks =
          CloseFlowCoordinator::ActionHooks{
              .commit_workspace_close = [&](uint32_t) { ++workspace_closes; },
              .quit_application = [&]() { ++quits; },
          },
  });
  flow.registerDirtyDraftGuard(&modal);

  settings.editorCloseAction = EditorCloseAction::ReturnToStartupMenu;
  flow.requestEditorWindowClose();
  require(flow.state() == CloseFlowCoordinator::State::ReadyToCommit,
          "ReturnToStartupMenu must skip AppWide HotkeyEditorModal guard");
  flow.processDeferredCommit();
  require(workspace_closes == 1 && quits == 0 && modal.isOpen(),
          "Workspace close must leave AppWide HotkeyEditorModal intact");

  // P1-3: Disk save failure must make applyPending() return false, keep draft dirty,
  // post error alert, and abort CloseFlowCoordinator Exit!
  const auto unwritable_dir = tmp.path / "blocked_hotkeys_dir";
  std::filesystem::create_directories(unwritable_dir);
  reg.setUserConfigPath(unwritable_dir);
  flow.requestExit();
  require(flow.state() == CloseFlowCoordinator::State::CheckingDrafts,
          "Exit must prompt dirty AppWide HotkeyEditorModal");
  const auto fail_exit_m = feedback.frontModal();
  require(fail_exit_m != nullptr && feedback.resolveFrontChoice(0u, fail_exit_m->id),
          "Apply on Exit guard with unwritable path");
  flow.processDeferredCommit();
  const auto save_err_alert = feedback.frontModal();
  require(quits == 0 && flow.state() == CloseFlowCoordinator::State::Idle &&
              modal.isOpen() && modal.isDraftDirty() &&
              save_err_alert != nullptr &&
              save_err_alert->kind == ModalKind::Alert &&
              save_err_alert->title == "Failed to Save Hotkeys",
          "Failed hotkeys disk save must abort Exit, keep draft dirty, and post error alert (P1-3)");
  require(feedback.resolveFrontAlert(save_err_alert->id), "Dismiss save error alert");

  // Restore writable path -> Exit Apply succeeds and quits cleanly
  reg.setUserConfigPath(tmp.path / "hotkeys.toml");
  flow.requestExit();
  require(flow.state() == CloseFlowCoordinator::State::CheckingDrafts,
          "Exit must prompt dirty AppWide HotkeyEditorModal after retry");
  const auto exit_m = feedback.frontModal();
  require(exit_m != nullptr &&
              exit_m->message.find("Hotkeys Editor") != std::string::npos &&
              feedback.resolveFrontChoice(0u, exit_m->id),
          "Apply on Exit guard failed");
  flow.processDeferredCommit();
  const auto *saved_b = reg.findByAction(action1_id);
  require(quits == 1 && !modal.isOpen() && saved_b != nullptr &&
              (saved_b->mods & KeyMod::Alt) ==
                  ((orig_mods ^ KeyMod::Alt) & KeyMod::Alt),
          "Apply on Exit must persist toggled modifier and quit");

  std::cout << "[PASS] HotkeyEditorModal dirty guard & CloseFlow integration\n";
}

void testReplaceDialogDirtyTitleAndMediatorGuard() {
  PropertiesTestFixture fx;
  TestHarness::ScopedTempDir tmp("tme_replace_dirty_guard");

  // 1. ReplaceDialog title '*' even when active_rule_set_name is empty
  for (const bool dirty : {false, true}) {
    ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
    UI::Dialogs::ReplaceDialog dlg;
    Services::Replace::RuleModel rm;
    dlg.open();
    runImGuiFrame([&]() {
      (void)dlg.render({.rule_model = &rm,
                        .item_store = &fx.cd.getItemDefinitionStore(),
                        .active_rule_set_name = "",
                        .rules_dirty = dirty});
    });
    ImGuiWindow *w = findWindowContaining("###ReplaceDialog");
    const std::string_view expected =
        dirty ? UI::Dialogs::ReplaceDialog::kWindowTitleDirty
              : UI::Dialogs::ReplaceDialog::kWindowTitleClean;
    require(w != nullptr && std::string_view(w->Name) == expected,
            dirty ? "Dirty unnamed ReplaceDialog title must append '*'"
                  : "Clean ReplaceDialog title must not have '*'");
  }

  // 2. ReplaceMediator IDirtyDraftGuard (SessionScoped) + CloseFlowCoordinator
  MapTabManager tabs;
  tabs.setClientData(&fx.cd);
  tabs.openMap(makeTestMap("rep_one"), MapEditor::Utils::toUtf8Path("rep_one.otbm"));
  tabs.openMap(makeTestMap("rep_two"), MapEditor::Utils::toUtf8Path("rep_two.otbm"));
  const auto sid1 = tabs.getSession(0)->getID();
  const auto sid2 = tabs.getSession(1)->getID();

  Controllers::ReplaceController ctrl(
      [&](Controllers::SessionID sid) -> Controllers::ReplaceSessionBinding {
        auto *s = tabs.findSessionById(sid);
        if (!s) return {};
        return {.map = s->getMap(),
                .item_store = &fx.cd.getItemDefinitionStore(),
                .history = &s->getHistoryManager(),
                .selection = &s->getSelectionService(),
                .brush_registry = &fx.brushes,
                .has_otb = true};
      },
      tmp.path / "replace_rules.toml", std::nullopt, false);

  UI::Dialogs::ReplaceDialog replace_dlg;
  UI::Dialogs::RuleNameDialog rule_name_dlg;
  FeedbackService feedback;
  ReplaceMediator mediator;
  mediator.wire({.tab_manager = &tabs, .replace_controller = &ctrl,
                 .replace_dialog = &replace_dlg,
                 .rule_name_dialog = &rule_name_dlg,
                 .feedback_sink = &feedback});
  require(mediator.guardScope() == DraftGuardScope::SessionScoped,
          "ReplaceMediator must be SessionScoped");

  ctrl.open(sid1);
  const std::array<uint16_t, 1> src1{100u}, src2{2376u}, src3{1650u};
  require(ctrl.addRulesWithSources(sid1, src1) == 1u &&
              ctrl.saveRuleSetAs(sid1, "Forest").ok &&
              !mediator.inspectDirtyDraft(sid1).has_value() &&
              ctrl.addRulesWithSources(sid1, src2) == 1u,
          "Session 1 named dirty rule set setup failed");
  ctrl.open(sid2);
  require(ctrl.addRulesWithSources(sid2, src3) == 1u,
          "Session 2 unnamed dirty rule setup failed");

  const auto info1 = mediator.inspectDirtyDraft(sid1);
  require(info1.has_value() && info1->display_name == "Replace Rules" &&
              info1->detail_line.find("Forest") != std::string::npos,
          "inspectDirtyDraft(sid1) must describe named dirty rule set");

  AppStateManager state_mgr;
  state_mgr.transition(AppStateManager::State::Editor);
  SessionLifecycleManager lifecycle;
  int workspace_closes = 0;
  CloseFlowCoordinator flow({
      .tab_manager = &tabs,
      .session_lifecycle = &lifecycle,
      .state_manager = &state_mgr,
      .feedback_sink = &feedback,
      .hooks =
          CloseFlowCoordinator::ActionHooks{
              .commit_workspace_close = [&](uint32_t) { ++workspace_closes; },
          },
  });
  flow.registerDirtyDraftGuard(&mediator);

  // Close Tab 1 -> Save persists "Forest", leaves Tab 2's dirty rules intact
  flow.requestCloseTab(sid1);
  const auto m1 = feedback.frontModal();
  require(m1 != nullptr && m1->kind == ModalKind::Choice &&
              m1->message.find("Replace Rules") != std::string::npos &&
              feedback.resolveFrontChoice(0u, m1->id),
          "Save on CloseTab(sid1) failed");
  flow.processDeferredCommit();
  require(lifecycle.extractDeferredSessions(tabs) && tabs.getTabCount() == 1 &&
              tabs.getSession(0)->getID() == sid2 &&
              !ctrl.findSessionState(sid1)->rules_dirty &&
              ctrl.findSessionState(sid2)->rules_dirty,
          "Saving Tab 1 Replace rules must not clear Tab 2's dirty rules");

  // Close All -> Discard clears Tab 2's unnamed rules and commits workspace close
  flow.requestCloseAllMaps();
  const auto m2 = feedback.frontModal();
  require(m2 != nullptr && m2->kind == ModalKind::Choice &&
              feedback.resolveFrontChoice(1u, m2->id),
          "Discard on CloseAllMaps failed");
  flow.processDeferredCommit();
  require(workspace_closes == 1 &&
              !mediator.inspectDirtyDraft(std::nullopt).has_value(),
          "Discarding unnamed Replace rules must clear dirty state and commit");

  std::cout << "[PASS] ReplaceDialog '*' title & ReplaceMediator guard\n";
}

void testBrowseTileUncommittedTextFlush() {
  ScopedHeadlessImGui imgui(ImVec2(1280.0f, 800.0f));
  PropertiesTestFixture fx;
  ChunkedMap map;
  map.createNew(32, 32, 1098);
  MockDocumentSession doc(map, &fx.cd);

  const Position pos_a{4, 4, 7}, pos_b{7, 7, 7};
  Tile *tile_a = map.getOrCreateTile(pos_a);
  tile_a->setGround(fx.makeItem(100));
  tile_a->addItem(fx.makeItem(2597)); // Letter
  Tile *tile_b = map.getOrCreateTile(pos_b);
  tile_b->setGround(fx.makeItem(100));
  tile_b->addItem(fx.makeItem(2376)); // Sword

  AppSettings app_settings;
  ViewSettings view_settings;
  BrowseTileWindow bt;
  BrowseTileController bt_ctrl;
  bool visible = true;

  auto step = [&]() {
    runImGuiFrame([&]() {
      ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f), ImGuiCond_Always);
      ImGui::SetNextWindowSize(ImVec2(660.0f, 540.0f), ImGuiCond_Always);
      bt_ctrl.processFrame({.window = &bt,
                            .document = &doc, .history = &doc,
                            .client_data = &fx.cd, .brushes = &fx.brushes,
                            .mutable_brushes = &fx.brushes,
                            .app_settings = &app_settings,
                            .view_settings = &view_settings,
                            .active_session_id = 1u, .p_visible = &visible,
                            .show_notifications = false});
    });
  };

  doc.getSelectionService().selectTile(&map, pos_a);
  step();
  ImGuiWindow *props_sc = findWindowByLeaf("##BrowseTilePropsScroll");
  require(props_sc != nullptr, "##BrowseTilePropsScroll must exist");
  const ImGuiID scope1 =
      ImHashStr("BrowseTileItemProps", 0, props_sc->IDStack.back());
  const ImGuiID scope2 = ImHashStr("ItemWritableText", 0, scope1);
  const ImGuiID text_id = ImHashStr("##TextBody", 0, scope2);

  // Activate ##TextBody and type text WITHOUT deactivating or pressing Enter
  ImGui::FocusWindow(props_sc);
  ImGui::ActivateItemByID(text_id);
  step();
  step();
  ImGui::GetIO().AddInputCharactersUTF8("Unsaved note");
  step();
  require(bt.getItemEdit().text == "Unsaved note" && bt.hasUncommittedEdit() &&
              tile_a->getItem(0)->getText().empty(),
          "Typed text must remain uncommitted in buffer while field is active");

  // Switch selection to Tile B while ##TextBody is still active -> must flush!
  doc.getSelectionService().clear();
  doc.getSelectionService().selectTile(&map, pos_b);
  step();
  require(tile_a->getItem(0)->getText() == "Unsaved note" && doc.canUndo() &&
              bt.getCurrentPosition() == pos_b,
          "Switching tiles must flush active uncommitted text edit before "
          "refreshFromSelection overwrites item_edit_");

  std::cout << "[PASS] BrowseTileWindow uncommitted text input flush\n";
}

} // namespace

int main() {
  try {
    testMapPropertiesDirtyGuardAndCloseFlow();
    testEntityPropertiesDirtyGuardAndCloseFlow();
    testHotkeyEditorModalDirtyGuardAndCloseFlow();
    testReplaceDialogDirtyTitleAndMediatorGuard();
    testBrowseTileUncommittedTextFlush();
    std::cout << "ALL DialogDirtyGuardTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "DialogDirtyGuardTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
