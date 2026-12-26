#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Data/WallNode.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Controllers/ReplaceController.h"
#include "Core/INotificationSink.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Replace/ReplaceTypes.h"
#include "Domain/Tile.h"
#include "IO/ISpriteSource.h"
#include "Services/AppSettings.h"
#include "Services/ConfigService.h"
#include "Services/Replace/ReplacePlanService.h"
#include "Services/Selection/SelectionService.h"
#include "Tests/TestTempDir.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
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
using namespace MapEditor::Services;
using namespace MapEditor::Services::Replace;
using namespace MapEditor::Services::Selection;

void require(bool cond, const std::string &msg) {
  if (!cond) throw std::runtime_error(msg);
}

class RecordingNotificationSink final : public INotificationSink {
public:
  struct Toast { NotificationLevel level; std::string message; };
  void notify(NotificationLevel level, std::string_view message, int) override {
    toasts.push_back({level, std::string(message)});
  }
  void clear() noexcept { toasts.clear(); }
  [[nodiscard]] bool has(NotificationLevel level, std::string_view sub) const {
    return std::any_of(toasts.begin(), toasts.end(), [&](const Toast &t) {
      return t.level == level && t.message.find(sub) != std::string::npos;
    });
  }
  std::vector<Toast> toasts;
};

class MockSpriteSource final : public IO::ISpriteSource {
public:
  struct State {
    std::unordered_map<uint32_t, IO::DecodedSprite> sprites;
    std::atomic<size_t> uncached_calls{0u};
    uint64_t fingerprint = 0x55AA12349876CAFEULL;
    uint32_t max_id = 0u;
    std::chrono::microseconds decode_delay{0};
  };
  explicit MockSpriteSource(std::shared_ptr<State> s = nullptr)
      : state_(s ? std::move(s) : std::make_shared<State>()) {}
  State &state() noexcept { return *state_; }
  void setSprite(uint32_t id, IO::DecodedSprite spr) { state_->sprites[id] = std::move(spr); state_->max_id = std::max(state_->max_id, id); }
  uint32_t getSpriteCount() const override { return state_->max_id; }
  uint32_t getSignature() const override { return 0x42424242u; }
  bool isTransparent() const override { return true; }
  uint64_t getContentFingerprint() const noexcept override { return state_->fingerprint; }
  std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t id) const override {
    const auto it = state_->sprites.find(id);
    return it == state_->sprites.end() ? std::pair<uint16_t, uint16_t>{32u, 32u} : std::pair<uint16_t, uint16_t>{it->second.width, it->second.height};
  }
  std::optional<IO::DecodedSprite> loadDecodedSprite(uint32_t id) override { return fetch(id); }
  std::optional<IO::DecodedSprite> loadDecodedSpriteUncached(uint32_t id) override { state_->uncached_calls.fetch_add(1u, std::memory_order_relaxed); return fetch(id); }
  std::unique_ptr<IO::ISpriteSource> createThreadLocalReader() const override { return std::make_unique<MockSpriteSource>(state_); }
private:
  std::optional<IO::DecodedSprite> fetch(uint32_t id) const {
    if (state_->decode_delay.count() > 0) std::this_thread::sleep_for(state_->decode_delay);
    const auto it = state_->sprites.find(id);
    return it == state_->sprites.end() ? std::nullopt : std::optional<IO::DecodedSprite>(it->second);
  }
  std::shared_ptr<State> state_;
};

IO::DecodedSprite makeSprite(uint16_t w, uint16_t h, const std::function<std::array<uint8_t, 4>(int, int)> &fn) {
  IO::DecodedSprite s{w, h, std::vector<uint8_t>(static_cast<size_t>(w) * h * 4u, 0u)};
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const auto px = fn(x, y); const size_t off = (static_cast<size_t>(y) * w + static_cast<size_t>(x)) * 4u;
      for (size_t c = 0; c < 4u; ++c) s.rgba_data[off + c] = px[c];
    }
  return s;
}
IO::DecodedSprite makeSolidSprite(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255u) {
  return makeSprite(32u, 32u, [=](int, int) { return std::array<uint8_t, 4>{r, g, b, a}; });
}
ItemType makeType(uint16_t id, ItemGroup group = ItemGroup::None, uint32_t spr = 0u,
                  ItemFlag flags = ItemFlag::None, int8_t top_order = 0) {
  ItemType t; t.server_id = id; t.client_id = id + 1000u; t.group = group; t.flags = flags; t.always_on_top_order = top_order;
  if (spr != 0u) t.sprite_ids = {spr};
  return t;
}

ItemDefinitionStore makeBaseStore() {
  ItemDefinitionStore store;
  std::vector<ItemType> items = {
      makeType(100, ItemGroup::Ground, 1u), makeType(101, ItemGroup::Ground, 2u),
      makeType(102, ItemGroup::Ground, 3u), makeType(103, ItemGroup::Ground, 1u),
      makeType(200, ItemGroup::None, 4u),   makeType(201, ItemGroup::None, 5u),
      makeType(202, ItemGroup::None, 6u),   makeType(250, ItemGroup::None, 4u),
      makeType(251, ItemGroup::None, 4u),   makeType(260, ItemGroup::None, 5u)};
  for (uint16_t bid = 500; bid <= 513; ++bid)
    items.push_back(makeType(bid, ItemGroup::None, 2u, ItemFlag::AlwaysOnBottom, 1));
  store.setItems(std::move(items));
  return store;
}
std::unique_ptr<Item> makeItem(const ItemDefinitionStore &store, uint16_t id) {
  auto item = std::make_unique<Item>(id, 1);
  if (const ItemType *t = store.getItemTypeByServerId(id)) {
    item->setType(t); item->setClientId(t->client_id);
  }
  return item;
}
struct FakeSession {
  ChunkedMap map; HistoryManager history; SelectionService selection;
  uint64_t map_mutation_epoch = 1; ViewportRegion viewport{};
  std::vector<Position> last_notified_positions;
  FakeSession(uint16_t w = 256, uint16_t h = 256) { map.createNew(w, h, 1098); }
  ReplaceSessionBinding bind(const ItemDefinitionStore *store,
                             std::shared_ptr<IO::ISpriteSource> sprites = nullptr,
                             BrushRegistry *registry = nullptr) {
    return {.map = &map, .item_store = store, .sprite_source = std::move(sprites),
            .history = &history, .selection = &selection, .brush_registry = registry,
            .catalog_epoch = 1, .brush_epoch = 1, .map_mutation_epoch = map_mutation_epoch,
            .build_viewport_region = [this]() { return viewport; },
            .notify_tiles_mutated = [this](std::span<const Position> p) {
              last_notified_positions.assign(p.begin(), p.end());
            }};
  }
};

ReplaceController makeSingleCtrl(FakeSession &s, const ItemDefinitionStore &store,
                                 INotificationSink &sink, const std::filesystem::path &dir,
                                 std::shared_ptr<IO::ISpriteSource> sprites = nullptr,
                                 BrushRegistry *reg = nullptr, bool disk_cache = false) {
  return ReplaceController(
      [&s, &store, sprites = std::move(sprites), reg](SessionID id) {
        return id == 1u ? s.bind(&store, sprites, reg) : ReplaceSessionBinding{};
      },
      &sink, dir / "rules.toml", dir / "visual_cache", disk_cache);
}

void populate16Chunks(ChunkedMap &map, const ItemDefinitionStore &store) {
  for (int32_t cx = 0; cx < 4; ++cx)
    for (int32_t cy = 0; cy < 4; ++cy)
      map.getOrCreateTile(Position{cx * 32 + 3, cy * 32 + 3, 7})
          ->setGround(makeItem(store, 100));
}

void waitUntilVisualReady(ReplaceController &ctrl, SessionID sid) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (!ctrl.isVisualIndexReady(sid) && std::chrono::steady_clock::now() < deadline) {
    ctrl.processFrame();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  ctrl.processFrame();
  require(ctrl.isVisualIndexReady(sid), "visual index did not finish in time");
}

struct TileSnapshotIds {
  uint32_t ground_id = 0;
  std::vector<uint32_t> stack_ids;
  bool operator==(const TileSnapshotIds &) const = default;
};

std::vector<TileSnapshotIds> snapshotRegion(const ChunkedMap &map, int32_t x0,
                                            int32_t y0, int32_t x1, int32_t y1, int16_t z) {
  std::vector<TileSnapshotIds> out;
  for (int32_t y = y0; y <= y1; ++y)
    for (int32_t x = x0; x <= x1; ++x) {
      TileSnapshotIds ts;
      if (const Tile *t = map.getTile(Position{x, y, z})) {
        if (const Item *g = t->getGround()) ts.ground_id = g->getServerId();
        for (const auto &it : t->getItems())
          if (it) ts.stack_ids.push_back(it->getServerId());
      }
      out.push_back(std::move(ts));
    }
  return out;
}

void testSessionIsolationAndRuleCrudAndEntryPoints() {
  TestHarness::ScopedTempDir tmp("tme_replace_ctrl_iso");
  const ItemDefinitionStore store = makeBaseStore();
  FakeSession s1, s2;
  s1.viewport = {.floors = {{.z = 7, .bounds = {10, 10, 12, 12}}}};
  s2.viewport = {.floors = {{.z = 7, .bounds = {20, 20, 22, 22}}}};
  Tile *t1 = s1.map.getOrCreateTile(Position{10, 10, 7});
  t1->setGround(makeItem(store, 100));
  t1->addItem(makeItem(store, 200));
  s1.selection.selectGround(&s1.map, Position{10, 10, 7});
  s1.selection.selectItem(&s1.map, Position{10, 10, 7}, 0);
  s2.map.getOrCreateTile(Position{20, 20, 7})->setGround(makeItem(store, 102));

  NullNotificationSink sink;
  ReplaceController ctrl(
      [&](SessionID id) -> ReplaceSessionBinding {
        return id == 1u ? s1.bind(&store)
                        : (id == 2u ? s2.bind(&store) : ReplaceSessionBinding{});
      },
      &sink, tmp.path / "replace_rules.toml", tmp.path / "cache", false);

  ctrl.open(1u, /*selection_only=*/true);
  const uint64_t epoch1 = ctrl.getFocusRequestEpoch();
  require(ctrl.isWindowOpen(1u) && !ctrl.isWindowOpen(2u) &&
              ctrl.findSessionState(1u)->scope == ReplaceScope::Selection,
          "open(selection_only=true) failed");
  ctrl.getRuleModelMut(1u).addRuleWithSource(100u);
  ctrl.notifyRulesMutated(1u);
  require(ctrl.saveRuleSetAs(1u, "Forest").ok &&
              ctrl.findSessionState(1u)->active_rule_set_name == "Forest" &&
              !ctrl.findSessionState(1u)->rules_dirty &&
              ctrl.findSessionState(1u)->rules_just_saved,
          "saveRuleSetAs failed");

  ctrl.onTabChanged(2u);
  require(!ctrl.isActiveWindowOpen(), "session 2 must start closed");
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
  s1.selection.clear(); s1.selection.selectGround(&s1.map, Position{11, 10, 7});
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

  NullNotificationSink sink;
  bool confirm_called = false;
  ReplaceController ctrl(
      [&](SessionID id) { return (id == 1u && s1) ? s1->bind(&store) : ReplaceSessionBinding{}; },
      &sink, tmp.path / "rules.toml", tmp.path / "cache", false);
  ctrl.setOnConfirmExecuteRequested([&](std::string, std::string) { confirm_called = true; });
  ctrl.open(1u);
  ctrl.setScope(1u, ReplaceScope::AllMap);
  ctrl.getRuleModelMut(1u).setRules({RuleGroup{.sources = {100}, .targets = {{101, 100}}}});
  ctrl.notifyRulesMutated(1u);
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
  RecordingNotificationSink sink; std::string confirm_msg;
  auto ctrl = makeSingleCtrl(s1, store, sink, tmp.path);
  ctrl.setOnConfirmExecuteRequested([&](std::string, std::string msg) { confirm_msg = std::move(msg); });
  ctrl.open(1u); ctrl.setScope(1u, ReplaceScope::AllMap);
  ctrl.getRuleModelMut(1u).setRules({RuleGroup{.sources = {100}, .targets = {{101, 100}}}});
  ctrl.notifyRulesMutated(1u);

  require(ctrl.requestExecute(1u), "requestExecute failed");
  ctrl.processFrame();
  require(ctrl.hasPendingConfirmation() &&
              confirm_msg.find("Up to 1 item(s) can be replaced:") != std::string::npos &&
              confirm_msg.find("Rule 1: 1 hit(s)") != std::string::npos,
          "Redux confirmation summary mismatch");
  ++s1.map_mutation_epoch;
  require(ctrl.confirmPendingExecute().status == ReplaceApplyStatus::StalePlan &&
              !ctrl.hasPendingConfirmation() &&
              s1.map.getTile(Position{10, 10, 7})->getGround()->getServerId() == 100u &&
              !s1.history.canUndo() && sink.has(NotificationLevel::Warning, "Map changed"),
          "epoch bump must trigger StalePlan + Warning toast");
  sink.clear();
  require(ctrl.requestExecute(1u), "second requestExecute failed");
  ctrl.processFrame(); s1.map.markChanged();
  require(ctrl.confirmPendingExecute().status == ReplaceApplyStatus::StalePlan &&
              s1.map.getTile(Position{10, 10, 7})->getGround()->getServerId() == 100u &&
              sink.has(NotificationLevel::Warning, "Map changed"),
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

  RecordingNotificationSink sink;
  auto ctrl = makeSingleCtrl(s1, store, sink, tmp.path);
  ctrl.open(1u); ctrl.setScope(1u, ReplaceScope::AllMap);
  ctrl.getRuleModelMut(1u).setRules({
      RuleGroup{.sources = {100}, .targets = {{101, 33}, {102, 34}, {103, 33}}},
      RuleGroup{.sources = {200}, .targets = {{201, 45}, {202, 25}}},
  });
  ctrl.notifyRulesMutated(1u);
  ctrl.setLivePreviewEnabled(1u, true); ctrl.processFrame();
  const ReplacePreviewSnapshot *snap1 = ctrl.getActivePreviewSnapshot();
  require(snap1 && snap1->enabled && !snap1->empty() && snap1->seed != 0ULL &&
              s1.map.getRevision() == rev_before &&
              snapshotRegion(s1.map, 10, 10, 17, 17, 7) == tiles_before && !s1.history.canUndo(),
          "P04 CRITICAL: Live Preview must populate snapshot without mutating map");

  const uint64_t seed1 = snap1->seed; const auto ops1 = snap1->ops;
  const uint64_t seed2 = ctrl.rerollPreviewSeed(1u);
  require(seed2 != 0ULL && seed2 != seed1, "rerollPreviewSeed must change seed");
  ctrl.processFrame();
  const ReplacePreviewSnapshot *snap2 = ctrl.getActivePreviewSnapshot();
  require(snap2 && snap2->seed == seed2 && !snap2->empty() && snap2->ops != ops1 &&
              s1.map.getRevision() == rev_before &&
              snapshotRegion(s1.map, 10, 10, 17, 17, 7) == tiles_before && !s1.history.canUndo(),
          "P04 CRITICAL: rerollPreviewSeed must update preview without mutating map");

  const auto expected_ops = snap2->ops;
  require(ctrl.requestExecute(1u), "requestExecute failed");
  ctrl.processFrame();
  require(ctrl.confirmPendingExecute().status == ReplaceApplyStatus::Ok &&
              s1.map.getRevision() != rev_before && s1.history.canUndo(),
          "confirmPendingExecute failed");

  std::unordered_map<uint64_t, uint16_t> want_ground, want_stack;
  for (const auto &op : expected_ops)
    (op.is_ground ? want_ground : want_stack)[op.pos.pack()] = op.target_id;
  for (int32_t y = 10; y <= 17; ++y)
    for (int32_t x = 10; x <= 17; ++x) {
      const Position p{x, y, 7};
      const Tile *t = s1.map.getTile(p);
      const uint16_t wg = want_ground.contains(p.pack()) ? want_ground[p.pack()] : 100u;
      const uint16_t ws = want_stack.contains(p.pack()) ? want_stack[p.pack()] : 200u;
      require(t && t->getGround()->getServerId() == wg &&
                  t->getItem(0)->getServerId() == ws,
              "P04 bit-for-bit parity mismatch between preview and committed map");
    }
  std::cout << "[PASS] P04 Non-Destructive Live Preview & bit-exact commit\n";
}
void testP01TelemetryAndPostExecuteToasts() {
  TestHarness::ScopedTempDir tmp("tme_replace_ctrl_p01");
  const ItemDefinitionStore store = makeBaseStore();
  FakeSession s1;
  s1.viewport = {.floors = {{.z = 7, .bounds = {10, 10, 12, 12}}}};
  s1.map.getOrCreateTile(Position{10, 10, 7})->setGround(makeItem(store, 100));
  s1.map.getOrCreateTile(Position{11, 10, 7})->setGround(makeItem(store, 100));
  s1.map.getOrCreateTile(Position{30, 30, 7})->setGround(makeItem(store, 100));

  RecordingNotificationSink sink;
  auto ctrl = makeSingleCtrl(s1, store, sink, tmp.path);
  ctrl.setDryRunDebounce(std::chrono::milliseconds(0));
  ctrl.open(1u);
  ctrl.setScope(1u, ReplaceScope::Viewport);
  ctrl.getRuleModelMut(1u).setRules({
      RuleGroup{.sources = {100}, .targets = {{200, 100}}},
      RuleGroup{.sources = {100}, .targets = {{101, 100}}},
  });
  ctrl.notifyRulesMutated(1u);

  const auto &diag = ctrl.findSessionState(1u)->row_telemetry;
  require(diag.size() == 2u &&
              hasFlag(diag[0].flags, RuleDiagnosticFlags::GroundMismatch) &&
              hasFlag(diag[0].flags, RuleDiagnosticFlags::DuplicateSource) &&
              hasFlag(diag[0].flags, RuleDiagnosticFlags::ShadowedSource) &&
              hasFlag(diag[1].flags, RuleDiagnosticFlags::DuplicateSource),
          "P01 static diagnostics ([DUP]/[SHADOW]/[!GND]) missing");

  const uint32_t rev0 = s1.map.getRevision();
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

  sink.clear();
  require(ctrl.requestExecute(1u), "execute failed");
  ctrl.processFrame();
  require(ctrl.confirmPendingExecute().status == ReplaceApplyStatus::Ok &&
              sink.has(NotificationLevel::Success, "Ctrl+Z to undo"),
          "P01 Success toast missing");

  sink.clear();
  require(ctrl.requestExecute(1u), "0-hit execute failed");
  ctrl.processFrame();
  require(!ctrl.hasPendingConfirmation() &&
              sink.has(NotificationLevel::Info, "No items matching"),
          "P01 0-hit Info toast missing");

  sink.clear();
  ctrl.setLivePreviewEnabled(1u, true);
  const uint64_t seed = ctrl.findSessionState(1u)->preview_seed;
  Position miss_pos{50, 50, 7};
  for (int32_t x = 50; x < 200; ++x)
    if (ReplacePlanService::rollPositionHash(seed, Position{x, 50, 7}, 0ULL) > 1) {
      miss_pos = Position{x, 50, 7}; break;
    }
  s1.map.getOrCreateTile(miss_pos)->setGround(makeItem(store, 103));
  ctrl.getRuleModelMut(1u).setRules({RuleGroup{.sources = {103}, .targets = {{102, 1}}}});
  ctrl.notifyRulesMutated(1u);
  require(ctrl.requestExecute(1u), "missed-roll execute failed");
  ctrl.processFrame();
  require(ctrl.hasPendingConfirmation() &&
              ctrl.confirmPendingExecute().status == ReplaceApplyStatus::EmptyPlan &&
              sink.has(NotificationLevel::Info, "0 items changed"),
          "P01 missed-roll Info toast missing");
  std::cout << "[PASS] P01 Live diagnostics, debounced dry-run & toasts\n";
}
void testP08OklabHybridFourthTabIndependentFromClassic() {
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
    ItemType t = makeType(id, g, spr, fl); t.name = name; return t;
  };
  store.setItems({mk(301, ItemGroup::Ground, 1u, ItemFlag::None, "grass tile"), mk(302, ItemGroup::Ground, 2u, ItemFlag::None, "lush grass"),
                  mk(303, ItemGroup::Ground, 3u, ItemFlag::None, "lava floor"), mk(304, ItemGroup::None, 4u, ItemFlag::Pickupable, "ruby sword"),
                  mk(305, ItemGroup::None, 5u, ItemFlag::Pickupable, "ice sword"), mk(306, ItemGroup::None, 6u, ItemFlag::Pickupable, "ruby vial"),
                  mk(307, ItemGroup::None, 4u, ItemFlag::Unpassable, "red rock")});

  FakeSession s1; NullNotificationSink sink;
  auto ctrl = makeSingleCtrl(s1, store, sink, tmp.path, sprites);
  ctrl.open(1u); ctrl.selectSuggestionSourceItem(1u, 301u); waitUntilVisualReady(ctrl, 1u);
  const auto *st = ctrl.findSessionState(1u); const auto &sug = st->suggestions;
  auto findMatch = [](const std::vector<SimilarItemMatch> &v, uint16_t id) -> const SimilarItemMatch * {
    const auto it = std::find_if(v.begin(), v.end(), [id](const auto &m) { return m.item_id == id; });
    return it != v.end() ? &(*it) : nullptr;
  };
  require(std::abs(st->oklab_tuning.min_score - static_cast<float>(kDefaultOklabMinScore)) < 1e-6f &&
              sug.populated && findMatch(sug.classic_none, 303u) != nullptr && !sug.classic_none.front().has_breakdown &&
              sug.oklab_hybrid.size() >= 2u && sug.oklab_hybrid.front().item_id == 302u &&
              sug.oklab_hybrid.front().has_breakdown && sug.oklab_hybrid[0].score > sug.oklab_hybrid[1].score + 0.30f,
          "P08 default min_score=15% + has_breakdown=true on 4th tab vs Classic failed");

  const auto classic_snap = sug.classic_none;
  OklabTuningParams strict_min = st->oklab_tuning; strict_min.min_score = 0.65f;
  ctrl.setOklabTuningParams(1u, strict_min);
  require(sug.classic_none == classic_snap && !sug.oklab_hybrid.empty() &&
              sug.oklab_hybrid.front().item_id == 302u && !findMatch(sug.oklab_hybrid, 303u),
          "setOklabTuningParams must live-update 4th tab without recomputing classic tabs");

  ctrl.setOklabTuningParams(1u, OklabTuningParams{}); ctrl.selectSuggestionSourceItem(1u, 304u);
  const auto classic_304 = sug.classic_none;
  const uint64_t s1_base = ctrl.getVisualSimilarityService().getStage1ComputeCount();
  require(!sug.oklab_hybrid.empty() && std::all_of(sug.oklab_hybrid.begin(), sug.oklab_hybrid.end(),
                                                   [](const auto &m) { return m.has_breakdown; }),
          "All 4th-tab Visual V2 results must expose has_breakdown=true");

  // Stage-2 sort_mode / rerank_gate_ratio / badge_metric edits MUST hit Stage-1 cache!
  OklabTuningParams s2 = st->oklab_tuning; s2.sort_mode = OklabSortMode::Color;
  ctrl.setOklabTuningParams(1u, s2);
  require(ctrl.getVisualSimilarityService().getStage1ComputeCount() == s1_base &&
              sug.classic_none == classic_304 && !sug.oklab_hybrid.empty(),
          "Stage-2 sort_mode=Color must NOT recompute Stage-1 or classic tabs");
  s2.rerank_gate_ratio = 0.45f; ctrl.setOklabTuningParams(1u, s2);
  require(ctrl.getVisualSimilarityService().getStage1ComputeCount() == s1_base,
          "Stage-2 rerank_gate_ratio must NOT recompute Stage-1");
  s2.badge_metric = OklabBadgeMetric::OverallMatch; ctrl.setOklabTuningParams(1u, s2);
  require(ctrl.getVisualSimilarityService().getStage1ComputeCount() == s1_base &&
              std::all_of(sug.oklab_hybrid.begin(), sug.oklab_hybrid.end(),
                          [](const auto &m) { return std::abs(m.score - m.match_score) < 1e-5f; }),
          "Stage-2 badge_metric=OverallMatch must hit cache and show match_score");
  s2.sort_mode = OklabSortMode::Shape; s2.badge_metric = OklabBadgeMetric::ActiveSort;
  ctrl.setOklabTuningParams(1u, s2);
  require(ctrl.getVisualSimilarityService().getStage1ComputeCount() == s1_base &&
              findMatch(sug.oklab_hybrid, 305u) != nullptr,
          "Stage-2 sort_mode=Shape must hit cache and retain identical L-shape 305");

  // Stage-1 match_mode / class_affinity_strength / hard_filter trigger fresh retrieval.
  ctrl.setOklabTuningParams(1u, makeDefaultOklabTuningParams(OklabMatchMode::PureVisual));
  const auto *m307_pure = findMatch(sug.oklab_hybrid, 307u);
  require(ctrl.getVisualSimilarityService().getStage1ComputeCount() == s1_base + 1u &&
              m307_pure != nullptr && m307_pure->affinity_multiplier >= 0.99f,
          "PureVisual (affinity=0) must recompute Stage-1 with 1.0x cross-class affinity");
  OklabTuningParams filtered{}; filtered.hard_filter = SuggestionFilterMode::Exact;
  ctrl.setOklabTuningParams(1u, filtered);
  require(ctrl.getVisualSimilarityService().getStage1ComputeCount() == s1_base + 2u &&
              sug.classic_none == classic_304 && findMatch(sug.oklab_hybrid, 305u) != nullptr &&
              findMatch(sug.oklab_hybrid, 307u) == nullptr,
          "hard_filter=Exact must filter cross-flag item 307 while keeping Pickupable 305");
  std::cout << "[PASS] P08 Visual V2 Stage-1/Stage-2 caching, breakdown & live tuning\n";
}

void testP09CancelActivePlanWarmCacheAndClientUnloadedCleanup() {
  TestHarness::ScopedTempDir tmp("tme_replace_ctrl_p09");
  const ItemDefinitionStore store = makeBaseStore();
  auto sprites = std::make_shared<MockSpriteSource>();
  for (uint32_t i = 1u; i <= 6u; ++i)
    sprites->setSprite(i, makeSolidSprite(static_cast<uint8_t>(i * 30u), 100u, 150u));

  FakeSession s1(512, 512);
  populate16Chunks(s1.map, store);

  NullNotificationSink sink;
  auto ctrl = makeSingleCtrl(s1, store, sink, tmp.path, sprites, nullptr, true);
  ctrl.open(1u); ctrl.setScope(1u, ReplaceScope::AllMap);
  ctrl.getRuleModelMut(1u).setRules({RuleGroup{.sources = {100}, .targets = {{101, 100}}}});
  ctrl.notifyRulesMutated(1u);
  require(ctrl.requestExecute(1u), "requestExecute failed");
  ctrl.processFrame(std::chrono::microseconds(0));
  require(ctrl.isPlanRunning(), "expected running plan");
  ctrl.cancelActivePlan();
  require(ctrl.getPlanState() == ReplacePlanState::Cancelled &&
              !ctrl.isPlanRunning() && !ctrl.hasPendingConfirmation(),
          "P09 cancelActivePlan must transition to Cancelled");
  waitUntilVisualReady(ctrl, 1u);

  sprites->state().uncached_calls.store(0u);
  auto warm_ctrl = makeSingleCtrl(s1, store, sink, tmp.path, sprites, nullptr, true);
  warm_ctrl.open(1u); warm_ctrl.processFrame();
  require(warm_ctrl.isVisualIndexReady(1u) &&
              warm_ctrl.getVisualIndexingProgress().loaded_from_cache &&
              sprites->state().uncached_calls.load() == 0u,
          "P09 warm cache start must load with zero sprite decodes");

  sprites->state().decode_delay = std::chrono::milliseconds(3);
  sprites->state().fingerprint = 0x1122334455667788ULL;
  auto unload_ctrl = makeSingleCtrl(s1, store, sink, tmp.path, sprites, nullptr, false);
  unload_ctrl.open(1u); unload_ctrl.processFrame(); unload_ctrl.onClientUnloaded();
  require(!unload_ctrl.isVisualBackgroundIndexing() && !unload_ctrl.isVisualIndexReady(1u),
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
  BorderBlock b; b.setOwnerBrush("dirt"); b.setTemplateId(1);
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

  RecordingNotificationSink sink;
  bool feedback_called = false, feedback_warn = false;
  auto ctrl = makeSingleCtrl(s1, store, sink, tmp.path, nullptr, &registry);
  ctrl.setOnAutoMatchFeedback([&](std::string, std::string, bool w) {
    feedback_called = true; feedback_warn = w;
  });

  ctrl.open(1u); ctrl.getRuleModelMut(1u).addRuleWithSource(251u);
  ctrl.notifyRulesMutated(1u); ctrl.setStrictDoorMatching(1u, true);
  const AutoMatchReport strict_rep = ctrl.runAutoMatch(1u, *br.wall_b);
  require(strict_rep.matched_rules == 0u && strict_rep.hasWarnings() &&
              strict_rep.diagnostics.front().kind == AutoMatchDiagnosticKind::MissingDoorType &&
              feedback_called && feedback_warn,
          "P10 strict_door_matching MissingDoorType diagnostic missing");
  ctrl.getRuleModelMut(1u).setRules({RuleGroup{.sources = {100}}});
  ctrl.notifyRulesMutated(1u);
  require(ctrl.runAutoMatch(1u, *br.dirt).matched_rules == 1u &&
              ctrl.findSessionState(1u)->rule_model.getRule(0)->targets[0].id == 101u,
          "P10 runAutoMatch grass->dirt failed");
  ctrl.setScope(1u, ReplaceScope::Viewport); ctrl.setPostBorderize(1u, true); sink.clear();
  require(ctrl.requestExecute(1u), "post_borderize execute failed");
  ctrl.processFrame();
  const auto res = ctrl.confirmPendingExecute();
  require(res.status == ReplaceApplyStatus::Ok && res.post_borderize_applied &&
              s1.history.entryCount() == 1u && s1.last_notified_positions.size() >= 5u &&
              sink.has(NotificationLevel::Success, "borders re-aligned"),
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
              saved.replaceTool.show_similarity_scores && saved.replaceTool.oklab_match_mode == 0 &&
              saved.replaceTool.oklab_sort_mode == 0 && saved.replaceTool.oklab_hard_filter == 0 &&
              saved.replaceTool.oklab_badge_metric == 0 && !saved.replaceTool.strict_door_matching,
          "ReplaceToolSettings defaults mismatch");
  saved.replaceTool = {.window_width = 1280.0f, .window_height = 720.0f, .library_tile_size = 48,
                       .library_grid_spacing = 6, .library_show_labels = true, .library_show_brush_indicator = false,
                       .rule_icon_size = 64, .rule_show_labels = true, .suggestions_tile_size = 48,
                       .suggestions_grid_spacing = 2, .suggestions_show_labels = true, .suggestions_show_brush_indicator = false,
                       .show_similarity_scores = false, .oklab_match_mode = 2, .oklab_sort_mode = 3,
                       .oklab_hard_filter = 1, .oklab_badge_metric = 1, .strict_door_matching = true};
  { ConfigService cfg; cfg.setConfigPath(cfg_path); saved.saveToConfig(cfg); require(cfg.save(), "ConfigService::save failed"); }
  {
    ConfigService cfg; cfg.setConfigPath(cfg_path); require(cfg.load(), "ConfigService::load failed");
    AppSettings loaded; loaded.loadFromConfig(cfg); const auto &r = loaded.replaceTool;
    require(r.window_width == 1280.0f && r.window_height == 720.0f && r.library_tile_size == 48 && r.library_grid_spacing == 6 &&
                r.library_show_labels && !r.library_show_brush_indicator && r.rule_icon_size == 64 && r.rule_show_labels &&
                r.suggestions_tile_size == 48 && r.suggestions_grid_spacing == 2 && r.suggestions_show_labels &&
                !r.suggestions_show_brush_indicator && !r.show_similarity_scores && r.oklab_match_mode == 2 &&
                r.oklab_sort_mode == 3 && r.oklab_hard_filter == 1 && r.oklab_badge_metric == 1 && r.strict_door_matching,
            "ReplaceToolSettings round-trip mismatch");
  }
  ConfigService cfg; cfg.setConfigPath(tmp.path / "clamped.toml");
  cfg.set("replace_tool.window_width", 100.0); cfg.set("replace_tool.window_height", std::numeric_limits<double>::quiet_NaN());
  cfg.set("replace_tool.oklab_match_mode", 99); cfg.set("replace_tool.oklab_sort_mode", -5);
  cfg.set("replace_tool.oklab_hard_filter", 9); cfg.set("replace_tool.oklab_badge_metric", 4); cfg.set("replace_tool.library_tile_size", 777);
  AppSettings c; c.loadFromConfig(cfg);
  require(c.replaceTool.window_width == ReplaceToolSettings::MIN_WINDOW_WIDTH &&
              c.replaceTool.window_height == ReplaceToolSettings::DEFAULT_WINDOW_HEIGHT &&
              c.replaceTool.oklab_match_mode == 0 && c.replaceTool.oklab_sort_mode == 0 &&
              c.replaceTool.oklab_hard_filter == 0 && c.replaceTool.oklab_badge_metric == 0 && c.replaceTool.library_tile_size == 32,
          "ReplaceToolSettings clamping failed");
  ConfigService legacy; legacy.setConfigPath(tmp.path / "legacy.toml");
  legacy.set("replace_tool.oklab_profile", 3); legacy.set("replace_tool.oklab_filter_mode", 2);
  AppSettings mig; mig.loadFromConfig(legacy);
  require(mig.replaceTool.oklab_match_mode == 1 && mig.replaceTool.oklab_hard_filter == 2,
          "Legacy oklab_profile/oklab_filter_mode migration failed");
  std::cout << "[PASS] AppSettings [replace_tool] round-trip, clamping & migration\n";
}
} // namespace
int main() {
  try {
    testSessionIsolationAndRuleCrudAndEntryPoints(); testSessionDestroyedDuringMultiStepPlan();
    testStalePlanDetectionOnMapMutation(); testP04NonDestructiveLivePreviewAndBitExactCommit();
    testP01TelemetryAndPostExecuteToasts(); testP08OklabHybridFourthTabIndependentFromClassic();
    testP09CancelActivePlanWarmCacheAndClientUnloadedCleanup(); testP10RunAutoMatchAndPostBorderizeSingleUndo();
    testAppSettingsReplaceToolRoundTrip();
    std::cout << "ALL ReplaceControllerTests PASSED\n";
    return 0;
  } catch (const std::exception &e) { std::cerr << "ReplaceControllerTests FAILED: " << e.what() << "\n"; return 1; }
}
