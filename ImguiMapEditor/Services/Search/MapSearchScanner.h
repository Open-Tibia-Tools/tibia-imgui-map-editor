#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Core/FlatHashMap.h"
#include "Domain/Position.h"
#include "Domain/Search/SearchTypes.h"
#include "Services/Search/MissingGroundClassifier.h"

namespace MapEditor::Brushes {
class BrushRegistry;
} // namespace MapEditor::Brushes

namespace MapEditor::Domain {
class Chunk;
class ChunkedMap;
struct Creature;
class Item;
class ItemDefinition;
using ItemType = ItemDefinition;
class ItemDefinitionStore;
struct Outfit;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class ClientDataService;
namespace Selection {
class SelectionService;
} // namespace Selection
} // namespace MapEditor::Services

namespace MapEditor::Services::Search {

/**
 * Designated-initializer inputs for starting a time-sliced map or selection
 * search scan. All pointers are non-owning and must remain valid while the job
 * is active (or cancel() must be called prior to destruction).
 */
struct MapSearchJobContext {
  const Domain::ChunkedMap *map = nullptr;
  const Domain::ItemDefinitionStore *item_store = nullptr;
  const Services::ClientDataService *client_data = nullptr;
  const Services::Selection::SelectionService *selection = nullptr;
  const Brushes::BrushRegistry *brush_registry = nullptr;
  Domain::Search::SearchQuery query{};
};

/**
 * Stateful, non-blocking, time-sliced map and selection search scanner with
 * 1:1 RME Redux predicate parity across all 10 search modes and unbounded
 * "Search Filtered" queries.
 *
 * Uses bounded fork-join worker batches inside step(): ChunkedMap is strictly
 * read-only during each batch and all workers join before step() returns,
 * preserving deterministic output identical to single-threaded scanning.
 */
class MapSearchScanner {
public:
  MapSearchScanner();
  ~MapSearchScanner();

  MapSearchScanner(MapSearchScanner &&);
  MapSearchScanner &operator=(MapSearchScanner &&);

  MapSearchScanner(const MapSearchScanner &) = delete;
  MapSearchScanner &operator=(const MapSearchScanner &) = delete;

  void start(const MapSearchJobContext &ctx);

  /**
   * Advances the active scan up to the given time budget.
   * Always processes at least one work unit per call when active.
   * When budget <= 0us, advances by exactly one unit inline (deterministic
   * single-step mode for headless tests).
   * Returns true once scanning has finished and results are ready to take.
   */
  bool step(std::chrono::microseconds budget = std::chrono::milliseconds(12));

  void cancel() noexcept {
    clearWorkingState();
    progress_.reset();
    state_ = State::Cancelled;
  }

  [[nodiscard]] bool isActive() const noexcept {
    return state_ == State::Running;
  }
  [[nodiscard]] bool isFinished() const noexcept {
    return state_ == State::Finished;
  }
  [[nodiscard]] Domain::Search::SearchProgress getProgress() const noexcept {
    return progress_;
  }

  void takeResults(std::vector<Domain::Search::SearchResultGroup> &out_groups,
                   size_t &out_total_matches) {
    out_groups = std::move(finalized_groups_);
    out_total_matches = finalized_total_matches_;
    finalized_groups_.clear();
    finalized_total_matches_ = 0;
  }

private:
  class ChunkWorkerPool;

  enum class State : uint8_t { Idle = 0, Running, Finished, Cancelled };

  enum ItemScanFlags : uint8_t {
    kScanFlagNone = 0,
    kScanFlagTarget = 1u << 0,
    kScanFlagContainer = 1u << 1,
    kScanFlagTeleport = 1u << 2,
    kScanFlagPickupable = 1u << 3,
    kScanFlagKnown = 1u << 7,
  };

  struct ScanMode {
    bool items = false;
    bool creatures = false;
    bool missing_ground = false;
    bool creature_only = false;
    bool has_item_targets = false;
    bool has_creature_targets = false;
    bool searches_pickupable = false;

    [[nodiscard]] bool anyActive() const noexcept {
      return items || creatures || missing_ground;
    }
  };

  struct ChunkKey {
    int32_t cx = 0;
    int32_t cy = 0;
    int16_t z = 0;
  };

  struct ContainerBfsNode {
    const Domain::Item *container = nullptr;
    uint16_t depth = 0;
  };

  struct ScanSink {
    Core::FlatHashMap<uint32_t, Domain::Search::SearchResultGroup> &item_groups;
    std::unordered_map<std::string, Domain::Search::SearchResultGroup>
        &creature_groups;
    std::vector<MissingGroundClassifier::MissingGroundHit> &missing_ground_hits;
    std::vector<ContainerBfsNode> &bfs_queue;
    size_t &non_missing_matches;
  };

  struct WorkerBatch {
    Core::FlatHashMap<uint32_t, Domain::Search::SearchResultGroup> item_groups;
    std::unordered_map<std::string, Domain::Search::SearchResultGroup>
        creature_groups;
    std::vector<MissingGroundClassifier::MissingGroundHit> missing_ground_hits;
    std::vector<ContainerBfsNode> bfs_queue;
    size_t non_missing_matches = 0;

    void clear() noexcept {
      item_groups.clear();
      creature_groups.clear();
      missing_ground_hits.clear();
      bfs_queue.clear();
      non_missing_matches = 0;
    }

    [[nodiscard]] ScanSink asSink() noexcept {
      return ScanSink{item_groups, creature_groups, missing_ground_hits,
                      bfs_queue, non_missing_matches};
    }
  };

  struct TransparentStringHash {
    using is_transparent = void;
    [[nodiscard]] size_t operator()(std::string_view sv) const noexcept {
      return std::hash<std::string_view>{}(sv);
    }
    [[nodiscard]] size_t operator()(const std::string &s) const noexcept {
      return std::hash<std::string_view>{}(s);
    }
  };

  [[nodiscard]] ScanSink mainSink() noexcept {
    return ScanSink{item_groups_, creature_groups_, missing_ground_hits_,
                    bfs_queue_, non_missing_matches_};
  }

  [[nodiscard]] bool isTargetItemId(uint32_t server_id) const noexcept {
    if (single_target_item_id_ != 0) return server_id == single_target_item_id_;
    if (server_id < item_flags_.size()) {
      return (item_flags_[server_id] & kScanFlagTarget) != 0u;
    }
    return has_overflow_target_ids_ && target_item_id_set_.contains(server_id);
  }

  void clearScanBuffers() noexcept {
    chunk_keys_.clear();
    selected_positions_.clear();
    missing_ground_hits_.clear();
    bfs_queue_.clear();
    item_groups_.clear();
    creature_groups_.clear();
    item_flags_.clear();
    missing_ground_classifier_.reset();
    for (auto &batch : worker_batches_) batch.clear();
  }

  void clearWorkingState() noexcept {
    map_ = nullptr;
    item_store_ = nullptr;
    client_data_ = nullptr;
    mode_ = {};
    single_target_item_id_ = 0;
    has_overflow_target_ids_ = false;
    target_item_id_set_.clear();
    target_creature_name_set_.clear();
    cursor_ = 0;
    non_missing_matches_ = 0;
    clearScanBuffers();
    finalized_groups_.clear();
    finalized_total_matches_ = 0;
  }

  static void moveAppendEntries(
      std::vector<Domain::Search::SearchResultEntry> &dst,
      std::vector<Domain::Search::SearchResultEntry> &src) {
    if (dst.empty()) {
      dst = std::move(src);
      return;
    }
    dst.reserve(dst.size() + src.size());
    dst.insert(dst.end(), std::make_move_iterator(src.begin()),
               std::make_move_iterator(src.end()));
  }

  void mergeWorkerBatch(WorkerBatch &batch) {
    non_missing_matches_ += batch.non_missing_matches;
    batch.item_groups.forEachMutable(
        [this](uint32_t server_id, Domain::Search::SearchResultGroup &src) {
          if (src.entries.empty()) return;
          auto [dst, inserted] = item_groups_.tryEmplace(server_id);
          if (inserted) *dst = std::move(src);
          else moveAppendEntries(dst->entries, src.entries);
        });
    for (auto &[name, src] : batch.creature_groups) {
      if (src.entries.empty()) continue;
      auto [it, inserted] = creature_groups_.try_emplace(name);
      if (inserted) it->second = std::move(src);
      else moveAppendEntries(it->second.entries, src.entries);
    }
    if (!batch.missing_ground_hits.empty()) {
      if (missing_ground_hits_.empty()) {
        missing_ground_hits_.swap(batch.missing_ground_hits);
      } else {
        missing_ground_hits_.insert(missing_ground_hits_.end(),
                                    batch.missing_ground_hits.begin(),
                                    batch.missing_ground_hits.end());
      }
    }
    batch.clear();
  }

  void buildItemScanTable();
  void ensureWorkerPool();
  void stepChunksInline(std::chrono::steady_clock::time_point deadline,
                        ScanSink &main_sink);
  void stepChunksParallel(std::chrono::microseconds budget,
                          std::chrono::steady_clock::time_point deadline,
                          ScanSink &main_sink);

  // Thread-safe const scanning routines operating strictly into sink.
  void processChunk(const ChunkKey &key, ScanSink &sink) const;
  void processTile(const Domain::Tile &tile, bool eval_missing_ground,
                   ScanSink &sink) const;
  void evaluateTileItems(const Domain::Position &pos, const Domain::Tile &tile,
                         ScanSink &sink) const;
  [[nodiscard]] bool evaluateSingleItem(const Domain::Position &pos,
                                        const Domain::Item &item,
                                        std::string_view parent_container_name,
                                        ScanSink &sink) const;
  void evaluateContainerTree(const Domain::Position &pos,
                             const Domain::Item &root_container,
                             ScanSink &sink) const;
  void evaluateCreature(const Domain::Position &pos,
                        const Domain::Creature &creature, ScanSink &sink) const;

  void finalize();
  void appendMissingGroundGroups();

  [[nodiscard]] uint8_t
  lookupItemScanFlags(const Domain::Item &item,
                      uint32_t server_id) const noexcept;
  [[nodiscard]] const Domain::ItemType *
  resolveItemType(const Domain::Item &item) const noexcept;
  [[nodiscard]] Domain::Outfit
  resolveCreatureOutfit(const Domain::Creature &creature) const;
  [[nodiscard]] bool matchesTargetCreature(std::string_view name) const;
  [[nodiscard]] std::vector<Domain::Search::ContainedItemSummary>
  collectContainedItemSummaries(const Domain::Item &container) const;
  [[nodiscard]] Domain::Search::SearchResultGroup &
  getOrCreateItemGroup(ScanSink &sink, uint32_t server_id, uint32_t client_id,
                       uint16_t subtype, const Domain::ItemType *type) const;
  [[nodiscard]] Domain::Search::SearchResultGroup &
  getOrCreateCreatureGroup(ScanSink &sink, const std::string &name,
                           const Domain::Outfit &outfit, bool is_npc) const {
    auto [it, inserted] = sink.creature_groups.try_emplace(name);
    if (inserted) {
      it->second.key_kind = Domain::Search::GroupKeyKind::CreatureName;
      it->second.title = name;
      it->second.creature_name = name;
      it->second.creature_outfit = outfit;
      it->second.is_npc = is_npc;
      it->second.item_id = outfit.lookType;
    }
    return it->second;
  }

  State state_ = State::Idle;
  const Domain::ChunkedMap *map_ = nullptr;
  const Domain::ItemDefinitionStore *item_store_ = nullptr;
  const Services::ClientDataService *client_data_ = nullptr;
  Domain::Search::SearchQuery query_{};
  Domain::Search::SearchProgress progress_{};
  ScanMode mode_{};

  uint32_t single_target_item_id_ = 0;
  bool has_overflow_target_ids_ = false;
  std::vector<uint8_t> item_flags_;
  Core::FlatHashSet<uint32_t> target_item_id_set_;
  std::unordered_set<std::string, TransparentStringHash, std::equal_to<>>
      target_creature_name_set_;

  std::vector<ChunkKey> chunk_keys_;
  std::vector<Domain::Position> selected_positions_;
  size_t cursor_ = 0;

  MissingGroundClassifier missing_ground_classifier_;
  std::vector<MissingGroundClassifier::MissingGroundHit> missing_ground_hits_;
  std::vector<ContainerBfsNode> bfs_queue_;

  Core::FlatHashMap<uint32_t, Domain::Search::SearchResultGroup> item_groups_;
  std::unordered_map<std::string, Domain::Search::SearchResultGroup>
      creature_groups_;
  size_t non_missing_matches_ = 0;

  std::unique_ptr<ChunkWorkerPool> worker_pool_;
  std::vector<WorkerBatch> worker_batches_;

  std::vector<Domain::Search::SearchResultGroup> finalized_groups_;
  size_t finalized_total_matches_ = 0;
};

using MapSearchJob = MapSearchScanner;

} // namespace MapEditor::Services::Search
