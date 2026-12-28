#include "Services/Search/MapSearchScanner.h"

#include <algorithm>
#include <array>
#include <condition_variable>
#include <exception>
#include <format>
#include <limits>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/CreatureType.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Outfit.h"
#include "Domain/Search/MissingGroundRules.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/Selection/SelectionService.h"
#include "Utils/AsciiStringUtils.h"

namespace MapEditor::Services::Search {

using namespace Domain::Search;
using Domain::Chunk;
using Domain::Creature;
using Domain::CreatureType;
using Domain::Item;
using Domain::ItemFlag;
using Domain::ItemType;
using Domain::Outfit;
using Domain::Position;
using Domain::Tile;

namespace {

constexpr uint16_t kMaxContainerBfsDepth = 64;
constexpr size_t kSelectionClockCheckStride = 64;
constexpr size_t kSingleThreadClockStride = 16;
constexpr size_t kParallelMinChunks = 8;
constexpr uint32_t kMaxFlatScanItemId = std::numeric_limits<uint16_t>::max();

[[nodiscard]] constexpr std::string_view creatureDirectionName(int32_t dir) noexcept {
  switch (dir) {
  case 0: return "North";
  case 1: return "East";
  case 2: return "South";
  case 3: return "West";
  default: return "Unknown";
  }
}

[[nodiscard]] bool hasNonNullContainerChild(const Item &item) noexcept {
  return item.hasExtendedAttributes() &&
         std::ranges::any_of(item.getContainerItems(),
                             [](const auto &c) { return c != nullptr; });
}

[[nodiscard]] bool hasNonZeroDestination(const Position *dest) noexcept {
  return dest != nullptr && (dest->x != 0 || dest->y != 0 || dest->z != 0);
}

[[nodiscard]] const Item *findTopTileItem(const Tile &tile) noexcept {
  for (auto it = tile.getItems().rbegin(); it != tile.getItems().rend(); ++it) {
    if (*it) return it->get();
  }
  return nullptr;
}

[[nodiscard]] std::string formatItemDisplayName(uint32_t id, const ItemType *t) {
  return (t != nullptr && !t->name.empty()) ? t->name : std::format("Item #{}", id);
}

[[nodiscard]] std::optional<SearchResultKind> classifyItemMatch(
    bool has_item_targets, SearchCategory cats, const Item &item,
    bool is_container, bool is_teleport, bool is_pickupable,
    const Position *tp_dest, uint16_t uid, uint16_t aid,
    std::string_view text) noexcept {
  if (has_item_targets) {
    if (is_container)  return SearchResultKind::Container;
    if (is_teleport)   return SearchResultKind::Teleport;
    if (uid > 0)       return SearchResultKind::UniqueId;
    if (aid > 0)       return SearchResultKind::ActionId;
    if (!text.empty()) return SearchResultKind::Writeable;
    return SearchResultKind::GenericItem;
  }
  // Strict Redux priority: Container > Teleport > UniqueId > ActionId > Writeable > Pickupable
  if (hasCategory(cats, SearchCategory::Container) && is_container &&
      (hasNonNullContainerChild(item) || uid > 0 || aid > 0)) {
    return SearchResultKind::Container;
  }
  if (hasCategory(cats, SearchCategory::Teleport) && is_teleport &&
      (hasNonZeroDestination(tp_dest) || uid > 0 || aid > 0)) {
    return SearchResultKind::Teleport;
  }
  if (hasCategory(cats, SearchCategory::UniqueId) && uid > 0) return SearchResultKind::UniqueId;
  if (hasCategory(cats, SearchCategory::ActionId) && aid > 0) return SearchResultKind::ActionId;
  if (hasCategory(cats, SearchCategory::Writeable) && !text.empty()) return SearchResultKind::Writeable;
  if (hasCategory(cats, SearchCategory::Pickupable) && is_pickupable) return SearchResultKind::Pickupable;
  return std::nullopt;
}

} // namespace

// Synchronous fork-join pool: main thread runs worker 0; all workers join before run() returns.
class MapSearchScanner::ChunkWorkerPool {
public:
  explicit ChunkWorkerPool(size_t total_workers)
      : total_workers_(std::max<size_t>(1u, total_workers)) {
    threads_.reserve(total_workers_ - 1u);
    for (size_t i = 1; i < total_workers_; ++i) {
      threads_.emplace_back([this, i]() { workerLoop(i); });
    }
  }

  ~ChunkWorkerPool() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stopping_ = true;
    }
    start_cv_.notify_all();
    for (auto &t : threads_) {
      if (t.joinable()) t.join();
    }
  }

  ChunkWorkerPool(const ChunkWorkerPool &) = delete;
  ChunkWorkerPool &operator=(const ChunkWorkerPool &) = delete;

  [[nodiscard]] size_t workerCount() const noexcept { return total_workers_; }

  void run(size_t active_workers, const std::function<void(size_t)> &fn) {
    const size_t clamped = std::clamp<size_t>(active_workers, 1u, total_workers_);
    if (clamped <= 1u || threads_.empty()) {
      fn(0);
      return;
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      current_fn_ = &fn;
      active_workers_ = clamped;
      remaining_bg_ = clamped - 1u;
      first_error_ = nullptr;
      ++generation_;
    }
    start_cv_.notify_all();
    std::exception_ptr main_err;
    try { fn(0); } catch (...) { main_err = std::current_exception(); }
    std::exception_ptr bg_err;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      done_cv_.wait(lock, [this]() noexcept { return remaining_bg_ == 0u; });
      current_fn_ = nullptr;
      bg_err = std::exchange(first_error_, nullptr);
    }
    if (main_err) std::rethrow_exception(main_err);
    if (bg_err) std::rethrow_exception(bg_err);
  }

private:
  void workerLoop(size_t idx) {
    uint64_t seen_gen = 0;
    for (;;) {
      const std::function<void(size_t)> *task = nullptr;
      size_t active = 0;
      {
        std::unique_lock<std::mutex> lock(mutex_);
        start_cv_.wait(lock, [this, seen_gen]() noexcept {
          return stopping_ || generation_ != seen_gen;
        });
        if (stopping_) return;
        seen_gen = generation_;
        active = active_workers_;
        task = current_fn_;
      }
      if (idx >= active || task == nullptr) continue;
      std::exception_ptr err;
      try { (*task)(idx); } catch (...) { err = std::current_exception(); }
      std::lock_guard<std::mutex> lock(mutex_);
      if (err && !first_error_) first_error_ = err;
      if (--remaining_bg_ == 0u) done_cv_.notify_one();
    }
  }

  size_t total_workers_ = 1;
  std::vector<std::thread> threads_;
  std::mutex mutex_;
  std::condition_variable start_cv_;
  std::condition_variable done_cv_;
  const std::function<void(size_t)> *current_fn_ = nullptr;
  size_t active_workers_ = 0;
  size_t remaining_bg_ = 0;
  uint64_t generation_ = 0;
  std::exception_ptr first_error_;
  bool stopping_ = false;
};

MapSearchScanner::MapSearchScanner() = default;
MapSearchScanner::~MapSearchScanner() = default;
MapSearchScanner::MapSearchScanner(MapSearchScanner &&) = default;
MapSearchScanner &
MapSearchScanner::operator=(MapSearchScanner &&) = default;

void MapSearchScanner::buildItemScanTable() {
  uint32_t max_id = item_store_ != nullptr
                        ? std::min(item_store_->getMaxServerId(), kMaxFlatScanItemId)
                        : 0u;
  for (const uint32_t id : query_.target_item_ids) {
    if (id <= kMaxFlatScanItemId) max_id = std::max(max_id, id);
    else has_overflow_target_ids_ = true;
  }

  item_flags_.assign(max_id > 0 ? static_cast<size_t>(max_id) + 1u : 0u, kScanFlagNone);
  if (item_store_ != nullptr && !item_flags_.empty()) {
    for (const ItemType &type : item_store_->getItemTypes()) {
      if (type.server_id > max_id) continue;
      uint8_t flags = kScanFlagKnown;
      // RME Redux Find Containers parity: exclude town Depot lockers from
      // SearchCategory::Container (unlike ItemCatalogService's orthogonal
      // Depot/Container type masks and server-side container serialization).
      if (type.isContainer() && !type.isDepot()) flags |= kScanFlagContainer;
      if (type.isTeleport()) flags |= kScanFlagTeleport;
      if (type.isPickupable()) flags |= kScanFlagPickupable;
      item_flags_[type.server_id] = flags;
    }
  }
  if (!mode_.has_item_targets) return;
  if (target_item_id_set_.size() == 1u) {
    single_target_item_id_ = query_.target_item_ids.front();
  }
  for (const uint32_t id : query_.target_item_ids) {
    if (id < item_flags_.size()) item_flags_[id] |= kScanFlagTarget;
  }
}

void MapSearchScanner::ensureWorkerPool() {
  if (worker_pool_ != nullptr) return;
  const unsigned hw = std::thread::hardware_concurrency();
  const size_t n = static_cast<size_t>(std::clamp(hw == 0u ? 1u : hw, 1u, 16u));
  worker_pool_ = std::make_unique<ChunkWorkerPool>(n);
  worker_batches_.resize(n);
}

void MapSearchScanner::start(const MapSearchJobContext &ctx) {
  clearWorkingState();
  query_ = ctx.query;
  progress_.reset();
  map_ = ctx.map;
  client_data_ = ctx.client_data;
  item_store_ = ctx.item_store != nullptr
                    ? ctx.item_store
                    : (client_data_ != nullptr
                           ? &client_data_->getItemDefinitionStore()
                           : nullptr);

  target_item_id_set_.reserve(query_.target_item_ids.size());
  for (const uint32_t id : query_.target_item_ids) target_item_id_set_.insert(id);
  mode_.has_item_targets = !target_item_id_set_.empty();

  target_creature_name_set_.reserve(query_.target_creature_names.size());
  for (const std::string &name : query_.target_creature_names) {
    if (!name.empty()) target_creature_name_set_.insert(Utils::toLowerAscii(name));
  }
  mode_.has_creature_targets = !target_creature_name_set_.empty();

  constexpr SearchCategory kCatItemMask =
      SearchCategory::UniqueId | SearchCategory::ActionId |
      SearchCategory::Container | SearchCategory::Writeable |
      SearchCategory::Teleport | SearchCategory::Pickupable;
  mode_.items = hasCategory(query_.categories, kCatItemMask) || mode_.has_item_targets;
  mode_.creatures = hasCategory(query_.categories, SearchCategory::Creature) ||
                    mode_.has_creature_targets;
  mode_.missing_ground = query_.searchesMissingGround();
  mode_.creature_only = mode_.creatures && !mode_.items && !mode_.missing_ground;
  mode_.searches_pickupable =
      !mode_.has_item_targets && hasCategory(query_.categories, SearchCategory::Pickupable);

  state_ = State::Running;
  progress_.active = true;
  if (map_ == nullptr || !mode_.anyActive()) return;

  if (mode_.items) buildItemScanTable();
  if (mode_.missing_ground) {
    missing_ground_classifier_.prepare(*map_, item_store_, ctx.brush_registry);
  }

  if (query_.scope == SearchScope::Selection) {
    if (ctx.selection != nullptr) {
      selected_positions_ = ctx.selection->getSelectedTiles();
      std::sort(selected_positions_.begin(), selected_positions_.end());
    }
    progress_.total_units = selected_positions_.size();
  } else {
    map_->forEachChunk([this](const Chunk *chunk, int16_t z) {
      if (chunk != nullptr && !chunk->isEmpty()) {
        chunk_keys_.push_back({.cx = chunk->world_x >> 5, .cy = chunk->world_y >> 5, .z = z});
      }
    });
    progress_.total_units = chunk_keys_.size();
  }
}

void MapSearchScanner::stepChunksInline(
    std::chrono::steady_clock::time_point deadline, ScanSink &main_sink) {
  size_t processed = 0;
  while (cursor_ < chunk_keys_.size()) {
    processChunk(chunk_keys_[cursor_++], main_sink);
    if ((++processed % kSingleThreadClockStride) == 0u &&
        std::chrono::steady_clock::now() >= deadline) {
      break;
    }
  }
}

void MapSearchScanner::stepChunksParallel(
    std::chrono::microseconds budget,
    std::chrono::steady_clock::time_point deadline, ScanSink &main_sink) {
  ensureWorkerPool();
  const size_t num_workers = worker_pool_->workerCount();
  if (num_workers <= 1u) {
    stepChunksInline(deadline, main_sink);
    return;
  }

  const size_t total = chunk_keys_.size();
  size_t batch_size = mode_.missing_ground ? num_workers * 4u : num_workers * 8u;
  const size_t max_batch = mode_.missing_ground ? num_workers * 16u : num_workers * 64u;
  while (cursor_ < total) {
    const size_t count = std::min(total - cursor_, batch_size);
    const size_t batch_begin = cursor_;
    const auto batch_start = std::chrono::steady_clock::now();
    if (count <= kParallelMinChunks) {
      for (size_t i = batch_begin; i < batch_begin + count; ++i) {
        processChunk(chunk_keys_[i], main_sink);
      }
    } else {
      const size_t active_workers = std::min(num_workers, count);
      worker_pool_->run(active_workers, [&](size_t w) {
        const size_t w_begin = batch_begin + (count * w) / active_workers;
        const size_t w_end = batch_begin + (count * (w + 1u)) / active_workers;
        WorkerBatch &wb = worker_batches_[w];
        wb.clear();
        ScanSink sink = wb.asSink();
        for (size_t i = w_begin; i < w_end; ++i) processChunk(chunk_keys_[i], sink);
      });
      for (size_t w = 0; w < active_workers; ++w) mergeWorkerBatch(worker_batches_[w]);
    }
    cursor_ = batch_begin + count;
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) break;
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::microseconds>(now - batch_start);
    if (elapsed.count() * 8 < budget.count() && batch_size < max_batch) {
      batch_size = std::min(max_batch, batch_size * 2u);
    }
  }
}

bool MapSearchScanner::step(std::chrono::microseconds budget) {
  if (state_ != State::Running) return state_ == State::Finished;
  if (map_ == nullptr || progress_.total_units == 0 || !mode_.anyActive()) {
    finalize();
    return true;
  }

  const auto deadline = std::chrono::steady_clock::now() + budget;
  ScanSink main_sink = mainSink();
  if (query_.scope == SearchScope::Selection) {
    const size_t stride = budget.count() > 0 ? kSelectionClockCheckStride : size_t{1};
    size_t processed = 0;
    while (cursor_ < selected_positions_.size()) {
      if (const Tile *tile = map_->getTile(selected_positions_[cursor_++])) {
        processTile(*tile, mode_.missing_ground, main_sink);
      }
      if ((++processed % stride) == 0u && std::chrono::steady_clock::now() >= deadline) break;
    }
  } else if (budget.count() <= 0) {
    processChunk(chunk_keys_[cursor_++], main_sink);
  } else if ((chunk_keys_.size() - cursor_) <= kParallelMinChunks) {
    stepChunksInline(deadline, main_sink);
  } else {
    stepChunksParallel(budget, deadline, main_sink);
  }

  progress_.units_processed = cursor_;
  progress_.matches_found = non_missing_matches_ + missing_ground_hits_.size();
  if (cursor_ >= progress_.total_units) {
    finalize();
    return true;
  }
  return false;
}

void MapSearchScanner::processChunk(const ChunkKey &key, ScanSink &sink) const {
  const Chunk *chunk = map_->getChunk(key.cx, key.cy, key.z);
  if (chunk == nullptr || chunk->isEmpty()) return;
  if (mode_.creature_only && chunk->getCreatureCount() == 0) return;

  const bool scan_creatures = mode_.creatures && chunk->getCreatureCount() > 0;
  const bool scan_items = mode_.items;
  if (scan_creatures || scan_items) {
    chunk->forEachTile([this, scan_creatures, scan_items, &sink](const Tile *tile) {
      if (tile == nullptr) return;
      if (scan_creatures && tile->hasCreature()) {
        tile->forEachCreature([this, tile, &sink](const Creature &cr) {
          evaluateCreature(tile->getPosition(), cr, sink);
        });
      }
      if (scan_items) evaluateTileItems(tile->getPosition(), *tile, sink);
    });
  }
  if (mode_.missing_ground) {
    missing_ground_classifier_.evaluateChunkHits(
        *map_, key.cx, key.cy, key.z, sink.missing_ground_hits, true);
  }
}

void MapSearchScanner::processTile(const Tile &tile, bool eval_missing_ground,
                                   ScanSink &sink) const {
  if (mode_.creatures && tile.hasCreature()) {
    tile.forEachCreature([this, &tile, &sink](const Creature &cr) {
      evaluateCreature(tile.getPosition(), cr, sink);
    });
  }
  if (mode_.items) evaluateTileItems(tile.getPosition(), tile, sink);
  if (eval_missing_ground && !tile.hasGround()) {
    const Position &pos = tile.getPosition();
    if (const auto r = missing_ground_classifier_.evaluateTile(*map_, pos, &tile);
        r != MissingGroundReason::None) {
      sink.missing_ground_hits.push_back({.position = pos, .reason = r});
    }
  }
}

void MapSearchScanner::evaluateTileItems(const Position &pos, const Tile &tile,
                                         ScanSink &sink) const {
  if (const Item *ground = tile.getGround();
      ground != nullptr && evaluateSingleItem(pos, *ground, {}, sink)) {
    evaluateContainerTree(pos, *ground, sink);
  }
  for (const auto &item_ptr : tile.getItems()) {
    if (item_ptr && evaluateSingleItem(pos, *item_ptr, {}, sink)) {
      evaluateContainerTree(pos, *item_ptr, sink);
    }
  }
}

bool MapSearchScanner::evaluateSingleItem(
    const Position &pos, const Item &item, std::string_view parent_container_name,
    ScanSink &sink) const {
  const uint16_t uid = item.getUniqueId();
  const uint16_t aid = item.getActionId();
  const bool has_ext = item.hasExtendedAttributes();
  if (!mode_.has_item_targets && !mode_.searches_pickupable &&
      uid == 0 && aid == 0 && !has_ext) {
    return false;
  }

  const uint32_t server_id = item.getServerId();
  const bool target_hit = !mode_.has_item_targets || isTargetItemId(server_id);
  if (!target_hit && !has_ext) return false;

  const uint8_t flags = lookupItemScanFlags(item, server_id);
  const bool is_container = (flags & kScanFlagContainer) != 0u;
  const bool has_children =
      has_ext && is_container && !item.getContainerItems().empty();

  if (!target_hit) return has_children;
  if (!mode_.has_item_targets && mode_.searches_pickupable &&
      (flags & kScanFlagPickupable) == 0u && uid == 0 && aid == 0 && !has_ext) {
    return false;
  }

  const bool is_teleport = (flags & kScanFlagTeleport) != 0u;
  const bool is_pickupable = (flags & kScanFlagPickupable) != 0u;
  const std::string_view text =
      has_ext ? std::string_view(item.getText()) : std::string_view{};
  const Position *tp_dest =
      (has_ext && is_teleport) ? item.getTeleportDestination() : nullptr;

  const auto kind = classifyItemMatch(
      mode_.has_item_targets, query_.categories, item, is_container,
      is_teleport, is_pickupable, tp_dest, uid, aid, text);
  if (!kind) return has_children;

  const ItemType *type = resolveItemType(item);
  SearchResultEntry entry{
      .position = pos,
      .kind = *kind,
      .item_id = server_id,
      .subtype = item.getSubtype(),
      .entity_instance_id = item.getInstanceId(),
      .unique_id = uid,
      .action_id = aid,
      .teleport_destination =
          tp_dest != nullptr ? std::optional<Position>{*tp_dest} : std::nullopt,
      .text = !text.empty() ? std::string(text) : std::string{},
      .subtitle = (*kind == SearchResultKind::Pickupable) ? std::string("Pickupable")
                                                          : std::string{},
      .is_in_container = !parent_container_name.empty(),
      .parent_container_name = !parent_container_name.empty()
                                   ? std::string(parent_container_name)
                                   : std::string{},
      .container_items = is_container ? collectContainedItemSummaries(item)
                                      : std::vector<ContainedItemSummary>{},
  };
  getOrCreateItemGroup(sink, server_id, item.getClientId(), entry.subtype, type)
      .entries.push_back(std::move(entry));
  ++sink.non_missing_matches;
  return has_children;
}

void MapSearchScanner::evaluateContainerTree(const Position &pos,
                                             const Item &root_container,
                                             ScanSink &sink) const {
  sink.bfs_queue.clear();
  sink.bfs_queue.push_back({.container = &root_container, .depth = 0});
  for (size_t head = 0; head < sink.bfs_queue.size(); ++head) {
    const ContainerBfsNode node = sink.bfs_queue[head];
    if (node.container == nullptr || node.depth >= kMaxContainerBfsDepth) continue;
    const ItemType *parent_type = resolveItemType(*node.container);
    const std::string_view parent_name =
        (parent_type != nullptr && !parent_type->name.empty())
            ? std::string_view(parent_type->name)
            : std::string_view("container");
    for (const auto &inner : node.container->getContainerItems()) {
      if (inner && evaluateSingleItem(pos, *inner, parent_name, sink) &&
          node.depth + 1u < kMaxContainerBfsDepth) {
        sink.bfs_queue.push_back(
            {.container = inner.get(),
             .depth = static_cast<uint16_t>(node.depth + 1u)});
      }
    }
  }
}

void MapSearchScanner::evaluateCreature(const Position &pos,
                                        const Creature &creature,
                                        ScanSink &sink) const {
  const std::string display_name =
      creature.name.empty() ? std::string("Unknown Creature") : creature.name;
  if (mode_.has_creature_targets && !matchesTargetCreature(display_name)) return;

  const Outfit outfit = resolveCreatureOutfit(creature);
  SearchResultEntry entry{
      .position = pos,
      .kind = SearchResultKind::Creature,
      .item_id = outfit.lookType,
      .entity_instance_id = creature.getInstanceId(),
      .subtitle = std::format("{} | Spawn: {}s | Dir: {}",
                              creature.is_npc ? "NPC" : "Monster",
                              creature.spawn_time,
                              creatureDirectionName(creature.direction)),
      .creature_name = display_name,
      .creature_outfit = outfit,
      .is_npc = creature.is_npc,
  };
  getOrCreateCreatureGroup(sink, display_name, outfit, creature.is_npc)
      .entries.push_back(std::move(entry));
  ++sink.non_missing_matches;
}

void MapSearchScanner::appendMissingGroundGroups() {
  if (missing_ground_hits_.empty() || map_ == nullptr) return;
  std::sort(missing_ground_hits_.begin(), missing_ground_hits_.end(),
            [](const auto &a, const auto &b) { return a.position < b.position; });
  missing_ground_hits_.erase(
      std::unique(missing_ground_hits_.begin(), missing_ground_hits_.end(),
                  [](const auto &a, const auto &b) { return a.position == b.position; }),
      missing_ground_hits_.end());

  SearchResultGroup spawn_group{.key_kind = GroupKeyKind::MissingGroundSpawns,
                                .title = "Spawns"};
  SearchResultGroup empty_group{.key_kind = GroupKeyKind::MissingGroundEmpty,
                                .title = "Empty Tiles"};
  ScanSink sink = mainSink();
  for (const auto &hit : missing_ground_hits_) {
    const Tile *tile = map_->getTile(hit.position);
    const std::string_view reason_text = missingGroundReasonText(hit.reason);
    SearchResultEntry entry{.position = hit.position,
                            .kind = SearchResultKind::MissingGround,
                            .missing_ground_reason = hit.reason};
    if (const Item *top = tile != nullptr ? findTopTileItem(*tile) : nullptr) {
      const ItemType *type = resolveItemType(*top);
      entry.item_id = top->getServerId();
      entry.subtype = top->getSubtype();
      entry.entity_instance_id = top->getInstanceId();
      entry.subtitle =
          std::format("{} ({})", formatItemDisplayName(entry.item_id, type), reason_text);
      getOrCreateItemGroup(sink, entry.item_id, top->getClientId(), entry.subtype, type)
          .entries.push_back(std::move(entry));
    } else if (tile != nullptr && tile->hasCreature()) {
      const Creature &c = *tile->getCreature();
      const std::string name = c.name.empty() ? std::string("Unknown Creature") : c.name;
      const Outfit outfit = resolveCreatureOutfit(c);
      entry.creature_name = name;
      entry.creature_outfit = outfit;
      entry.is_npc = c.is_npc;
      entry.item_id = outfit.lookType;
      entry.entity_instance_id = c.getInstanceId();
      entry.subtitle = std::format("Creature: {} ({})", name, reason_text);
      getOrCreateCreatureGroup(sink, name, outfit, c.is_npc)
          .entries.push_back(std::move(entry));
    } else if (tile != nullptr && tile->hasSpawn()) {
      entry.entity_instance_id = tile->getSpawn()->getInstanceId();
      entry.subtitle = std::format("Spawn ({})", reason_text);
      spawn_group.entries.push_back(std::move(entry));
    } else {
      entry.subtitle = std::format("Empty tile ({})", reason_text);
      empty_group.entries.push_back(std::move(entry));
    }
  }
  if (!spawn_group.entries.empty()) finalized_groups_.push_back(std::move(spawn_group));
  if (!empty_group.entries.empty()) finalized_groups_.push_back(std::move(empty_group));
}

void MapSearchScanner::finalize() {
  finalized_groups_.clear();
  finalized_total_matches_ = 0;
  if (mode_.missing_ground) appendMissingGroundGroups();

  finalized_groups_.reserve(finalized_groups_.size() + item_groups_.size() +
                            creature_groups_.size());
  item_groups_.forEachMutable([this](uint32_t, SearchResultGroup &group) {
    if (!group.entries.empty()) finalized_groups_.push_back(std::move(group));
  });
  for (auto &[_, group] : creature_groups_) {
    if (!group.entries.empty()) finalized_groups_.push_back(std::move(group));
  }

  std::sort(finalized_groups_.begin(), finalized_groups_.end(),
            [](const SearchResultGroup &a, const SearchResultGroup &b) {
              if (a.entries.size() != b.entries.size()) return a.entries.size() > b.entries.size();
              if (const int cmp = Utils::compareIgnoreCaseAscii(a.title, b.title); cmp != 0) {
                return cmp < 0;
              }
              if (a.sortId() != b.sortId()) return a.sortId() < b.sortId();
              return a.title < b.title;
            });

  for (const auto &g : finalized_groups_) finalized_total_matches_ += g.entries.size();
  if (finalized_groups_.size() == 1u) finalized_groups_.front().expanded = true;

  clearScanBuffers();
  progress_.active = false;
  progress_.units_processed = progress_.total_units;
  progress_.matches_found = finalized_total_matches_;
  state_ = State::Finished;
}

uint8_t MapSearchScanner::lookupItemScanFlags(const Item &item,
                                              uint32_t server_id) const noexcept {
  if (server_id < item_flags_.size()) {
    const uint8_t cached = item_flags_[server_id];
    if ((cached & kScanFlagKnown) != 0u) return cached;
  }
  const ItemType *type = resolveItemType(item);
  uint8_t flags = kScanFlagNone;
  if (type != nullptr) {
    // Same RME Redux Find Containers depot exclusion as buildItemScanTable().
    if (type->isContainer() && !type->isDepot()) flags |= kScanFlagContainer;
    if (type->isTeleport()) flags |= kScanFlagTeleport;
    if (type->isPickupable()) flags |= kScanFlagPickupable;
  }
  return flags;
}

const ItemType *
MapSearchScanner::resolveItemType(const Item &item) const noexcept {
  if (const ItemType *type = item.getType()) return type;
  return item_store_ ? item_store_->getItemTypeByServerId(item.getServerId()) : nullptr;
}

Outfit MapSearchScanner::resolveCreatureOutfit(const Creature &creature) const {
  if (creature.outfit.lookType != 0 || creature.outfit.lookItem != 0 ||
      client_data_ == nullptr || creature.name.empty()) {
    return creature.outfit;
  }
  if (const CreatureType *ct = client_data_->getCreatureType(creature.name, creature.is_npc)) {
    return ct->outfit;
  }
  if (const CreatureType *ct = client_data_->findCreatureTypeAnyKind(creature.name)) {
    return ct->outfit;
  }
  return creature.outfit;
}

bool MapSearchScanner::matchesTargetCreature(std::string_view name) const {
  std::array<char, 128> stack_buf{};
  if (const auto lowered = Utils::toLowerAsciiInto(name, stack_buf)) {
    return target_creature_name_set_.contains(*lowered);
  }
  return target_creature_name_set_.contains(Utils::toLowerAscii(name));
}

std::vector<ContainedItemSummary>
MapSearchScanner::collectContainedItemSummaries(const Item &container) const {
  std::vector<ContainedItemSummary> summaries;
  if (!container.hasExtendedAttributes()) return summaries;
  const auto &children = container.getContainerItems();
  summaries.reserve(children.size());
  for (const auto &inner : children) {
    if (!inner) continue;
    const ItemType *t = resolveItemType(*inner);
    const bool is_stackable = t != nullptr && t->isStackable();
    const bool is_chargeable =
        (t != nullptr && t->hasCharges()) || inner->getCharges() > 0;
    const uint16_t count =
        is_stackable
            ? inner->getCount()
            : (is_chargeable ? (inner->getCharges() > 0 ? inner->getCharges() : inner->getCount())
                             : uint16_t{1});
    summaries.push_back({.item_id = inner->getServerId(),
                         .count = count,
                         .is_stackable = is_stackable,
                         .is_chargeable = is_chargeable,
                         .subtype = inner->getSubtype()});
  }
  return summaries;
}

SearchResultGroup &MapSearchScanner::getOrCreateItemGroup(
    ScanSink &sink, uint32_t server_id, uint32_t client_id, uint16_t subtype,
    const ItemType *type) const {
  auto [group_ptr, inserted] = sink.item_groups.tryEmplace(server_id);
  if (inserted) {
    group_ptr->key_kind = GroupKeyKind::ServerItemId;
    group_ptr->item_id = server_id;
    group_ptr->client_id =
        (type != nullptr && type->client_id != 0) ? type->client_id : client_id;
    group_ptr->subtype = subtype;
    group_ptr->title = formatItemDisplayName(server_id, type);
  }
  return *group_ptr;
}

} // namespace MapEditor::Services::Search
