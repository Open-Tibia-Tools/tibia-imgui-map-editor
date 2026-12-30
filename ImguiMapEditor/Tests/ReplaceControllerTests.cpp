#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Data/WallNode.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Controllers/ReplaceController.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Replace/ReplaceTypes.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Tile.h"
#include "IO/ISpriteSource.h"
#include "Services/AppSettings.h"
#include "Services/ConfigService.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/Replace/ReplaceApplyService.h"
#include "Services/Replace/ReplacePlanService.h"
#include "Services/Selection/SelectionService.h"
#include "Tests/MapItemCollectorAndBrushScopeTests.h"
#include "Tests/ReplaceControllerEdgeCaseTests.h"
#include "Tests/ReplaceCrossClientRuleTests.h"
#include "Tests/ReplaceTestFixtures.h"
#include "Tests/TestTempDir.h"
#include "Tests/VisualSimilarityTestHelpers.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {
using namespace MapEditor;
using namespace MapEditor::Brushes;
using namespace MapEditor::Controllers;
using namespace MapEditor::Core;
using namespace MapEditor::Domain;
using namespace MapEditor::Domain::History;
using namespace MapEditor::Domain::Replace;
using MapEditor::Domain::Selection::SelectionEntry;
using namespace MapEditor::Services;
using namespace MapEditor::Services::Replace;
using namespace MapEditor::Services::Selection;
using MapEditor::Tests::ReplaceFixtures::FakeSession;
using MapEditor::Tests::ReplaceFixtures::makeBaseStore;
using MapEditor::Tests::ReplaceFixtures::makeItem;
using MapEditor::Tests::ReplaceFixtures::makeItemType;
using MapEditor::Tests::ReplaceFixtures::makeSingleCtrl;
using MapEditor::Tests::ReplaceFixtures::populate16Chunks;
using MapEditor::Tests::ReplaceFixtures::setControllerRules;
using MapEditor::Tests::ReplaceFixtures::snapshotPreviewRegion;
using MapEditor::Tests::ReplaceFixtures::snapshotRegion;
using MapEditor::Tests::ReplaceFixtures::TileSnapshotIds;
using MapEditor::Tests::ReplaceFixtures::waitUntilVisualReady;
using VisualSimilarityTestSupport::MockSpriteSource;
using VisualSimilarityTestSupport::makeSolidSprite;
using VisualSimilarityTestSupport::makeSprite;
using VisualSimilarityTestSupport::require;

void testSessionIsolationAndRuleCrudAndEntryPoints() {
  TestHarness::ScopedTempDir tmp("tme_replace_ctrl_iso");
  const ItemDefinitionStore store = makeBaseStore();
  FakeSession s1, s2;
  s1.viewport = {.floors = {{.z = 7, .bounds = {10, 10, 12, 12}}}};
  s2.viewport = {.floors = {{.z = 7, .bounds = {20, 20, 22, 22}}}};
  Tile *t1 = s1.map.getOrCreateTile(Position{10, 10, 7});
  t1->setGround(makeItem(store, 100));
  t1->addItem(makeItem(store, 200));
  s1.selection.addEntity(SelectionEntry::forGround(Position{10, 10, 7}, 100u));
  s1.selection.addEntity(SelectionEntry::forItem(Position{10, 10, 7}, 0u, 200u));
  s2.map.getOrCreateTile(Position{20, 20, 7})->setGround(makeItem(store, 102));

  ReplaceController ctrl(
      [&](SessionID id) -> ReplaceSessionBinding {
        return id == 1u ? s1.bind(&store)
                        : (id == 2u ? s2.bind(&store) : ReplaceSessionBinding{});
      },
      tmp.path / "replace_rules.toml", tmp.path / "cache", false);

  ctrl.open(1u, /*selection_only=*/true);
  const uint64_t epoch1 = ctrl.getFocusRequestEpoch();
  require(ctrl.isWindowOpen(1u) && !ctrl.isWindowOpen(2u) &&
              ctrl.findSessionState(1u)->scope == ReplaceScope::Selection,
          "open(selection_only=true) failed");
  const std::array<uint16_t, 1> src100{100u};
  ctrl.addRulesWithSources(1u, src100);
  require(ctrl.saveRuleSetAs(1u, "Forest").ok &&
              ctrl.findSessionState(1u)->active_rule_set_name == "Forest" &&
              !ctrl.findSessionState(1u)->rules_dirty &&
              ctrl.findSessionState(1u)->rules_just_saved,
          "saveRuleSetAs failed");

  ctrl.onTabChanged(2u);
  require(ctrl.getActiveSessionId() == std::optional<SessionID>{2u} &&
              !ctrl.isWindowOpen(2u),
          "session 2 must start closed");
  ctrl.open(2u, false);
  require(ctrl.getFocusRequestEpoch() > epoch1 &&
              ctrl.findSessionState(2u)->scope == ReplaceScope::Viewport &&
              ctrl.findSessionState(2u)->rule_model.getRuleCount() == 0u &&
              ctrl.findSessionState(2u)->active_rule_set_name.empty(),
          "session 2 must be isolated from session 1");
  require(ctrl.loadRuleSet(2u, "Forest") &&
              ctrl.findSessionState(2u)->rule_model.getRuleCount() == 1u &&
              !ctrl.validateRuleSetName("Forest").ok &&
              ctrl.renameRuleSet("Forest", "Woods").ok &&
              ctrl.findSessionState(1u)->active_rule_set_name == "Woods" &&
              ctrl.findSessionState(2u)->active_rule_set_name == "Woods" &&
              ctrl.listRuleSetNames() == std::vector<std::string>{"Woods"},
          "load/rename/validate rule set failed");

  // D12 fix: openForSelectedItems must reset active_rule_set_name BEFORE UI.
  ctrl.openForSelectedItems(1u);
  const auto *st1 = ctrl.findSessionState(1u);
  require(st1->active_rule_set_name.empty() && st1->scope == ReplaceScope::Selection &&
              st1->rule_model.getRuleCount() == 2u && st1->rules_dirty &&
              !st1->rules_just_saved && ctrl.deleteRuleSet("Woods").ok &&
              ctrl.listRuleSetNames().empty() &&
              ctrl.findSessionState(2u)->active_rule_set_name.empty(),
          "openForSelectedItems D12 / deleteRuleSet failed");

  // Live Selection tab refresh while dialog remains open.
  s1.map.getOrCreateTile(Position{11, 10, 7})->setGround(makeItem(store, 102));
  s1.selection.clear(); s1.selection.addEntity(SelectionEntry::forGround(Position{11, 10, 7}, 102u));
  ctrl.onSelectionChanged(1u); ctrl.processFrame();
  require(st1->selection_items == std::vector<uint16_t>{102u} && !st1->selection_items_dirty,
          "processFrame must refresh selection_items after onSelectionChanged while open");
  s1.selection.clear(); ctrl.onSelectionChanged(1u); ctrl.processFrame();
  require(st1->selection_items.empty() && !st1->selection_items_dirty,
          "clearing selection while open must clear selection_items");
  std::cout << "[PASS] SessionID isolation, entry points & rule CRUD\n";
}

void testSessionDestroyedDuringMultiStepPlan() {
  TestHarness::ScopedTempDir tmp("tme_replace_ctrl_destroy");
  const ItemDefinitionStore store = makeBaseStore();
  auto s1 = std::make_unique<FakeSession>(512, 512);
  populate16Chunks(s1->map, store);

  bool confirm_called = false;
  ReplaceController ctrl(
      [&](SessionID id) { return (id == 1u && s1) ? s1->bind(&store) : ReplaceSessionBinding{}; },
      tmp.path / "rules.toml", tmp.path / "cache", false);
  ctrl.setOnConfirmExecuteRequested([&](SessionID, std::string, std::string) { confirm_called = true; });
  ctrl.open(1u);
  ctrl.setScope(1u, ReplaceScope::AllMap);
  setControllerRules(ctrl, 1u, {RuleGroup{.sources = {100}, .targets = {{101, 100}}}});
  require(ctrl.requestExecute(1u) && ctrl.isPlanRunning(), "plan must start");
  ctrl.processFrame(std::chrono::microseconds(0));
  require(ctrl.isPlanRunning(), "0us step must leave plan running");
  ctrl.onSessionDestroyed(1u); s1.reset();
  ctrl.processFrame(std::chrono::milliseconds(20));
  require(!ctrl.isPlanRunning() && !ctrl.hasPendingConfirmation() &&
              !confirm_called && ctrl.findSessionState(1u) == nullptr,
          "onSessionDestroyed must cancel active plan cleanly with zero UB");
  std::cout << "[PASS] Safe onSessionDestroyed during active multi-step plan\n";
}
void testStalePlanDetectionOnMapMutation() {
  TestHarness::ScopedTempDir tmp("tme_replace_ctrl_stale");
  const ItemDefinitionStore store = makeBaseStore();
  FakeSession s1;
  s1.map.getOrCreateTile(Position{10, 10, 7})->setGround(makeItem(store, 100));
  std::string confirm_msg; SessionID confirm_sid = 0u;
  auto ctrl = makeSingleCtrl(s1, store, tmp.path);
  ctrl.setOnConfirmExecuteRequested([&](SessionID sid, std::string, std::string msg) {
    confirm_sid = sid; confirm_msg = std::move(msg);
  });
  ctrl.open(1u); ctrl.setScope(1u, ReplaceScope::AllMap);
  setControllerRules(ctrl, 1u, {RuleGroup{.sources = {100}, .targets = {{101, 100}}}});

  require(ctrl.requestExecute(1u), "requestExecute failed");
  ctrl.processFrame();
  require(ctrl.hasPendingConfirmation() && confirm_sid == 1u &&
              confirm_msg.find("Up to 1 item(s) can be replaced:") != std::string::npos &&
              confirm_msg.find("Rule 1: 1 hit(s)") != std::string::npos,
          "Redux confirmation summary mismatch");
  ++s1.map_mutation_epoch;
  const auto stale_res1 = ctrl.confirmPendingExecute();
  const auto stale_notice1 = ReplacePlanCoordinator::formatApplyNotice(stale_res1);
  require(stale_res1.status == ReplaceApplyStatus::StalePlan &&
              !ctrl.hasPendingConfirmation() &&
              s1.map.getTile(Position{10, 10, 7})->getGround()->getServerId() == 100u &&
              !s1.history.canUndo() &&
              stale_notice1.level == ApplyNoticeLevel::Warning &&
              stale_notice1.message.find("Map changed") != std::string::npos,
          "epoch bump must trigger StalePlan + Warning notice");
  require(ctrl.requestExecute(1u), "second requestExecute failed");
  ctrl.processFrame(); s1.map.markChanged();
  const auto stale_res2 = ctrl.confirmPendingExecute();
  const auto stale_notice2 = ReplacePlanCoordinator::formatApplyNotice(stale_res2);
  require(stale_res2.status == ReplaceApplyStatus::StalePlan &&
              s1.map.getTile(Position{10, 10, 7})->getGround()->getServerId() == 100u &&
              stale_notice2.level == ApplyNoticeLevel::Warning &&
              stale_notice2.message.find("Map changed") != std::string::npos,
          "ChunkedMap revision change must trigger StalePlan");
  std::cout << "[PASS] StalePlan detection on map mutation\n";
}
void testP04NonDestructiveLivePreviewAndBitExactCommit() {
  TestHarness::ScopedTempDir tmp("tme_replace_ctrl_p04");
  const ItemDefinitionStore store = makeBaseStore();
  FakeSession s1;
  s1.viewport = {.floors = {{.z = 7, .bounds = {10, 10, 17, 17}}}};
  for (int32_t y = 10; y <= 17; ++y)
    for (int32_t x = 10; x <= 17; ++x) {
      Tile *t = s1.map.getOrCreateTile(Position{x, y, 7});
      t->setGround(makeItem(store, 100));
      t->addItem(makeItem(store, 200));
    }
  s1.map.getOrCreateTile(Position{40, 40, 7})->setGround(makeItem(store, 100));
  const uint32_t rev_before = s1.map.getRevision();
  const auto tiles_before = snapshotRegion(s1.map, 10, 10, 17, 17, 7);

  auto ctrl = makeSingleCtrl(s1, store, tmp.path);
  ctrl.open(1u); ctrl.setScope(1u, ReplaceScope::AllMap);
  setControllerRules(ctrl, 1u, {
      RuleGroup{.sources = {100}, .targets = {{101, 33}, {102, 34}, {103, 33}}},
      RuleGroup{.sources = {200}, .targets = {{201, 45}, {202, 25}}},
  });
  ctrl.setLivePreviewEnabled(1u, true); ctrl.processFrame();
  const ReplacePreviewSnapshot *snap1 = ctrl.getActivePreviewSnapshot();
  require(snap1 && snap1->enabled && !snap1->empty() && snap1->tile_overrides != nullptr &&
              snap1->total_affected_tiles > 0u && snap1->seed != 0ULL &&
              s1.map.getRevision() == rev_before &&
              snapshotRegion(s1.map, 10, 10, 17, 17, 7) == tiles_before && !s1.history.canUndo(),
          "P04 CRITICAL: Live Preview must populate snapshot without mutating map");

  const uint64_t seed1 = snap1->seed;
  const auto preview1 = snapshotPreviewRegion(s1.map, *snap1, 10, 10, 17, 17, 7);
  const uint64_t seed2 = ctrl.rerollPreviewSeed(1u);
  require(seed2 != 0ULL && seed2 != seed1, "rerollPreviewSeed must change seed");
  ctrl.processFrame();
  const ReplacePreviewSnapshot *snap2 = ctrl.getActivePreviewSnapshot();
  const auto preview2 =
      snap2 ? snapshotPreviewRegion(s1.map, *snap2, 10, 10, 17, 17, 7)
            : std::vector<TileSnapshotIds>{};
  require(snap2 && snap2->seed == seed2 && !snap2->empty() && snap2->tile_overrides != nullptr &&
              preview2 != preview1 &&
              s1.map.getRevision() == rev_before &&
              snapshotRegion(s1.map, 10, 10, 17, 17, 7) == tiles_before && !s1.history.canUndo(),
          "P04 CRITICAL: rerollPreviewSeed must update preview without mutating map");

  require(ctrl.requestExecute(1u), "requestExecute failed");
  ctrl.processFrame();
  require(ctrl.confirmPendingExecute().status == ReplaceApplyStatus::Ok &&
              s1.map.getRevision() != rev_before && s1.history.canUndo(),
          "confirmPendingExecute failed");

  require(snapshotRegion(s1.map, 10, 10, 17, 17, 7) == preview2,
          "P04 bit-for-bit parity mismatch between preview and committed map");
  std::cout << "[PASS] P04 Non-Destructive Live Preview & bit-exact commit\n";
}
void testP01TelemetryAndPostExecuteStatus() {
  TestHarness::ScopedTempDir tmp("tme_replace_ctrl_p01");
  const ItemDefinitionStore store = makeBaseStore();
  FakeSession s1;
  s1.viewport = {.floors = {{.z = 7, .bounds = {10, 10, 12, 12}}}};
  s1.map.getOrCreateTile(Position{10, 10, 7})->setGround(makeItem(store, 100));
  s1.map.getOrCreateTile(Position{11, 10, 7})->setGround(makeItem(store, 100));
  s1.map.getOrCreateTile(Position{30, 30, 7})->setGround(makeItem(store, 100));

  MapEditor::Services::UserFeedback::FeedbackService feedback;
  auto ctrl = makeSingleCtrl(s1, store, tmp.path);
  ctrl.setFeedbackSink(&feedback);
  ctrl.open(1u);
  ctrl.setScope(1u, ReplaceScope::Viewport);
  setControllerRules(ctrl, 1u, {
      RuleGroup{.sources = {100}, .targets = {{200, 100}}},
      RuleGroup{.sources = {100}, .targets = {{101, 100}}},
  });

  const auto &diag = ctrl.findSessionState(1u)->row_telemetry;
  require(diag.size() == 2u &&
              hasFlag(diag[0].flags, RuleDiagnosticFlags::GroundMismatch) &&
              hasFlag(diag[0].flags, RuleDiagnosticFlags::DuplicateSource) &&
              hasFlag(diag[0].flags, RuleDiagnosticFlags::ShadowedSource) &&
              hasFlag(diag[1].flags, RuleDiagnosticFlags::DuplicateSource),
          "P01 static diagnostics ([DUP]/[SHADOW]/[!GND]) missing");

  const uint32_t rev0 = s1.map.getRevision();
  ctrl.processFrame();
  require(!ctrl.findSessionState(1u)->row_telemetry[1].hits_known,
          "P01 Viewport auto dry-run must respect default debounce");
  std::this_thread::sleep_for(ReplaceController::kDefaultDryRunDebounce +
                              std::chrono::milliseconds(15));
  ctrl.processFrame();
  const auto &vp_tel = ctrl.findSessionState(1u)->row_telemetry;
  require(vp_tel[0].hits_known && vp_tel[0].potential_hits == 0u &&
              vp_tel[1].hits_known && vp_tel[1].potential_hits == 2u &&
              s1.map.getRevision() == rev0,
          "P01 Viewport auto dry-run counts mismatch");

  ctrl.setScope(1u, ReplaceScope::AllMap);
  ctrl.processFrame();
  require(!ctrl.findSessionState(1u)->row_telemetry[1].hits_known,
          "P01 AllMap must NEVER run auto dry-run");
  ctrl.triggerManualDryRunCount(1u);
  require(ctrl.findSessionState(1u)->row_telemetry[1].hits_known &&
              ctrl.findSessionState(1u)->row_telemetry[1].potential_hits == 3u,
          "P01 manual dry-run must count all 3 AllMap hits");

  require(ctrl.requestExecute(1u), "execute failed");
  ctrl.processFrame();
  const auto ok_res = ctrl.confirmPendingExecute();
  const auto ok_notice = ReplacePlanCoordinator::formatApplyNotice(ok_res);
  require(ok_res.status == ReplaceApplyStatus::Ok &&
              ok_notice.level == ApplyNoticeLevel::Success &&
              ok_notice.message.find("Ctrl+Z to undo") != std::string::npos,
          "P01 Success notice missing");
  require(feedback.activeStatus().has_value() &&
              feedback.activeStatus()->summary.find("Ctrl+Z to undo") !=
                  std::string::npos &&
              ctrl.findSessionState(1u)->banner_message.find("Ctrl+Z to undo") !=
                  std::string::npos,
          "P01 Success notice must propagate to FeedbackSink and inline banner");

  feedback.clearStatus();
  require(ctrl.requestExecute(1u), "0-hit execute failed");
  ctrl.processFrame();
  require(!ctrl.hasPendingConfirmation(),
          "P01 0-hit execute must not open confirmation");
  require(ctrl.findSessionState(1u)->banner_message.find("No items matching") !=
                  std::string::npos &&
              feedback.activeStatus().has_value() &&
              feedback.activeStatus()->summary.find("No items matching") !=
                  std::string::npos,
          "P01 0-hit execute must surface NoMatches feedback");

  ctrl.setLivePreviewEnabled(1u, true);
  const uint64_t seed = ctrl.findSessionState(1u)->preview_seed;
  Position miss_pos{50, 50, 7};
  for (int32_t x = 50; x < 200; ++x)
    if (ReplacePlanService::rollPositionHash(seed, Position{x, 50, 7}, 0ULL) > 1) {
      miss_pos = Position{x, 50, 7}; break;
    }
  s1.map.getOrCreateTile(miss_pos)->setGround(makeItem(store, 103));
  setControllerRules(ctrl, 1u, {RuleGroup{.sources = {103}, .targets = {{102, 1}}}});
  require(ctrl.requestExecute(1u), "missed-roll execute failed");
  ctrl.processFrame();
  const bool had_pending = ctrl.hasPendingConfirmation();
  const auto miss_res = ctrl.confirmPendingExecute();
  const auto miss_notice = ReplacePlanCoordinator::formatApplyNotice(miss_res);
  require(had_pending && miss_res.status == ReplaceApplyStatus::EmptyPlan &&
              miss_notice.level == ApplyNoticeLevel::Info &&
              miss_notice.message.find("0 items changed") != std::string::npos,
          "P01 missed-roll Info notice missing");
  std::cout << "[PASS] P01 Live diagnostics, debounced dry-run & status feedback\n";
}
void testP08OklabHybridUnifiedSmartSuggestions() {
  TestHarness::ScopedTempDir tmp("tme_replace_ctrl_p08");
  auto sprites = std::make_shared<MockSpriteSource>();
  sprites->setSprite(1u, makeSolidSprite(45u, 165u, 45u));
  sprites->setSprite(2u, makeSolidSprite(55u, 175u, 50u));
  sprites->setSprite(3u, makeSolidSprite(230u, 35u, 25u));
  auto makeL = [](uint8_t r, uint8_t g, uint8_t b) {
    return makeSprite(32u, 32u, [=](int x, int y) {
      return ((x < 10 && y < 30) || (y >= 22 && x < 28)) ? std::array<uint8_t, 4>{r, g, b, 255u} : std::array<uint8_t, 4>{0u, 0u, 0u, 0u};
    });
  };
  sprites->setSprite(4u, makeL(210u, 40u, 40u));
  sprites->setSprite(5u, makeL(40u, 210u, 220u));
  sprites->setSprite(6u, makeSprite(32u, 32u, [](int x, int y) {
    return (x >= 12 && x < 20 && y >= 4 && y < 28) ? std::array<uint8_t, 4>{205u, 45u, 45u, 255u} : std::array<uint8_t, 4>{0u, 0u, 0u, 0u};
  }));
  ItemDefinitionStore store;
  auto mk = [](uint16_t id, ItemGroup g, uint32_t spr, ItemFlag fl, const char *name) {
    ItemType t = makeItemType(id, g, spr, fl); t.name = name; return t;
  };
  store.setItems({mk(301, ItemGroup::Ground, 1u, ItemFlag::None, "grass tile"), mk(302, ItemGroup::Ground, 2u, ItemFlag::None, "lush grass"),
                  mk(303, ItemGroup::Ground, 3u, ItemFlag::None, "lava floor"), mk(304, ItemGroup::None, 4u, ItemFlag::Pickupable, "ruby sword"),
                  mk(305, ItemGroup::None, 5u, ItemFlag::Pickupable, "ice sword"), mk(306, ItemGroup::None, 6u, ItemFlag::Pickupable, "ruby vial"),
                  mk(307, ItemGroup::None, 4u, ItemFlag::Unpassable, "red rock")});

  FakeSession s1;
  auto ctrl = makeSingleCtrl(s1, store, tmp.path, sprites);
  ctrl.open(1u); ctrl.selectSuggestionSourceItem(1u, 301u); waitUntilVisualReady(ctrl, 1u);
  const auto *st = ctrl.findSessionState(1u); const auto &sug = st->suggestions;
  auto findMatch = [](const std::vector<SimilarItemMatch> &v, uint16_t id) -> const SimilarItemMatch * {
    const auto it = std::find_if(v.begin(), v.end(), [id](const auto &m) { return m.item_id == id; });
    return it != v.end() ? &(*it) : nullptr;
  };
  require(std::abs(st->oklab_tuning.min_score - static_cast<float>(kDefaultOklabMinScore)) < 1e-6f &&
              st->oklab_tuning.sort_mode == OklabSortMode::Color &&
              sug.populated &&
              sug.oklab_hybrid.size() >= 2u && sug.oklab_hybrid.front().item_id == 302u &&
              sug.oklab_hybrid.front().has_breakdown && sug.oklab_hybrid[0].score > sug.oklab_hybrid[1].score + 0.30f,
          "P08 default min_score=15% + Sort::Color + has_breakdown=true failed");

  OklabTuningParams strict_min = st->oklab_tuning; strict_min.min_score = 0.65f;
  ctrl.setOklabTuningParams(1u, strict_min);
  require(!sug.oklab_hybrid.empty() &&
              sug.oklab_hybrid.front().item_id == 302u && !findMatch(sug.oklab_hybrid, 303u),
          "setOklabTuningParams must live-update OKLab suggestions");

  ctrl.setOklabTuningParams(1u, OklabTuningParams{}); ctrl.selectSuggestionSourceItem(1u, 304u);
  const auto *m307_def = findMatch(sug.oklab_hybrid, 307u);
  require(!sug.oklab_hybrid.empty() &&
              (!m307_def || m307_def->affinity_multiplier < 0.95f) &&
              std::all_of(sug.oklab_hybrid.begin(), sug.oklab_hybrid.end(),
                          [](const auto &m) { return m.has_breakdown; }),
          "All Visual V2 results must expose has_breakdown=true and default cross-class penalty");

  // Stage-2 sort_mode / rerank_gate_ratio / badge_metric live re-ranking updates cleanly.
  OklabTuningParams s2 = st->oklab_tuning; s2.sort_mode = OklabSortMode::BestMatch;
  ctrl.setOklabTuningParams(1u, s2);
  require(!sug.oklab_hybrid.empty() && sug.last_rerank_gate_count >= 1u &&
              std::abs(sug.oklab_hybrid.front().score - sug.oklab_hybrid.front().match_score) < 1e-5f,
          "Stage-2 sort_mode=BestMatch must rank by match_score");
  s2.sort_mode = OklabSortMode::Color; ctrl.setOklabTuningParams(1u, s2);
  require(!sug.oklab_hybrid.empty() && sug.last_rerank_gate_count >= 1u,
          "Stage-2 sort_mode=Color must preserve gate and results");
  s2.rerank_gate_ratio = 0.90f; ctrl.setOklabTuningParams(1u, s2);
  const size_t gate90 = sug.last_rerank_gate_count;
  s2.rerank_gate_ratio = 0.45f; ctrl.setOklabTuningParams(1u, s2);
  require(gate90 >= 1u && gate90 <= sug.last_rerank_gate_count,
          "Stage-2 rerank_gate_ratio must update last_rerank_gate_count monotonically");
  s2.badge_metric = OklabBadgeMetric::OverallMatch; ctrl.setOklabTuningParams(1u, s2);
  require(std::all_of(sug.oklab_hybrid.begin(), sug.oklab_hybrid.end(),
                      [](const auto &m) { return std::abs(m.score - m.match_score) < 1e-5f; }),
          "Stage-2 badge_metric=OverallMatch must show match_score");
  s2.sort_mode = OklabSortMode::Shape; s2.badge_metric = OklabBadgeMetric::ActiveSort;
  ctrl.setOklabTuningParams(1u, s2);
  require(findMatch(sug.oklab_hybrid, 305u) != nullptr,
          "Stage-2 sort_mode=Shape must retain identical L-shape 305");

  // Stage-1 class_affinity_strength=0.0 (Pure Visual) and hard_filter trigger fresh retrieval.
  OklabTuningParams pure_visual{}; pure_visual.class_affinity_strength = 0.0f;
  ctrl.setOklabTuningParams(1u, pure_visual);
  const auto *m307_pure = findMatch(sug.oklab_hybrid, 307u);
  require(m307_pure != nullptr && m307_pure->affinity_multiplier >= 0.99f,
          "class_affinity_strength=0.0 (Pure Visual) must recompute Stage-1 with 1.0x cross-class affinity");
  OklabTuningParams filtered{}; filtered.hard_filter = SuggestionFilterMode::Exact;
  ctrl.setOklabTuningParams(1u, filtered);
  require(findMatch(sug.oklab_hybrid, 305u) != nullptr &&
              findMatch(sug.oklab_hybrid, 307u) == nullptr,
          "hard_filter=Exact must filter cross-flag item 307 while keeping Pickupable 305");
  std::cout << "[PASS] P08 Unified OKLab V2 Stage-1/Stage-2 caching, breakdown & live tuning\n";
}

void testP09CancelActivePlanWarmCacheAndClientUnloadedCleanup() {
  TestHarness::ScopedTempDir tmp("tme_replace_ctrl_p09");
  const ItemDefinitionStore store = makeBaseStore();
  auto sprites = std::make_shared<MockSpriteSource>();
  for (uint32_t i = 1u; i <= 6u; ++i)
    sprites->setSprite(i, makeSolidSprite(static_cast<uint8_t>(i * 30u), 100u, 150u));

  FakeSession s1(512, 512);
  populate16Chunks(s1.map, store);

  auto ctrl = makeSingleCtrl(s1, store, tmp.path, sprites, nullptr, true);
  ctrl.open(1u); ctrl.setScope(1u, ReplaceScope::AllMap);
  setControllerRules(ctrl, 1u, {RuleGroup{.sources = {100}, .targets = {{101, 100}}}});
  require(ctrl.requestExecute(1u), "requestExecute failed");
  ctrl.processFrame(std::chrono::microseconds(0));
  require(ctrl.isPlanRunning(), "expected running plan");
  ctrl.cancelActivePlan();
  require(ctrl.getPlanState() == ReplacePlanState::Cancelled &&
              !ctrl.isPlanRunning() && !ctrl.hasPendingConfirmation(),
          "P09 cancelActivePlan must transition to Cancelled");
  waitUntilVisualReady(ctrl, 1u);

  sprites->state().uncached_calls.store(0u);
  auto warm_ctrl = makeSingleCtrl(s1, store, tmp.path, sprites, nullptr, true);
  warm_ctrl.open(1u); waitUntilVisualReady(warm_ctrl, 1u);
  require(warm_ctrl.getVisualIndexingProgress().finished &&
              warm_ctrl.getVisualIndexingProgress().loaded_from_cache &&
              sprites->state().uncached_calls.load() == 0u,
          "P09 warm cache start must load off-thread with zero sprite decodes");

  sprites->state().decode_delay = std::chrono::milliseconds(3);
  sprites->state().fingerprint = 0x1122334455667788ULL;
  auto unload_ctrl = makeSingleCtrl(s1, store, tmp.path, sprites, nullptr, false);
  unload_ctrl.open(1u); unload_ctrl.processFrame(); unload_ctrl.onClientUnloaded();
  require(!unload_ctrl.getVisualSimilarityService().isBackgroundIndexing() &&
              !unload_ctrl.getVisualIndexingProgress().finished,
          "P09 onClientUnloaded must stop background indexing cleanly");
  std::cout << "[PASS] P09 cancelActivePlan, warm cache & onClientUnloaded cleanup\n";
}

struct P10Brushes { GroundBrush *grass = nullptr; GroundBrush *dirt = nullptr; WallBrush *wall_b = nullptr; };
P10Brushes registerP10Brushes(BrushRegistry &reg) {
  auto grass = std::make_unique<GroundBrush>("grass", 100, reg);
  grass->setZOrder(10); grass->addGroundItem(100, 100);
  GroundBrush *grass_ptr = grass.get(); reg.addBrush(std::move(grass));
  auto dirt = std::make_unique<GroundBrush>("dirt", 101, reg);
  dirt->setZOrder(20); dirt->addGroundItem(101, 100);
  BorderBlock b; b.setTemplateId(1);
  constexpr std::array<EdgeType, 12> kEdges = {
      EdgeType::N, EdgeType::E, EdgeType::S, EdgeType::W,
      EdgeType::CNW, EdgeType::CNE, EdgeType::CSW, EdgeType::CSE,
      EdgeType::DNW, EdgeType::DNE, EdgeType::DSW, EdgeType::DSE};
  for (size_t i = 0; i < kEdges.size(); ++i) b.addItem(kEdges[i], static_cast<uint32_t>(500u + i), 100);
  reg.registerBorderTemplate(1, b); dirt->addBorderRule({.block = b, .outer = true});
  GroundBrush *dirt_ptr = dirt.get(); reg.addBrush(std::move(dirt));
  auto wa = std::make_unique<WallBrush>("wall_a", 250, reg);
  wa->addWallItem(WallAlign::Horizontal, 250, 100);
  DoorNode dn; dn.items = {251}; dn.type = DoorType::Quest;
  wa->addDoorItem(WallAlign::Horizontal, dn); reg.addBrush(std::move(wa));
  auto wb = std::make_unique<WallBrush>("wall_b", 260, reg);
  wb->addWallItem(WallAlign::Horizontal, 260, 100);
  WallBrush *wb_ptr = wb.get(); reg.addBrush(std::move(wb));
  return {grass_ptr, dirt_ptr, wb_ptr};
}

void testP10RunAutoMatchAndPostBorderizeSingleUndo() {
  TestHarness::ScopedTempDir tmp("tme_replace_ctrl_p10");
  const ItemDefinitionStore store = makeBaseStore();
  BrushRegistry registry;
  const P10Brushes br = registerP10Brushes(registry);

  FakeSession s1;
  s1.viewport = {.floors = {{.z = 7, .bounds = {10, 10, 10, 10}}}};
  const auto grass_bid = registry.getBrushId(br.grass);
  for (int32_t x = 9; x <= 11; ++x)
    for (int32_t y = 9; y <= 11; ++y) {
      auto g = makeItem(store, 100); g->setOwnerBrushId(grass_bid);
      s1.map.getOrCreateTile(Position{x, y, 7})->setGround(std::move(g));
    }

  bool feedback_called = false, feedback_warn = false;
  auto ctrl = makeSingleCtrl(s1, store, tmp.path, nullptr, &registry);
  ctrl.setOnAutoMatchFeedback([&](std::string, std::string, bool w) {
    feedback_called = true; feedback_warn = w;
  });

  ctrl.open(1u);
  const std::array<uint16_t, 1> door_src{251u};
  ctrl.addRulesWithSources(1u, door_src);
  ctrl.setAutoMatchOptions(1u, AutoMatchOptions{.strict_door_matching = true});
  const AutoMatchReport strict_rep = ctrl.runAutoMatch(1u, *br.wall_b);
  require(strict_rep.matched_rules == 0u && strict_rep.hasWarnings() &&
              strict_rep.diagnostics.front().kind == AutoMatchDiagnosticKind::MissingDoorType &&
              feedback_called && feedback_warn,
          "P10 strict_door_matching MissingDoorType diagnostic missing");
  setControllerRules(ctrl, 1u, {RuleGroup{.sources = {100}}});
  require(ctrl.runAutoMatch(1u, *br.dirt).matched_rules == 1u &&
              ctrl.findSessionState(1u)->rule_model.getRule(0)->targets[0].id == 101u,
          "P10 runAutoMatch grass->dirt failed");
  ctrl.setScope(1u, ReplaceScope::Viewport); ctrl.setPostBorderize(1u, true);
  require(ctrl.requestExecute(1u), "post_borderize execute failed");
  ctrl.processFrame();
  const auto res = ctrl.confirmPendingExecute();
  const auto res_notice = ReplacePlanCoordinator::formatApplyNotice(res);
  require(res.status == ReplaceApplyStatus::Ok && res.post_borderize_applied &&
              s1.history.canUndo() && s1.last_notified_positions.size() >= 5u &&
              res_notice.level == ApplyNoticeLevel::Success &&
              res_notice.message.find("borders re-aligned") != std::string::npos,
          "P10 post_borderize single-undo apply failed");

  auto countBorders = [&]() {
    size_t n = 0;
    for (int32_t x = 9; x <= 11; ++x)
      for (int32_t y = 9; y <= 11; ++y)
        if (!(x == 10 && y == 10))
          if (const Tile *nb = s1.map.getTile(Position{x, y, 7}); nb && nb->getItemCount() > 0u) ++n;
    return n;
  };
  require(countBorders() >= 4u && !s1.history.undo(&s1.map, &store).empty() &&
              !s1.history.canUndo() &&
              s1.map.getTile(Position{10, 10, 7})->getGround()->getServerId() == 100u &&
              countBorders() == 0u,
          "P10 single Undo must revert ground and all neighbor borders");
  std::cout << "[PASS] P10 runAutoMatch diagnostics & post_borderize single Undo\n";
}

void testAppSettingsReplaceToolRoundTrip() {
  TestHarness::ScopedTempDir tmp("tme_replace_app_settings");
  const auto cfg_path = tmp.path / "config.toml";
  AppSettings saved;
  require(saved.replaceTool.window_width == 1400.0f && saved.replaceTool.window_height == 850.0f &&
              saved.replaceTool.show_similarity_scores && saved.replaceTool.library_hide_empty_items &&
              !saved.replaceTool.library_related_collapsed &&
              saved.replaceTool.oklab_sort_mode == 1 && saved.replaceTool.oklab_hard_filter == 0 &&
              saved.replaceTool.oklab_badge_metric == 0 && !saved.replaceTool.strict_door_matching,
          "ReplaceToolSettings defaults mismatch");
  saved.replaceTool = {.window_width = 1280.0f, .window_height = 720.0f, .library_tile_size = 48,
                       .library_grid_spacing = 6, .library_show_labels = true, .library_show_brush_indicator = false,
                       .library_hide_empty_items = false, .library_related_collapsed = true,
                       .rule_icon_size = 64, .rule_show_labels = true, .suggestions_tile_size = 48,
                       .suggestions_grid_spacing = 2, .suggestions_show_labels = true, .suggestions_show_brush_indicator = false,
                       .show_similarity_scores = false, .oklab_sort_mode = 3,
                       .oklab_hard_filter = 1, .oklab_badge_metric = 1, .strict_door_matching = true};
  { ConfigService cfg; cfg.setConfigPath(cfg_path); saved.saveToConfig(cfg); require(cfg.save(), "ConfigService::save failed"); }
  {
    ConfigService cfg; cfg.setConfigPath(cfg_path); require(cfg.load(), "ConfigService::load failed");
    AppSettings loaded; loaded.loadFromConfig(cfg); const auto &r = loaded.replaceTool;
    require(r.window_width == 1280.0f && r.window_height == 720.0f && r.library_tile_size == 48 && r.library_grid_spacing == 6 &&
                r.library_show_labels && !r.library_show_brush_indicator &&
                !r.library_hide_empty_items && r.library_related_collapsed && r.rule_icon_size == 64 && r.rule_show_labels &&
                r.suggestions_tile_size == 48 && r.suggestions_grid_spacing == 2 && r.suggestions_show_labels &&
                !r.suggestions_show_brush_indicator && !r.show_similarity_scores &&
                r.oklab_sort_mode == 3 && r.oklab_hard_filter == 1 && r.oklab_badge_metric == 1 && r.strict_door_matching,
            "ReplaceToolSettings round-trip mismatch");
  }
  ConfigService cfg; cfg.setConfigPath(tmp.path / "clamped.toml");
  cfg.set("replace_tool.window_width", 100.0); cfg.set("replace_tool.window_height", std::numeric_limits<double>::quiet_NaN());
  cfg.set("replace_tool.oklab_sort_mode", -5);
  cfg.set("replace_tool.oklab_hard_filter", 9); cfg.set("replace_tool.oklab_badge_metric", 4); cfg.set("replace_tool.library_tile_size", 777);
  AppSettings c; c.loadFromConfig(cfg);
  require(c.replaceTool.window_width == ReplaceToolSettings::MIN_WINDOW_WIDTH &&
              c.replaceTool.window_height == ReplaceToolSettings::DEFAULT_WINDOW_HEIGHT &&
              c.replaceTool.oklab_sort_mode == 1 &&
              c.replaceTool.oklab_hard_filter == 0 && c.replaceTool.oklab_badge_metric == 0 && c.replaceTool.library_tile_size == 32,
          "ReplaceToolSettings clamping failed");
  ConfigService legacy; legacy.setConfigPath(tmp.path / "legacy.toml");
  legacy.set("replace_tool.oklab_filter_mode", 2);
  legacy.set("replace_tool.oklab_sort_mode", 0);
  AppSettings mig; mig.loadFromConfig(legacy);
  require(mig.replaceTool.oklab_hard_filter == 2 &&
              mig.replaceTool.oklab_sort_mode == 1,
          "Legacy v1 oklab_filter_mode/oklab_sort_mode migration failed");
  ConfigService v2_best; v2_best.setConfigPath(tmp.path / "v2_best.toml");
  AppSettings explicit_best; explicit_best.replaceTool.oklab_sort_mode = 0; explicit_best.saveToConfig(v2_best);
  AppSettings v2_loaded; v2_loaded.loadFromConfig(v2_best);
  require(v2_loaded.replaceTool.oklab_sort_mode == 0,
          "Schema v2 explicit BestMatch(0) choice must persist verbatim");
  std::cout << "[PASS] AppSettings [replace_tool] round-trip, clamping & migration\n";
}

void testTimeSlicedCancelLeavesCleanMapCleanAndBusyRunnerWarning() {
  using namespace MapEditor::Core::UserFeedback;
  TestHarness::ScopedTempDir tmp("tme_replace_ctrl_ts_cancel");
  const ItemDefinitionStore store = makeBaseStore();
  FakeSession s1(256, 256);

  // Populate > kTimeSlicedTileThreshold (2000) tiles so confirmPendingExecute
  // uses startTimeSlicedTask.
  constexpr int32_t kCols = 64;
  constexpr int32_t kRows = 33; // 2112 tiles
  for (int32_t y = 0; y < kRows; ++y) {
    for (int32_t x = 0; x < kCols; ++x) {
      s1.map.getOrCreateTile(Position{x, y, 7})->setGround(makeItem(store, 100));
    }
  }

  int dirty_mutated_calls = 0;
  int visual_rollback_calls = 0;
  size_t rolled_back_positions = 0u;
  ReplaceController ctrl(
      [&](SessionID id) -> ReplaceSessionBinding {
        if (id != 1u) return {};
        auto b = s1.bind(&store);
        b.notify_tiles_mutated = [&](std::span<const Position>) {
          ++dirty_mutated_calls;
        };
        b.notify_tiles_visual_rollback =
            [&](std::span<const Position> positions) {
              ++visual_rollback_calls;
              rolled_back_positions += positions.size();
            };
        return b;
      },
      tmp.path / "rules.toml", tmp.path / "cache", false);

  Services::UserFeedback::FeedbackService feedback;
  ctrl.setFeedbackSink(&feedback);
  ctrl.open(1u);
  ctrl.setScope(1u, ReplaceScope::AllMap);
  setControllerRules(ctrl, 1u,
                     {RuleGroup{.sources = {100}, .targets = {{101, 100}}}});
  require(ctrl.requestExecute(1u), "requestExecute failed");
  for (int i = 0; i < 64 && ctrl.isPlanRunning(); ++i) {
    ctrl.processFrame(std::chrono::milliseconds(50));
  }
  require(ctrl.hasPendingConfirmation(),
          "Expected pending confirmation for >2000 tile plan");

  // 1) Busy runner must preserve pending plan and post a Warning via IFeedbackSink
  struct BusyRunner final : IOperationRunner {
    bool isRunning() const noexcept override { return true; }
    bool isBlockingUi() const noexcept override { return true; }
    std::optional<uint64_t> getLockedSessionId() const noexcept override {
      return std::nullopt;
    }
    bool startAsync(AsyncOperationSpec) override { return false; }
    bool startTimeSlicedTask(TimeSlicedJobSpec) override { return false; }
    void requestCancel() noexcept override {}
  } busy_runner;
  ctrl.setOperationRunner(&busy_runner);
  const auto busy_res = ctrl.confirmPendingExecute();
  require(busy_res.status == ReplaceApplyStatus::InvalidContext &&
              ctrl.hasPendingConfirmation(),
          "Busy runner rejection must not silently consume pending plan");
  const auto busy_status = feedback.activeStatus();
  require(busy_status.has_value() && busy_status->severity == Severity::Warning,
          "Busy runner rejection must post a Warning via IFeedbackSink");

  // 2) Step once (mutating tiles), then cancel -> rollback uses visual-only callback
  struct NullReporter final : IProgressReporter {
    void report(float, std::string_view, std::string_view) override {}
    void setIndeterminate(std::string_view) override {}
    bool isCancelled() const noexcept override { return cancelled; }
    bool cancelled = false;
  };
  struct StepOnceCancelRunner final : IOperationRunner {
    bool isRunning() const noexcept override { return false; }
    bool isBlockingUi() const noexcept override { return false; }
    std::optional<uint64_t> getLockedSessionId() const noexcept override {
      return std::nullopt;
    }
    bool startAsync(AsyncOperationSpec) override { return false; }
    bool startTimeSlicedTask(TimeSlicedJobSpec spec) override {
      NullReporter rep;
      if (!spec.task || !spec.task->begin(rep)) return false;
      (void)spec.task->step(std::chrono::nanoseconds(0), rep);
      rep.cancelled = true;
      spec.task->cancel();
      if (spec.on_complete) {
        spec.on_complete(JobState::Cancelled, {}, {});
      }
      return true;
    }
    void requestCancel() noexcept override {}
  } cancel_runner;
  ctrl.setOperationRunner(&cancel_runner);
  feedback.clearStatus();

  const auto cancel_start = ctrl.confirmPendingExecute();
  require(cancel_start.status == ReplaceApplyStatus::Ok,
          "Expected time-sliced cancel runner to start");
  require(dirty_mutated_calls == 0 && visual_rollback_calls > 0 &&
              rolled_back_positions > 0u && !s1.history.canUndo(),
          "Cancelled Replace must notify visual rollback without dirtying clean map");
  require(s1.map.getTile(Position{0, 0, 7})->getGround()->getServerId() == 100u,
          "Cancelled Replace must roll back mutated ground tile");
  const auto cancel_status = feedback.activeStatus();
  require(cancel_status.has_value() &&
              cancel_status->summary.find("rolled back") != std::string::npos,
          "Cancelled Replace must report rollback status");
  std::cout << "[PASS] Time-sliced Replace cancel keeps clean map clean & busy warning\n";
}
} // namespace
int main() {
  try {
    testSessionIsolationAndRuleCrudAndEntryPoints(); testSessionDestroyedDuringMultiStepPlan();
    testStalePlanDetectionOnMapMutation(); testP04NonDestructiveLivePreviewAndBitExactCommit();
    testP01TelemetryAndPostExecuteStatus(); testP08OklabHybridUnifiedSmartSuggestions();
    testP09CancelActivePlanWarmCacheAndClientUnloadedCleanup(); testP10RunAutoMatchAndPostBorderizeSingleUndo();
    testAppSettingsReplaceToolRoundTrip();
    testTimeSlicedCancelLeavesCleanMapCleanAndBusyRunnerWarning();
    MapEditor::Tests::MapScopeBrushes::runAll();
    MapEditor::Tests::ReplaceCrossClient::runAll();
    MapEditor::Tests::ReplaceControllerEdgeCases::runAll();
    std::cout << "ALL ReplaceControllerTests PASSED\n";
    return 0;
  } catch (const std::exception &e) { std::cerr << "ReplaceControllerTests FAILED: " << e.what() << "\n"; return 1; }
}
