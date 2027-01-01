#include "Application/Coordination/OperationCoordinator.h"
#include "Application/EditorSession.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/GroundBrush.h"
#include "Controllers/ReplaceController.h"
#include "Core/Feedback/IOperationRunner.h"
#include "Core/Jobs/ITimeSlicedTask.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/Creature.h"
#include "Domain/FormatRules.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/MapInstance.h"
#include "Domain/Position.h"
#include "Domain/Replace/ReplaceTypes.h"
#include "Domain/Selection/SelectionEntry.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/MapParityValidatorController.h"
#include "Services/ClientDataService.h"
#include "Services/Feedback/FeedbackService.h"
#include "Services/Map/MapBorderizeService.h"
#include "Services/Map/MapCleanupService.h"
#include "Services/Map/MapParityValidator.h"
#include "Services/Map/SpawnValidatorService.h"
#include "Services/Map/SpawnValidatorTask.h"
#include "Services/MapMergeService.h"
#include "Services/Replace/ReplaceApplyService.h"
#include "Services/Replace/ReplacePlanService.h"
#include "Services/Selection/SelectionService.h"
#include "Tests/TestTempDir.h"
#include "Tests/TestEntry.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace MapEditor;
using namespace AppLogic;
using namespace Brushes;
using namespace Controllers;
using namespace Core::Jobs;
using namespace Core::UserFeedback;
using namespace Domain;
using namespace Domain::History;
using namespace Domain::Replace;
using namespace Services;
using namespace Services::Replace;
using namespace Services::Selection;
using Clock = std::chrono::steady_clock;

void require(bool cond, const std::string &msg) {
  if (!cond) throw std::runtime_error(msg);
}

Clock::time_point msPoint(int64_t ms) {
  return Clock::time_point{std::chrono::milliseconds{ms}};
}

void initCatalog(ClientDataService &cd) {
  cd.setDataSource(ItemDataSource::OTB);
  std::vector<ItemType> items;
  auto add = [&](uint32_t sid, ItemGroup grp, ItemFlag flags = ItemFlag::None) {
    ItemType t;
    t.server_id = sid; t.client_id = sid; t.group = grp; t.flags = flags;
    items.push_back(std::move(t));
  };
  for (uint32_t id : {100u, 101u, 102u, 103u, 104u}) add(id, ItemGroup::Ground);
  add(200, ItemGroup::None, ItemFlag::Moveable);
  add(201, ItemGroup::None, ItemFlag::Unpassable);
  add(204, ItemGroup::Deprecated);
  for (uint32_t bid = 500; bid <= 513; ++bid) add(bid, ItemGroup::None, ItemFlag::AlwaysOnBottom);
  cd.setItems(std::move(items));
}

Tile *putGround(ChunkedMap &map, const ClientDataService &cd, Position pos, uint16_t id = 100u) {
  Tile *t = map.getOrCreateTile(pos);
  t->emplaceGround(id, cd.getItemTypeByServerId(id));
  return t;
}

void registerGroundBrushes(BrushRegistry &reg, ClientDataService &cd) {
  reg.setClientDataService(&cd);
  auto grass = std::make_unique<GroundBrush>("grass", 100, reg);
  grass->setZOrder(10);
  for (uint16_t id : {100u, 102u, 103u, 104u}) grass->addGroundItem(id, 100);
  grass->setRandomize(true);
  reg.addBrush(std::move(grass));

  auto dirt = std::make_unique<GroundBrush>("dirt", 101, reg);
  dirt->setZOrder(20);
  dirt->addGroundItem(101, 100);
  BorderBlock b;
  b.setTemplateId(1);
  constexpr std::array<EdgeType, 12> kEdges = {
      EdgeType::N, EdgeType::E, EdgeType::S, EdgeType::W, EdgeType::CNW, EdgeType::CNE,
      EdgeType::CSW, EdgeType::CSE, EdgeType::DNW, EdgeType::DNE, EdgeType::DSW, EdgeType::DSE};
  for (size_t i = 0; i < kEdges.size(); ++i) b.addItem(kEdges[i], static_cast<uint32_t>(500u + i), 100);
  reg.registerBorderTemplate(1, b);
  dirt->addBorderRule({.block = b, .outer = true});
  reg.addBrush(std::move(dirt));
}

constexpr int kMaxTestTicks = 100'000;

int tickToCompletion(OperationCoordinator &coord) {
  int ticks = 0;
  while (coord.isRunning()) {
    require(++ticks <= kMaxTestTicks,
            "tickToCompletion exceeded maximum tick limit");
    coord.tick();
  }
  return ticks;
}

bool startZeroBudget(OperationCoordinator &coord, std::unique_ptr<ITimeSlicedTask> task, JobState &out) {
  return coord.startTimeSlicedTask({
      .task = std::move(task),
      .frame_budget = std::chrono::microseconds{0},
      .on_complete = [&out](JobState s, const std::string &, const std::vector<std::string> &) { out = s; },
  });
}

struct SyntheticTaskOutcome {
  bool committed = false;
  bool cancelled = false;
  int steps = 0;
};

class SyntheticTrackBTask final : public ITimeSlicedTask {
public:
  SyntheticTrackBTask(int total, bool fail_step2,
                      std::vector<std::string> w = {},
                      SyntheticTaskOutcome *outcome = nullptr)
      : total_(total), fail_step2_(fail_step2), warnings_(std::move(w)),
        outcome_(outcome) {}

  [[nodiscard]] std::string title() const override { return "Synthetic Task"; }
  [[nodiscard]] bool isCancellable() const noexcept override { return true; }
  bool begin(IProgressReporter &r) override { r.report(0.0f, "Begin"); return true; }

  TaskStepStatus step(Duration, IProgressReporter &r) override {
    ++steps_;
    if (outcome_) {
      outcome_->steps = steps_;
    }
    if (fail_step2_ && steps_ == 2) {
      error_ = "Simulated step failure";
      return TaskStepStatus::Failed;
    }
    r.report(static_cast<float>(steps_) / static_cast<float>(total_), "Working");
    return steps_ >= total_ ? TaskStepStatus::Completed : TaskStepStatus::Running;
  }

  void cancel() override {
    if (outcome_) {
      outcome_->cancelled = true;
    }
  }
  void commit() override {
    if (outcome_) {
      outcome_->committed = true;
    }
  }
  [[nodiscard]] std::string error() const override { return error_; }
  [[nodiscard]] std::vector<std::string> warnings() const override { return warnings_; }

private:
  int steps_ = 0;
  int total_ = 3;
  bool fail_step2_ = false;
  std::vector<std::string> warnings_;
  SyntheticTaskOutcome *outcome_ = nullptr;
  std::string error_;
};

void testOperationCoordinatorStartTimeSlicedTaskDeferredOpenAndCancel() {
  std::atomic<int64_t> fake_ms{1000};
  Services::UserFeedback::FeedbackService feedback;
  // Declare observers before coord so they outlive shutdown()->cancel() on unwind.
  SyntheticTaskOutcome outcome1{};
  SyntheticTaskOutcome outcome2{};
  OperationCoordinator coord(std::chrono::milliseconds{150},
                             [&fake_ms]() { return msPoint(fake_ms.load()); });
  coord.setFeedbackSink(&feedback);
  IOperationRunner &runner = coord;

  // 1) 150ms deferred-open timer + completion + warning feedback
  auto task = std::make_unique<SyntheticTrackBTask>(
      3, false, std::vector<std::string>{"non-fatal warning"}, &outcome1);
  JobState final_state = JobState::Idle;
  require(runner.startTimeSlicedTask({
              .task = std::move(task),
              .title = "Custom Title",
              .cancellable = true,
              .session_id = 11u,
              .feedback_source = "UnitTest",
              .on_complete = [&](JobState st, const std::string &,
                                 const std::vector<std::string> &) { final_state = st; },
          }),
          "startTimeSlicedTask must succeed");
  require(runner.isRunning() && !coord.shouldShowProgressModal(),
          "Task must block immediately while keeping modal hidden at t=0ms");
  fake_ms.store(1149);
  require(!coord.shouldShowProgressModal(), "Modal must stay hidden at 149ms");
  fake_ms.store(1150);
  require(coord.shouldShowProgressModal(), "Modal must open at 150ms");

  coord.tick();
  coord.tick();
  require(coord.isRunning(), "Task should still run after 2 ticks");
  coord.tick();
  require(final_state == JobState::Completed && outcome1.committed &&
              !outcome1.cancelled && outcome1.steps == 3 &&
              !runner.isRunning(),
          "Completed Track B task must commit after 3 steps and return to idle");
  require(feedback.frontModal() != nullptr &&
              feedback.frontModal()->title == "Custom Title Warnings",
          "Non-empty warnings must surface through IFeedbackSink");
  feedback.cancelAllPendingModals();

  // 2) Cancel invokes task->cancel() and skips commit()
  auto task2 = std::make_unique<SyntheticTrackBTask>(
      5, false, std::vector<std::string>{}, &outcome2);
  JobState cancel_state = JobState::Idle;
  require(startZeroBudget(coord, std::move(task2), cancel_state),
          "Second startTimeSlicedTask failed");
  coord.tick();
  runner.requestCancel();
  coord.tick();
  require(cancel_state == JobState::Cancelled && outcome2.cancelled &&
              !outcome2.committed && outcome2.steps == 1,
          "Cancel must invoke task->cancel() after step 1 and never commit()");

  // 3) Failure surfaces error alert via IFeedbackSink
  auto task3 = std::make_unique<SyntheticTrackBTask>(4, true);
  JobState fail_state = JobState::Idle;
  require(runner.startTimeSlicedTask({
              .task = std::move(task3), .feedback_source = "FailTest",
              .on_complete = [&](JobState st, const std::string &,
                                 const std::vector<std::string> &) { fail_state = st; },
          }),
          "Third startTimeSlicedTask failed");
  coord.tick();
  coord.tick();
  require(fail_state == JobState::Failed && feedback.frontModal() != nullptr &&
              feedback.frontModal()->message == "Simulated step failure",
          "Failure must post error alert via IFeedbackSink");
  std::cout << "[PASS] OperationCoordinator::startTimeSlicedTask 150ms timer, cancel & feedback\n";
}

void testBorderizeAndRandomizeTasksCompleteAndCancelRollback() {
  ClientDataService cd;
  initCatalog(cd);
  BrushRegistry registry;
  registerGroundBrushes(registry, cd);

  auto buildBorderMap = [&]() {
    ChunkedMap map;
    map.createNew(256, 256, 1098);
    for (int cy = 0; cy < 2; ++cy)
      for (int cx = 0; cx < 2; ++cx)
        for (int dy = -1; dy <= 1; ++dy)
          for (int dx = -1; dx <= 1; ++dx)
            putGround(map, cd, {cx * 32 + 5 + dx, cy * 32 + 5 + dy, 7},
                      (dx == 0 && dy == 0) ? 101u : 100u);
    return map;
  };
  auto countBorders = [](const ChunkedMap &map) {
    size_t n = 0;
    map.forEachTile([&](const Tile *t) { if (t) n += t->getItemCount(); });
    return n;
  };

  // Borderize: cancel mid-way rolls back & invalidates restored positions
  {
    ChunkedMap map = buildBorderMap();
    HistoryManager history;
    OperationCoordinator coord;
    auto res = std::make_shared<MapBorderizeTaskResult>();
    std::vector<Position> invalidated;
    JobState st = JobState::Idle;
    auto task = MapBorderizeService::createBorderizeMapTask({
        .map = &map, .history = &history, .registry = &registry,
        .client_data = &cd, .result = res,
        .on_positions_invalidated = [&](std::span<const Position> p) {
          invalidated.insert(invalidated.end(), p.begin(), p.end());
        },
    });
    require(startZeroBudget(coord, std::move(task), st),
            "Borderize task failed to start");
    coord.tick();
    require(coord.isRunning() && countBorders(map) > 0u,
            "First borderize slice must mutate chunk 0");
    coord.requestCancel();
    coord.tick();
    require(st == JobState::Cancelled && countBorders(map) == 0u &&
                !history.canUndo() && !invalidated.empty() &&
                !res->restored_positions.empty(),
            "Cancelled borderize must rollback all tiles & invalidate restored positions");
  }

  // Borderize: complete across slices + single Undo
  {
    ChunkedMap map = buildBorderMap();
    HistoryManager history;
    OperationCoordinator coord;
    auto res = std::make_shared<MapBorderizeTaskResult>();
    JobState st = JobState::Idle;
    require(startZeroBudget(
                coord,
                MapBorderizeService::createBorderizeMapTask({
                    .map = &map, .history = &history, .registry = &registry,
                    .client_data = &cd, .result = res}),
                st),
            "Borderize complete task failed to start");
    const int ticks = tickToCompletion(coord);
    require(ticks >= 4 && st == JobState::Completed && res->mutated_tiles >= 16u &&
                countBorders(map) >= 16u && history.canUndo(),
            "Chunked borderize must complete across >=4 ticks with single undo");
    require(!history.undo(&map, &cd.getItemDefinitionStore()).empty() &&
                countBorders(map) == 0u && !history.canUndo(),
            "Single Undo must revert chunked borderize");
  }

  // Randomize: cancel rollback + complete + single Undo
  {
    ChunkedMap map;
    map.createNew(256, 256, 1098);
    std::vector<Position> positions;
    for (int cy = 0; cy < 2; ++cy)
      for (int cx = 0; cx < 2; ++cx)
        for (int i = 0; i < 12; ++i) {
          Position p{cx * 32 + 2 + i, cy * 32 + 2, 7};
          putGround(map, cd, p, 100u);
          positions.push_back(p);
        }
    auto countNon100 = [&]() {
      size_t n = 0;
      for (const auto &p : positions) {
        if (const Tile *t = map.getTile(p);
            t && t->hasGround() && t->getGround()->getServerId() != 100u) ++n;
      }
      return n;
    };

    HistoryManager history;
    std::vector<Position> restored;
    JobState st = JobState::Idle;
    OperationCoordinator coord;
    registry.getRng().seed(1337u);
    require(startZeroBudget(
                coord,
                MapBorderizeService::createRandomizeMapTask({
                    .map = &map, .history = &history, .registry = &registry,
                    .client_data = &cd,
                    .on_positions_invalidated = [&](std::span<const Position> p) {
                      restored.insert(restored.end(), p.begin(), p.end());
                    }}),
                st),
            "Randomize cancel task failed to start");
    coord.tick();
    require(coord.isRunning() && countNon100() > 0u,
            "First randomize slice must mutate chunk 0");
    coord.requestCancel();
    coord.tick();
    require(st == JobState::Cancelled && countNon100() == 0u &&
                !history.canUndo() && !restored.empty(),
            "Cancelled randomize must rollback every ground tile & invalidate");

    auto res = std::make_shared<MapBorderizeTaskResult>();
    registry.getRng().seed(1337u);
    require(startZeroBudget(
                coord,
                MapBorderizeService::createRandomizeMapTask({
                    .map = &map, .history = &history, .registry = &registry,
                    .client_data = &cd, .result = res}),
                st),
            "Randomize complete task failed to start");
    (void)tickToCompletion(coord);
    require(st == JobState::Completed && res->mutated_tiles > 0u &&
                countNon100() > 0u && history.canUndo() &&
                !history.undo(&map, &cd.getItemDefinitionStore()).empty() &&
                countNon100() == 0u,
            "Chunked randomize must complete and undo cleanly");
  }
  std::cout << "[PASS] Borderize & Randomize time-sliced complete & cancel rollback\n";
}

void testCleanupTaskAllFourKindsAndHistoryClear() {
  ClientDataService cd;
  initCatalog(cd);
  OperationCoordinator coord;

  auto seedUndo = [&](ChunkedMap &map, HistoryManager &history) {
    history.beginOperation("Prior edit");
    history.recordTileBefore({1, 1, 7}, map.getTile({1, 1, 7}));
    map.getOrCreateTile({1, 1, 7})
        ->emplaceGround(100u, cd.getItemTypeByServerId(100u));
    history.endOperation(&map);
    require(history.canUndo(), "Precondition: history must be non-empty");
  };

  auto runCleanup = [&](MapCleanupKind kind, ChunkedMap &map,
                        HistoryManager &history) -> CleanupResult {
    auto out = std::make_shared<CleanupResult>();
    float last_prog = -1.0f;
    JobState st = JobState::Idle;
    auto task = MapCleanupService::createCleanupTask({
        .kind = kind, .map = &map, .client_data = &cd, .history = &history,
        .result = out,
        .on_progress = [&](float p) {
          require(p >= last_prog - 1e-4f, "Cleanup progress must be monotonic");
          last_prog = p;
        },
    });
    require(!task->isCancellable(), "Cleanup task must be non-cancellable");
    require(startZeroBudget(coord, std::move(task), st),
            "Cleanup task failed to start");
    (void)tickToCompletion(coord);
    require(st == JobState::Completed && last_prog >= 0.99f,
            "Cleanup task must complete and report 1.0 progress");
    return *out;
  };

  {
    ChunkedMap map; map.createNew(128, 128, 1098); HistoryManager h; seedUndo(map, h);
    putGround(map, cd, {5, 5, 7})->addItemDirect(std::make_unique<Item>(9999u));
    putGround(map, cd, {40, 5, 7})->addItemDirect(std::make_unique<Item>(204u));
    const auto r = runCleanup(MapCleanupKind::InvalidItems, map, h);
    require(r.items_removed == 2u && !h.canUndo(), "InvalidItems task failed");
  }
  {
    ChunkedMap map; map.createNew(128, 128, 1098); HistoryManager h; seedUndo(map, h);
    map.addHouse(std::make_unique<House>(1));
    Tile *ht = putGround(map, cd, {40, 5, 7});
    ht->setHouseId(1);
    ht->addItemDirect(std::make_unique<Item>(200u));
    ht->addItemDirect(std::make_unique<Item>(201u));
    const auto r = runCleanup(MapCleanupKind::HouseItems, map, h);
    require(r.items_removed == 1u && ht->getItemCount() == 1u && !h.canUndo(),
            "HouseItems task failed");
  }
  {
    ChunkedMap map; map.createNew(128, 128, 1098); HistoryManager h; seedUndo(map, h);
    map.getOrCreateTile({40, 5, 7})->addFlag(TileFlag::ProtectionZone);
    const auto r = runCleanup(MapCleanupKind::InvalidZones, map, h);
    require(r.items_removed == 1u &&
                !map.getTile({40, 5, 7})->hasFlag(TileFlag::ProtectionZone) &&
                !h.canUndo(),
            "InvalidZones task failed");
  }
  {
    ChunkedMap map; map.createNew(128, 128, 1098); HistoryManager h; seedUndo(map, h);
    map.addHouse(std::make_unique<House>(99));
    putGround(map, cd, {40, 5, 7})->setHouseId(777u);
    const auto r = runCleanup(MapCleanupKind::InvalidHouses, map, h);
    require(r.items_removed >= 2u && map.getHouse(99) == nullptr &&
                map.getTile({40, 5, 7})->getHouseId() == 0u && !h.canUndo(),
            "InvalidHouses task failed");
  }
  std::cout << "[PASS] MapCleanupService time-sliced task (all 4 kinds + history clear)\n";
}

void testMergeTaskCompleteAndCancelRestoresMapSizeDelta() {
  ClientDataService cd;
  initCatalog(cd);

  auto dst_owned = std::make_unique<ChunkedMap>();
  dst_owned->createNew(64, 64, 1098);
  ChunkedMap *dst_map = dst_owned.get();
  EditorSession session(std::make_unique<MapInstance>(std::move(dst_owned)), 1);

  auto src = std::make_shared<ChunkedMap>();
  src->createNew(256, 256, 1098);
  src->addTown(5, "ImportedTown", Position{100, 100, 7});
  src->addWaypoint("ImportWP", Position{100, 100, 7});
  for (int cy = 0; cy < 4; ++cy) {
    putGround(*src, cd, {cy * 32 + 10, cy * 32 + 10, 7}, 101u);
  }
  putGround(*src, cd, {200, 180, 7}, 101u); // Expands 64x64 -> 201x181

  MapMergeService::MergeOptions opts;
  opts.expand_to_fit = true;
  opts.overwrite_existing = true;
  OperationCoordinator coord;

  // 1) Cancel mid-way on expanding merge restores tiles, entities AND MapSizeDelta!
  {
    auto res = std::make_shared<MapMergeService::MergeResult>();
    JobState st = JobState::Idle;
    auto task = MapMergeService::createMergeTask({
        .target = &session, .source = src, .options = opts,
        .history = &session.getHistoryManager(),
        .item_store = &cd.getItemDefinitionStore(), .result = res,
    });
    require(task->isCancellable(), "Undoable merge task must be cancellable");
    require(startZeroBudget(coord, std::move(task), st),
            "Merge cancel task failed to start");
    coord.tick();
    require(coord.isRunning() && dst_map->getWidth() == 201u &&
                dst_map->getHeight() == 181u,
            "Target map must expand before cancel");
    coord.requestCancel();
    coord.tick();
    require(st == JobState::Cancelled && dst_map->getWidth() == 64u &&
                dst_map->getHeight() == 64u && dst_map->getTileCount() == 0u &&
                dst_map->getTown(5) == nullptr &&
                dst_map->getWaypointByName("ImportWP") == nullptr &&
                !session.canUndo(),
            "Cancelled expanding merge must restore tiles, entities & MapSizeDelta (64x64)");
  }

  // 2) Complete across slices + single Undo
  {
    auto res = std::make_shared<MapMergeService::MergeResult>();
    JobState st = JobState::Idle;
    require(startZeroBudget(
                coord,
                MapMergeService::createMergeTask({
                    .target = &session, .source = src, .options = opts,
                    .history = &session.getHistoryManager(),
                    .item_store = &cd.getItemDefinitionStore(), .result = res}),
                st),
            "Merge complete task failed to start");
    const int ticks = tickToCompletion(coord);
    require(ticks >= 4 && st == JobState::Completed && res->success &&
                res->expanded && dst_map->getWidth() == 201u &&
                dst_map->getHeight() == 181u && res->tiles_merged == 5 &&
                session.canUndo(),
            "Chunked merge must complete across slices");
    require(!session.undo().empty() && dst_map->getWidth() == 64u &&
                dst_map->getHeight() == 64u && dst_map->getTileCount() == 0u,
            "Undo must restore 64x64 map");
  }

  // 3) Over-budget merge is non-cancellable & clears history on commit
  {
    session.getHistoryManager().beginOperation("Seed");
    session.getHistoryManager().recordTileBefore({1, 1, 7}, nullptr);
    putGround(*dst_map, cd, {1, 1, 7}, 100u);
    session.getHistoryManager().endOperation(dst_map);
    require(session.canUndo(), "Precondition: history non-empty");

    auto budget_opts = opts;
    budget_opts.max_undo_tiles = 2u;
    auto res = std::make_shared<MapMergeService::MergeResult>();
    auto task = MapMergeService::createMergeTask({
        .target = &session, .source = src, .options = budget_opts,
        .history = &session.getHistoryManager(),
        .item_store = &cd.getItemDefinitionStore(), .result = res,
    });
    require(!task->isCancellable(), "Over-budget merge must not be cancellable");
    require(coord.startTimeSlicedTask({.task = std::move(task)}),
            "Over-budget merge task failed to start");
    (void)tickToCompletion(coord);
    require(res->success && res->history_cleared && !session.canUndo(),
            "Over-budget merge commit must clear HistoryManager");
  }
  std::cout << "[PASS] MapMergeService time-sliced complete, MapSizeDelta rollback & budget\n";
}

void testReplaceApplyTaskAndAllMapTimeSlicedTelemetry() {
  TestHarness::ScopedTempDir tmp("tme_timesliced_replace");
  ClientDataService cd;
  initCatalog(cd);
  const ItemDefinitionStore &store = cd.getItemDefinitionStore();

  ChunkedMap map;
  map.createNew(256, 256, 1098);
  HistoryManager history;
  SelectionService selection;
  for (int y = 0; y < 42; ++y) {
    for (int x = 0; x < 50; ++x) putGround(map, cd, {x, y, 7}, 100u);
  }
  selection.addEntity(
      Domain::Selection::SelectionEntry::forGround(Position{0, 0, 7}, 100u));

  // 1) ReplaceApplyService::createApplyTask cancel + rollback (tiles + selection)
  {
    ReplacePlanService planner;
    ReplacePlan plan = planner.planAll({
        .map = &map, .item_store = &store, .selection = &selection, .map_mutation_epoch = 1ULL,
        .request = {.groups = {RuleGroup{.sources = {100u}, .targets = {{101u, 100}}}},
                    .scope = ReplaceScope::AllMap},
    });
    require(plan.tile_ops.size() == 2100u, "Expected 2,100 planned tiles");

    OperationCoordinator coord;
    auto res = std::make_shared<ReplaceApplyResult>();
    std::vector<Position> rolled_back;
    JobState st = JobState::Idle;
    auto task = ReplaceApplyService::createApplyTask({
        .context = {.map = &map, .item_store = &store, .history = &history,
                    .selection = &selection, .expected_map_mutation_epoch = 1ULL},
        .plan = std::move(plan), .result = res,
        .on_rollback_positions = [&](std::span<const Position> p) {
          rolled_back.insert(rolled_back.end(), p.begin(), p.end());
        },
    });
    require(startZeroBudget(coord, std::move(task), st), "ReplaceApplyTask failed to start");
    coord.tick();
    require(coord.isRunning() && map.getTile({0, 0, 7})->getGround()->getServerId() == 101u &&
                map.getTile({49, 41, 7})->getGround()->getServerId() == 100u,
            "First slice must mutate partial tiles and keep running");
    coord.requestCancel();
    coord.tick();
    require(st == JobState::Cancelled && !history.canUndo() &&
                map.getTile({0, 0, 7})->getGround()->getServerId() == 100u &&
                !rolled_back.empty() && selection.isGroundSelected({0, 0, 7}),
            "Cancelled ReplaceApplyTask must rollback tiles & selection");
  }

  // 2) ReplaceController >2,000 tiles via IOperationRunner + AllMap time-sliced telemetry
  {
    OperationCoordinator coord;
    ReplaceController ctrl(
        [&](SessionID id) -> ReplaceSessionBinding {
          return id == 1u ? ReplaceSessionBinding{.map = &map, .item_store = &store,
                                                  .history = &history, .selection = &selection,
                                                  .map_mutation_epoch = 1ULL}
                          : ReplaceSessionBinding{};
        },
        tmp.path / "rules.toml", tmp.path / "cache", false);
    ctrl.setOperationRunner(&coord);
    ctrl.open(1u);
    ctrl.setScope(1u, ReplaceScope::AllMap);
    const std::array<uint16_t, 1> s100{100u}, t101{101u};
    ctrl.addRulesWithSources(1u, s100);
    ctrl.addTargetsToRule(1u, 0u, t101);

    ctrl.triggerManualDryRunCount(1u, std::chrono::microseconds{0});
    require(ctrl.isTelemetryRunning(), "AllMap manual dry-run must time-slice across frames");
    int tel_frames = 0;
    while (ctrl.isTelemetryRunning()) {
      require(++tel_frames <= kMaxTestTicks, "Telemetry loop exceeded tick cap");
      ctrl.processFrame(std::chrono::microseconds{0});
    }
    require(tel_frames >= 2 && ctrl.findSessionState(1u)->row_telemetry[0].hits_known &&
                ctrl.findSessionState(1u)->row_telemetry[0].potential_hits == 2100u,
            "Time-sliced AllMap telemetry must compute exact 2,100 hit count");

    require(ctrl.requestExecute(1u), "requestExecute failed");
    int plan_frames = 0;
    while (ctrl.isPlanRunning()) {
      require(++plan_frames <= kMaxTestTicks, "Plan loop exceeded tick cap");
      ctrl.processFrame(std::chrono::milliseconds{50});
    }
    require(ctrl.hasPendingConfirmationFor(1u), "Expected pending plan");
    (void)ctrl.confirmPendingExecute();
    require(coord.isRunning(), "ReplaceController must route >2,000-tile apply through IOperationRunner");
    (void)tickToCompletion(coord);
    require(map.getTile({0, 0, 7})->getGround()->getServerId() == 101u &&
                map.getTile({49, 41, 7})->getGround()->getServerId() == 101u &&
                history.canUndo() && !history.undo(&map, &store).empty() &&
                map.getTile({0, 0, 7})->getGround()->getServerId() == 100u,
            "Time-sliced >2,000-tile replace must commit & undo cleanly");
  }
  std::cout << "[PASS] ReplaceApplyService >2,000 task & AllMap time-sliced telemetry\n";
}

void testValidatorsChunkedScanAndCancel() {
  ClientDataService cd;
  initCatalog(cd);
  ClientVersion tfs_cv(1, 1098, "10.98", 57);
  tfs_cv.setDataSource(ItemDataSource::OTB);
  tfs_cv.setOtbMajor(3);

  ChunkedMap map;
  map.createNew(512, 512, 1098);
  map.setFormatProfile(resolveDefaultMapFormatProfile(tfs_cv));
  auto ver = map.getVersion();
  ver.items_major_version = 3;
  ver.items_minor_version = 57;
  map.setVersion(ver);

  for (int cx = 0; cx < 6; ++cx) {
    const Position p{cx * 32 + 5, 5, 7};
    Tile *t = putGround(map, cd, p, 100u);
    t->addItemDirect(std::make_unique<Item>(204u));
    t->setSpawn(std::make_unique<Spawn>(p, 2));
    t->setMonster(std::make_unique<Creature>("Orc", 3, 2, false));
  }

  // 1) MapParityValidator + Controller chunked scan & cancel
  {
    const auto &store = cd.getItemDefinitionStore();
    MapParityValidator val;
    const ParityScanReport sync_rep = val.scan(map, &store, 1u, &tfs_cv);
    val.clearCache();

    val.startScan(map, &store, 1u, &tfs_cv);
    require(val.isScanning() && val.getScanProgress().chunks_total == 6u &&
                !val.step(std::chrono::microseconds{0}) &&
                val.getScanProgress().chunks_scanned == 1u,
            "0us step must process exactly 1 chunk");
    val.cancelScan();
    require(!val.isScanning(), "cancelScan must stop active parity scan");

    val.clearCache();
    val.startScan(map, &store, 1u, &tfs_cv);
    int steps = 0;
    while (!val.step(std::chrono::microseconds{0})) {
      require(++steps <= kMaxTestTicks, "Parity validator scan exceeded step cap");
    }
    require(steps >= 5 && !val.isScanning() &&
                val.getLastReport().error_count == sync_rep.error_count &&
                val.getLastReport().issues.size() == sync_rep.issues.size(),
            "Chunked MapParityValidator must match sync scan 1:1");

    Presentation::MapParityValidatorController ctrl;
    ctrl.setLiveContextProvider([&]() {
      return Presentation::MapParityValidatorController::LiveContext{
          .session_id = 1u, .map = &map, .map_name = "Test",
          .catalog = &store, .catalog_epoch = 1u, .client_version = &tfs_cv};
    });
    ctrl.getDialog().open();
    ctrl.startRescan(std::chrono::microseconds{0});
    require(ctrl.isScanning(), "Controller startRescan(0us) must remain scanning");
    ctrl.processFrame(std::chrono::microseconds{0});
    require(ctrl.isScanning() && ctrl.getScanProgress().chunks_scanned == 2u,
            "Controller processFrame(0us) must advance 1 chunk");
    ctrl.stopScan();
    require(!ctrl.isScanning(), "Controller stopScan must cancel active scan");
  }

  // 2) SpawnValidatorTask chunked scan & cancel
  {
    const auto sync_issues = SpawnValidatorService::scanMap(map, &cd);
    require(sync_issues.size() >= 6u, "Expected >=6 spawn issues across 6 chunks");
    SpawnValidatorTask task;
    task.start(map, &cd);
    require(task.isRunning() && task.getProgress().chunks_total == 6u &&
                !task.step(std::chrono::microseconds{0}) &&
                task.getProgress().chunks_scanned == 1u,
            "SpawnValidatorTask 0us step must process 1 chunk");
    task.cancel();
    require(task.isCancelled() && !task.isRunning(), "cancel must transition to Cancelled");

    task.start(map, &cd);
    int steps = 0;
    while (!task.step(std::chrono::microseconds{0})) {
      require(++steps <= kMaxTestTicks, "Spawn validator scan exceeded step cap");
    }
    const auto sliced_issues = task.takeIssues();
    require(steps >= 5 && task.isFinished() && sliced_issues.size() == sync_issues.size(),
            "Chunked SpawnValidatorTask must match SpawnValidatorService::scanMap 1:1");
  }
  std::cout << "[PASS] MapParityValidator & SpawnValidatorTask chunked scan & cancel\n";
}

} // namespace

TME_TEST_MAIN(TimeSlicedTasksTests) {
  try {
    testOperationCoordinatorStartTimeSlicedTaskDeferredOpenAndCancel();
    testBorderizeAndRandomizeTasksCompleteAndCancelRollback();
    testCleanupTaskAllFourKindsAndHistoryClear();
    testMergeTaskCompleteAndCancelRestoresMapSizeDelta();
    testReplaceApplyTaskAndAllMapTimeSlicedTelemetry();
    testValidatorsChunkedScanAndCancel();
    std::cout << "ALL TimeSlicedTasksTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "TimeSlicedTasksTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
