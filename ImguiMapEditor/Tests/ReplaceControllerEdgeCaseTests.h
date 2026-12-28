#pragma once

/**
 * @file ReplaceControllerEdgeCaseTests.h
 * @brief Regression tests for ReplaceController async plan isolation, mid-plan
 *        invalidation, session/client lifecycle separation, and
 *        HotkeyController::setCanvasHotkeysBlocked().
 */

#include "Controllers/HotkeyController.h"
#include "Controllers/ReplaceController.h"
#include "Core/KeyCodes.h"
#include "Domain/Position.h"
#include "Domain/Replace/ReplaceTypes.h"
#include "Tests/ReplaceTestFixtures.h"
#include "Tests/TestImGuiHarness.h"
#include "Tests/TestTempDir.h"
#include "Tests/VisualSimilarityTestHelpers.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor::Tests::ReplaceControllerEdgeCases {

inline void testTabSwitchCancelsAsyncAndPendingPlanWithSessionIsolation() {
  using namespace ReplaceFixtures;
  using namespace Domain::Replace;
  using namespace Controllers;

  TestHarness::ScopedTempDir tmp("tme_replace_tab_switch");
  const Domain::ItemDefinitionStore store = makeBaseStore();
  FakeSession s1(512, 512);
  FakeSession s2(64, 64);
  populate16Chunks(s1.map, store);
  s2.map.getOrCreateTile(Domain::Position{5, 5, 7})
      ->setGround(makeItem(store, 100));

  RecordingNotificationSink sink;
  std::optional<SessionID> confirmed_sid;
  ReplaceController ctrl(
      [&](SessionID id) -> ReplaceSessionBinding {
        return id == 1u ? s1.bind(&store)
                        : (id == 2u ? s2.bind(&store)
                                    : ReplaceSessionBinding{});
      },
      &sink, tmp.path / "rules.toml", tmp.path / "cache", false);
  ctrl.setOnConfirmExecuteRequested(
      [&](SessionID sid, std::string, std::string) { confirmed_sid = sid; });

  // 1) Switching tabs mid-plan cancels active async AllMap scan and never
  //    triggers confirmation for the wrong tab.
  ctrl.open(1u);
  ctrl.setScope(1u, ReplaceScope::AllMap);
  setControllerRules(
      ctrl, 1u, {RuleGroup{.sources = {100}, .targets = {{101, 100}}}});
  requireCheck(ctrl.requestExecute(1u) && ctrl.isPlanRunning(),
               "tab-switch test: async plan must start on tab 1");
  ctrl.processFrame(std::chrono::microseconds(0));
  requireCheck(ctrl.isPlanRunning() && !confirmed_sid.has_value(),
               "tab-switch test: 0us step must leave plan running");

  ctrl.onTabChanged(2u);
  requireCheck(!ctrl.isPlanRunning() && !ctrl.hasPendingConfirmation(),
               "onTabChanged(2u) must cancel running AllMap plan for tab 1");
  ctrl.processFrame(std::chrono::milliseconds(50));
  requireCheck(!confirmed_sid.has_value() && !ctrl.hasPendingConfirmation(),
               "onTabChanged must never fire confirmation callback after cancel");
  requireCheck(s2.map.getTile(Domain::Position{5, 5, 7})
                       ->getGround()
                       ->getServerId() == 100u,
               "tab 2 map must remain completely untouched");

  // 2) Switching tabs while tab 1 already holds a ready confirmation plan
  //    clears tab 1's pending plan so tab 2 can never execute it.
  ctrl.onTabChanged(1u);
  requireCheck(ctrl.requestExecute(1u), "second requestExecute on tab 1 failed");
  ctrl.processFrame(std::chrono::milliseconds(200));
  requireCheck(confirmed_sid == std::optional<SessionID>{1u} &&
                   ctrl.hasPendingConfirmationFor(1u) &&
                   !ctrl.hasPendingConfirmationFor(2u),
               "confirmation callback must report exact originating SessionID 1");

  ctrl.onTabChanged(2u);
  requireCheck(!ctrl.hasPendingConfirmation() &&
                   !ctrl.hasPendingConfirmationFor(1u) &&
                   ctrl.confirmPendingExecute().status ==
                       ReplaceApplyStatus::EmptyPlan,
               "onTabChanged(2u) must clear tab 1's pending confirmation plan");
  requireCheck(s1.map.getTile(Domain::Position{3, 3, 7})
                       ->getGround()
                       ->getServerId() == 100u,
               "tab 1 map must remain untouched after dismissed confirmation");

  std::cout << "[PASS] Edge Case 1: Tab switch isolates & cancels async/pending plans\n";
}

inline void testMidPlanRuleEditScopeChangeAndLoadRuleSetCancelPlan() {
  using namespace ReplaceFixtures;
  using namespace Domain::Replace;
  using namespace Controllers;

  TestHarness::ScopedTempDir tmp("tme_replace_midplan_cancel");
  const Domain::ItemDefinitionStore store = makeBaseStore();
  FakeSession s1(512, 512);
  populate16Chunks(s1.map, store);

  RecordingNotificationSink sink;
  size_t confirm_count = 0u;
  auto ctrl = makeSingleCtrl(s1, store, sink, tmp.path);
  ctrl.setOnConfirmExecuteRequested(
      [&](SessionID, std::string, std::string) { ++confirm_count; });

  ctrl.open(1u);
  ctrl.setScope(1u, ReplaceScope::AllMap);
  setControllerRules(
      ctrl, 1u, {RuleGroup{.sources = {100}, .targets = {{101, 100}}}});
  requireCheck(ctrl.saveRuleSetAs(1u, "Baseline").ok,
               "failed to save Baseline rule set");

  auto startAndStepPartial = [&]() {
    ctrl.setScope(1u, ReplaceScope::AllMap);
    requireCheck(ctrl.requestExecute(1u), "requestExecute failed");
    ctrl.processFrame(std::chrono::microseconds(0));
    requireCheck(ctrl.isPlanRunning(), "0us step must leave plan running");
  };

  // A) Editing rules mid-plan cancels plan_service_ immediately.
  startAndStepPartial();
  const std::array<uint16_t, 1> extra_src{200u};
  requireCheck(ctrl.addRulesWithSources(1u, extra_src) == 1u,
               "addRulesWithSources failed");
  requireCheck(!ctrl.isPlanRunning() && !ctrl.hasPendingConfirmation() &&
                   ctrl.getPlanState() ==
                       Services::Replace::ReplacePlanState::Cancelled,
               "Rule edit mid-plan must cancel plan_service_");
  ctrl.processFrame(std::chrono::milliseconds(50));
  requireCheck(confirm_count == 0u,
               "Cancelled plan from rule edit must never fire confirmation");

  // B) Editing rules while pending_plan_ is ready clears pending_plan_.
  requireCheck(ctrl.requestExecute(1u), "requestExecute B failed");
  ctrl.processFrame(std::chrono::milliseconds(200));
  requireCheck(ctrl.hasPendingConfirmationFor(1u) && confirm_count == 1u,
               "expected pending confirmation before rule edit");
  requireCheck(ctrl.toggleRuleRemoval(1u, 0u), "toggleRuleRemoval failed");
  requireCheck(!ctrl.hasPendingConfirmation(),
               "Rule edit must clear pending_plan_");
  requireCheck(ctrl.toggleRuleRemoval(1u, 0u), "restore toggleRuleRemoval failed");

  // C) Changing scope mid-plan cancels running plan AND clears pending_plan_.
  startAndStepPartial();
  ctrl.setScope(1u, ReplaceScope::Viewport);
  requireCheck(!ctrl.isPlanRunning() && !ctrl.hasPendingConfirmation() &&
                   ctrl.getPlanState() ==
                       Services::Replace::ReplacePlanState::Cancelled,
               "setScope mid-plan must cancel running plan");
  ctrl.setScope(1u, ReplaceScope::AllMap);
  requireCheck(ctrl.requestExecute(1u), "requestExecute C2 failed");
  ctrl.processFrame(std::chrono::milliseconds(200));
  requireCheck(ctrl.hasPendingConfirmationFor(1u),
               "expected pending confirmation before setScope");
  ctrl.setScope(1u, ReplaceScope::Selection);
  requireCheck(!ctrl.hasPendingConfirmation(),
               "setScope must clear pending_plan_");

  // D) loadRuleSet() mid-plan cancels running plan AND clears pending_plan_.
  startAndStepPartial();
  requireCheck(ctrl.loadRuleSet(1u, "Baseline"), "loadRuleSet mid-plan failed");
  requireCheck(!ctrl.isPlanRunning() && !ctrl.hasPendingConfirmation() &&
                   ctrl.getPlanState() ==
                       Services::Replace::ReplacePlanState::Cancelled,
               "loadRuleSet mid-plan must cancel running plan");
  requireCheck(ctrl.requestExecute(1u), "requestExecute D2 failed");
  ctrl.processFrame(std::chrono::milliseconds(200));
  requireCheck(ctrl.hasPendingConfirmationFor(1u),
               "expected pending confirmation before loadRuleSet");
  requireCheck(ctrl.loadRuleSet(1u, "Baseline"),
               "loadRuleSet while pending failed");
  requireCheck(!ctrl.hasPendingConfirmation(),
               "loadRuleSet must clear pending_plan_");

  std::cout << "[PASS] Edge Case 2: Mid-plan rule edit, setScope & loadRuleSet cancel/clear plan\n";
}

inline void testAllSessionsClosedKeepsVisualWarmWhileClientUnloadedClearsAll() {
  using namespace ReplaceFixtures;
  using namespace Domain::Replace;
  using namespace Controllers;
  using VisualSimilarityTestSupport::MockSpriteSource;
  using VisualSimilarityTestSupport::makeSolidSprite;

  TestHarness::ScopedTempDir tmp("tme_replace_lifecycle_warm");
  const Domain::ItemDefinitionStore store = makeBaseStore();
  auto sprites = std::make_shared<MockSpriteSource>();
  for (uint32_t i = 1u; i <= 6u; ++i) {
    sprites->setSprite(
        i, makeSolidSprite(static_cast<uint8_t>(i * 35u), 110u, 140u));
  }

  FakeSession s1, s2;
  s1.viewport = {.floors = {{.z = 7, .bounds = {10, 10, 12, 12}}}};
  s2.viewport = {.floors = {{.z = 7, .bounds = {10, 10, 12, 12}}}};
  s1.map.getOrCreateTile(Domain::Position{10, 10, 7})
      ->setGround(makeItem(store, 100));
  s2.map.getOrCreateTile(Domain::Position{10, 10, 7})
      ->setGround(makeItem(store, 100));
  s2.selection.selectGround(&s2.map, Domain::Position{10, 10, 7});

  RecordingNotificationSink sink;
  ReplaceController ctrl(
      [&](SessionID id) -> ReplaceSessionBinding {
        return id == 1u ? s1.bind(&store, sprites)
                        : (id == 2u ? s2.bind(&store, sprites)
                                    : ReplaceSessionBinding{});
      },
      &sink, tmp.path / "rules.toml", tmp.path / "cache", false);

  ctrl.open(1u);
  waitUntilVisualReady(ctrl, 1u);
  requireCheck(ctrl.isVisualIndexReady(1u) &&
                   !ctrl.getVisualSimilarityService().getIndexedEntries().empty(),
               "visual index must be ready before onAllSessionsClosed");

  // onAllSessionsClosed() drops sessions but keeps visual index warm!
  ctrl.onAllSessionsClosed();
  requireCheck(ctrl.findSessionState(1u) == nullptr &&
                   !ctrl.getActiveSessionId().has_value() &&
                   !ctrl.getVisualSimilarityService().getIndexedEntries().empty(),
               "onAllSessionsClosed must clear sessions while keeping visual index warm");

  // Reopening a new session (2u) on the same loaded client reuses warm index with 0 decodes!
  sprites->state().uncached_calls.store(0u);
  ctrl.open(2u);
  ctrl.setDryRunDebounce(std::chrono::milliseconds(0));
  setControllerRules(
      ctrl, 2u, {RuleGroup{.sources = {100}, .targets = {{101, 100}}}});
  ctrl.selectSuggestionSourceItem(2u, 100u);
  ctrl.processFrame();
  const auto *st2 = ctrl.findSessionState(2u);
  requireCheck(ctrl.isVisualIndexReady(2u) &&
                   sprites->state().uncached_calls.load() == 0u &&
                   st2 != nullptr && !st2->row_telemetry.empty() &&
                   st2->selected_suggestion_item_id == 100u &&
                   st2->suggestions.populated && !st2->viewport_items.empty() &&
                   !st2->selection_items.empty(),
               "Session 2 must reuse warm index with 0 decodes and populate telemetry/selection");

  // onClientUnloaded() clears visual index AND wipes session telemetry/selection/suggestions!
  ctrl.onClientUnloaded();
  requireCheck(!ctrl.isVisualIndexReady(2u) &&
                   ctrl.getVisualSimilarityService().getIndexedEntries().empty() &&
                   st2->row_telemetry.empty() &&
                   st2->selected_suggestion_item_id == 0u &&
                   !st2->suggestions.populated &&
                   st2->viewport_items.empty() &&
                   st2->selection_items.empty() &&
                   st2->viewport_brushes.empty() &&
                   st2->selection_brushes.empty(),
               "onClientUnloaded must clear visual index and session telemetry/selection caches");

  std::cout << "[PASS] Edge Case 7: onAllSessionsClosed keeps visual warm, onClientUnloaded clears all\n";
}

inline void testHotkeyControllerBlocksCanvasHotkeysWhenBlocked() {
  using namespace ReplaceFixtures;

  TestHarness::CanvasTestHarness h;
  auto *session = h.session();
  auto *map = h.map();
  const Domain::Position pos{3, 3, 7};

  // Seed a real undoable history entry (ground 100 -> 101) so Ctrl+Z is live.
  {
    auto &hist = session->getHistoryManager();
    hist.beginOperation("Test Ground", Domain::History::ActionType::Draw,
                        &h.sel());
    hist.recordTileBefore(pos, map->getTile(pos));
    map->getTile(pos)->emplaceGround(101, h.cd.getItemTypeByServerId(101));
    hist.endOperation(map, &h.sel());
  }
  requireCheck(session->canUndo() &&
                   map->getTile(pos)->getGround()->getServerId() == 101u &&
                   map->getTile(pos)->getItemCount() == 1u,
               "Hotkey test precondition: undoable ground + chair item on tile");

  // Select chair item (index 0) and toggle Magic Wand so Delete & Esc have real targets.
  h.sel().selectItem(map, pos, 0u);
  h.coord.toggleMagicWand();
  bool save_called = false;
  h.hotkeys.setSaveCallback([&]() { save_called = true; });

  h.hotkeys.setCanvasHotkeysBlocked(true);
  requireCheck(h.hotkeys.areCanvasHotkeysBlocked(),
               "areCanvasHotkeysBlocked must return true after setting");

  // Delete, Ctrl+Z, Ctrl+S, and Esc must all be completely blocked!
  using Core::KeyCode;
  using Core::KeyMod;
  h.hotkeys.processKey(KeyCode::Delete, KeyMod::None, true, false);
  h.hotkeys.processKey(KeyCode::Z, KeyMod::Control, true, false);
  h.hotkeys.processKey(KeyCode::S, KeyMod::Control, true, false);
  h.hotkeys.processKey(KeyCode::Escape, KeyMod::None, true, false);

  requireCheck(map->getTile(pos)->getItemCount() == 1u &&
                   map->getTile(pos)->getItem(0)->getServerId() == 1650u,
               "setCanvasHotkeysBlocked(true) must block Delete from removing selection");
  requireCheck(session->canUndo() &&
                   map->getTile(pos)->getGround()->getServerId() == 101u,
               "setCanvasHotkeysBlocked(true) must block Ctrl+Z from undoing");
  requireCheck(!save_called,
               "setCanvasHotkeysBlocked(true) must block Ctrl+S from saving");
  requireCheck(h.coord.isMagicWandToggled() && !h.sel().isEmpty(),
               "setCanvasHotkeysBlocked(true) must block Esc from unwinding overrides/selection");

  // Unblock and verify all 4 hotkeys actually fire (proves test is non-tautological).
  h.hotkeys.setCanvasHotkeysBlocked(false);
  requireCheck(!h.hotkeys.areCanvasHotkeysBlocked(),
               "areCanvasHotkeysBlocked must return false after clearing");

  h.hotkeys.processKey(KeyCode::S, KeyMod::Control, true, false);
  requireCheck(save_called, "Unblocked Ctrl+S must invoke save callback");

  h.hotkeys.processKey(KeyCode::Escape, KeyMod::None, true, false);
  requireCheck(!h.coord.isMagicWandToggled(),
               "Unblocked Esc (1st press) must unwind Magic Wand toggle");
  h.hotkeys.processKey(KeyCode::Escape, KeyMod::None, true, false);
  requireCheck(h.sel().isEmpty(),
               "Unblocked Esc (2nd press) must clear selection");

  h.sel().selectItem(map, pos, 0u);
  h.hotkeys.processKey(KeyCode::Delete, KeyMod::None, true, false);
  requireCheck(map->getTile(pos)->getItemCount() == 0u,
               "Unblocked Delete must delete selected item");

  h.hotkeys.processKey(KeyCode::Z, KeyMod::Control, true, false);
  requireCheck(map->getTile(pos)->getItemCount() == 1u &&
                   map->getTile(pos)->getItem(0)->getServerId() == 1650u,
               "Unblocked Ctrl+Z must undo deletion");

  std::cout << "[PASS] Edge Case 8: HotkeyController::setCanvasHotkeysBlocked blocks Delete/Ctrl+Z/Ctrl+S/Esc\n";
}

inline void testSelectionScopeOnSelectionChangedCancelsActiveAndPendingPlan() {
  using namespace ReplaceFixtures;
  using namespace Domain::Replace;
  using namespace Controllers;

  TestHarness::ScopedTempDir tmp("tme_replace_sel_cancel");
  const Domain::ItemDefinitionStore store = makeBaseStore();
  FakeSession s1(512, 512);
  populate16Chunks(s1.map, store);
  for (int32_t x = 1; x <= 16; ++x) {
    const Domain::Position pos{x, 5, 7};
    s1.map.getOrCreateTile(pos)->setGround(makeItem(store, 100));
    s1.selection.selectGround(&s1.map, pos);
  }

  RecordingNotificationSink sink;
  size_t confirm_count = 0u;
  auto ctrl = makeSingleCtrl(s1, store, sink, tmp.path);
  ctrl.setOnConfirmExecuteRequested(
      [&](SessionID, std::string, std::string) { ++confirm_count; });

  ctrl.open(1u, /*selection_only=*/true);
  setControllerRules(
      ctrl, 1u, {RuleGroup{.sources = {100}, .targets = {{101, 100}}}});

  // 1) Active Selection-scope plan is cancelled immediately on selection change.
  requireCheck(ctrl.requestExecute(1u) && ctrl.isPlanRunning(),
               "Selection-scope plan must start");
  ctrl.processFrame(std::chrono::microseconds(0));
  requireCheck(ctrl.isPlanRunning() && confirm_count == 0u,
               "0us step must leave Selection-scope plan running");

  ctrl.onSelectionChanged(1u);
  requireCheck(!ctrl.isPlanRunning() && !ctrl.hasPendingConfirmation() &&
                   ctrl.getPlanState() ==
                       Services::Replace::ReplacePlanState::Cancelled,
               "onSelectionChanged must cancel active Selection-scope plan");
  ctrl.processFrame(std::chrono::milliseconds(50));
  requireCheck(confirm_count == 0u,
               "Cancelled Selection-scope plan must never trigger confirmation");

  // 2) Pending Selection-scope confirmation plan is cleared on selection change.
  requireCheck(ctrl.requestExecute(1u), "second Selection requestExecute failed");
  ctrl.processFrame(std::chrono::milliseconds(200));
  requireCheck(ctrl.hasPendingConfirmationFor(1u) && confirm_count == 1u,
               "Selection-scope plan must reach pending confirmation");

  ctrl.onSelectionChanged(1u);
  requireCheck(!ctrl.hasPendingConfirmationFor(1u) &&
                   ctrl.confirmPendingExecute().status ==
                       ReplaceApplyStatus::EmptyPlan,
               "onSelectionChanged must clear pending Selection-scope confirmation");

  // 3) Negative control: AllMap-scope active & pending plans are NOT cancelled
  //    by selection changes.
  ctrl.setScope(1u, ReplaceScope::AllMap);
  requireCheck(ctrl.requestExecute(1u), "AllMap requestExecute failed");
  ctrl.processFrame(std::chrono::microseconds(0));
  requireCheck(ctrl.isPlanRunning(), "AllMap plan must stay running after 0us");
  ctrl.onSelectionChanged(1u);
  requireCheck(ctrl.isPlanRunning(),
               "onSelectionChanged must NOT cancel AllMap-scope active plan");

  ctrl.processFrame(std::chrono::milliseconds(200));
  requireCheck(ctrl.hasPendingConfirmationFor(1u) && confirm_count == 2u,
               "AllMap plan must reach pending confirmation");
  ctrl.onSelectionChanged(1u);
  requireCheck(ctrl.hasPendingConfirmationFor(1u),
               "onSelectionChanged must NOT clear AllMap-scope pending confirmation");

  std::cout << "[PASS] Edge Case 9: Selection-scope onSelectionChanged cancels active & pending plans\n";
}

inline void runAll() {
  testTabSwitchCancelsAsyncAndPendingPlanWithSessionIsolation();
  testMidPlanRuleEditScopeChangeAndLoadRuleSetCancelPlan();
  testAllSessionsClosedKeepsVisualWarmWhileClientUnloadedClearsAll();
  testHotkeyControllerBlocksCanvasHotkeysWhenBlocked();
  testSelectionScopeOnSelectionChangedCancelsActiveAndPendingPlan();
}

} // namespace MapEditor::Tests::ReplaceControllerEdgeCases
