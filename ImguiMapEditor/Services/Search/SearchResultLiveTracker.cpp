#include "Services/Search/SearchResultLiveTracker.h"

#include <algorithm>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/CreatureType.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Outfit.h"
#include "Domain/Search/SearchSessionState.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"

namespace MapEditor::Services::Search {

namespace {

using Domain::ChunkedMap;
using Domain::Creature;
using Domain::CreatureType;
using Domain::Item;
using Domain::ItemDefinitionStore;
using Domain::ItemFlag;
using Domain::ItemType;
using Domain::Outfit;
using Domain::Position;
using Domain::Spawn;
using Domain::Tile;
using Domain::Search::ContainedItemSummary;
using Domain::Search::SearchResultEntry;
using Domain::Search::SearchResultKind;
using Domain::Search::SearchSessionState;

constexpr uint16_t kMaxContainerBfsDepth = 64u;

struct LiveEntitySnapshot {
  Position pos{};
  const Item *item = nullptr;
  const Creature *creature = nullptr;
  bool is_in_container = false;
  std::string parent_container_name;
};

struct MutatedTileScan {
  Core::FlatHashSet<uint64_t> mutated_keys;
  Core::FlatHashMap<uint64_t, LiveEntitySnapshot> entities;
  Core::FlatHashMap<uint64_t, Position> spawns;
};

[[nodiscard]] constexpr std::string_view
creatureDirectionName(int32_t dir) noexcept {
  switch (dir) {
  case 0: return "North";
  case 1: return "East";
  case 2: return "South";
  case 3: return "West";
  default: return "Unknown";
  }
}

[[nodiscard]] const ItemType *
resolveItemType(const Item &item,
                const ItemDefinitionStore *item_store) noexcept {
  if (const ItemType *type = item.getType()) {
    return type;
  }
  return item_store ? item_store->getItemTypeByServerId(item.getServerId())
                    : nullptr;
}

[[nodiscard]] std::string_view
resolveContainerLabel(const Item &container,
                      const ItemDefinitionStore *item_store) noexcept {
  const ItemType *type = resolveItemType(container, item_store);
  return (type != nullptr && !type->name.empty())
             ? std::string_view(type->name)
             : std::string_view("container");
}

[[nodiscard]] Outfit
resolveCreatureOutfit(const Creature &creature,
                      const ClientDataService *client_data) {
  if (creature.outfit.lookType != 0 || creature.outfit.lookItem != 0 ||
      client_data == nullptr || creature.name.empty()) {
    return creature.outfit;
  }
  if (const CreatureType *ct =
          client_data->getCreatureType(creature.name, creature.is_npc)) {
    return ct->outfit;
  }
  if (const CreatureType *ct =
          client_data->findCreatureTypeAnyKind(creature.name)) {
    return ct->outfit;
  }
  return creature.outfit;
}

[[nodiscard]] std::vector<ContainedItemSummary>
collectContainedSummaries(const Item &container,
                          const ItemDefinitionStore *item_store) {
  std::vector<ContainedItemSummary> summaries;
  if (!container.hasExtendedAttributes()) {
    return summaries;
  }
  const auto &children = container.getContainerItems();
  summaries.reserve(children.size());
  for (const auto &inner : children) {
    if (!inner) {
      continue;
    }
    const ItemType *t = resolveItemType(*inner, item_store);
    const bool is_stackable = t != nullptr && t->isStackable();
    const bool is_chargeable =
        (t != nullptr && (t->hasFlag(ItemFlag::ClientCharges) ||
                          t->extra_chargeable || t->charges > 0)) ||
        inner->getCharges() > 0;
    const uint16_t count =
        is_stackable
            ? inner->getCount()
            : (is_chargeable
                   ? (inner->getCharges() > 0 ? inner->getCharges()
                                              : inner->getCount())
                   : uint16_t{1});
    summaries.push_back({.item_id = inner->getServerId(),
                         .count = count,
                         .is_stackable = is_stackable,
                         .is_chargeable = is_chargeable,
                         .subtype = inner->getSubtype()});
  }
  return summaries;
}

void collectItemTreeSnapshots(
    const Position &pos, const Item &root,
    const ItemDefinitionStore *item_store,
    Core::FlatHashMap<uint64_t, LiveEntitySnapshot> &out_entities) {
  if (const uint64_t id = root.getInstanceId(); id != 0u) {
    auto [slot, inserted] = out_entities.tryEmplace(id);
    (void)inserted;
    *slot = LiveEntitySnapshot{.pos = pos, .item = &root};
  }
  if (!root.isContainer()) {
    return;
  }

  std::vector<std::pair<const Item *, uint16_t>> bfs;
  bfs.reserve(16);
  bfs.emplace_back(&root, uint16_t{0u});
  for (size_t head = 0; head < bfs.size(); ++head) {
    const auto [container, depth] = bfs[head];
    if (!container || depth >= kMaxContainerBfsDepth) {
      continue;
    }
    const std::string_view parent_name =
        resolveContainerLabel(*container, item_store);
    const auto next_depth = static_cast<uint16_t>(depth + 1u);
    for (const auto &child : container->getContainerItems()) {
      if (!child) {
        continue;
      }
      if (const uint64_t cid = child->getInstanceId(); cid != 0u) {
        auto [slot, inserted] = out_entities.tryEmplace(cid);
        (void)inserted;
        *slot = LiveEntitySnapshot{
            .pos = pos,
            .item = child.get(),
            .is_in_container = true,
            .parent_container_name = std::string(parent_name),
        };
      }
      if (next_depth < kMaxContainerBfsDepth && child->isContainer()) {
        bfs.emplace_back(child.get(), next_depth);
      }
    }
  }
}

[[nodiscard]] MutatedTileScan
scanMutatedTiles(const ChunkedMap &map, const ItemDefinitionStore *item_store,
                 std::span<const Position> mutated_positions) {
  MutatedTileScan scan;
  scan.mutated_keys.reserve(mutated_positions.size());
  for (const Position &pos : mutated_positions) {
    if (!scan.mutated_keys.insert(pos.pack())) {
      continue;
    }
    const Tile *tile = map.getTile(pos);
    if (!tile) {
      continue;
    }
    if (const Creature *creature = tile->getCreature()) {
      if (const uint64_t cid = creature->getInstanceId(); cid != 0u) {
        auto [slot, inserted] = scan.entities.tryEmplace(cid);
        (void)inserted;
        *slot = LiveEntitySnapshot{.pos = pos, .creature = creature};
      }
    }
    if (const Spawn *spawn = tile->getSpawn()) {
      if (const uint64_t sid = spawn->getInstanceId(); sid != 0u) {
        scan.spawns[sid] = pos;
      }
    }
    if (const Item *ground = tile->getGround()) {
      collectItemTreeSnapshots(pos, *ground, item_store, scan.entities);
    }
    for (const auto &item_ptr : tile->getItems()) {
      if (item_ptr) {
        collectItemTreeSnapshots(pos, *item_ptr, item_store, scan.entities);
      }
    }
  }
  return scan;
}

[[nodiscard]] bool refreshItemEntryMetadata(
    SearchResultEntry &entry, const LiveEntitySnapshot &live,
    const ItemDefinitionStore *item_store) {
  const Item &item = *live.item;
  bool changed = false;

  const uint16_t uid = item.getUniqueId();
  const uint16_t aid = item.getActionId();
  const uint16_t subtype = item.getSubtype();
  const bool has_ext = item.hasExtendedAttributes();
  const std::string_view text =
      has_ext ? std::string_view(item.getText()) : std::string_view{};
  const ItemType *type = resolveItemType(item, item_store);
  const bool is_teleport =
      entry.kind == SearchResultKind::Teleport ||
      (type != nullptr && type->isTeleport());
  const Position *tp_ptr =
      (has_ext && is_teleport) ? item.getTeleportDestination() : nullptr;
  const std::optional<Position> tp_dest =
      tp_ptr != nullptr ? std::optional<Position>{*tp_ptr} : std::nullopt;

  if (entry.unique_id != uid) { entry.unique_id = uid; changed = true; }
  if (entry.action_id != aid) { entry.action_id = aid; changed = true; }
  if (entry.subtype != subtype) { entry.subtype = subtype; changed = true; }
  if (entry.text != text) { entry.text.assign(text); changed = true; }
  if (entry.teleport_destination != tp_dest) {
    entry.teleport_destination = tp_dest;
    changed = true;
  }
  if (entry.is_in_container != live.is_in_container) {
    entry.is_in_container = live.is_in_container;
    changed = true;
  }
  if (entry.parent_container_name != live.parent_container_name) {
    entry.parent_container_name = live.parent_container_name;
    changed = true;
  }
  if (entry.kind == SearchResultKind::Container) {
    auto summaries = collectContainedSummaries(item, item_store);
    if (entry.container_items != summaries) {
      entry.container_items = std::move(summaries);
      changed = true;
    }
  }
  return changed;
}

[[nodiscard]] bool refreshCreatureEntryMetadata(
    SearchResultEntry &entry, const Creature &creature,
    const ClientDataService *client_data) {
  bool changed = false;
  const std::string display_name =
      creature.name.empty() ? std::string("Unknown Creature") : creature.name;
  const Outfit outfit = resolveCreatureOutfit(creature, client_data);
  const std::string subtitle = std::format(
      "{} | Spawn: {}s | Dir: {}", creature.is_npc ? "NPC" : "Monster",
      creature.spawn_time, creatureDirectionName(creature.direction));

  if (entry.creature_name != display_name) {
    entry.creature_name = display_name;
    changed = true;
  }
  if (entry.is_npc != creature.is_npc) {
    entry.is_npc = creature.is_npc;
    changed = true;
  }
  if (entry.creature_outfit != outfit) {
    entry.creature_outfit = outfit;
    changed = true;
  }
  if (entry.item_id != outfit.lookType) {
    entry.item_id = outfit.lookType;
    changed = true;
  }
  if (entry.subtitle != subtitle) {
    entry.subtitle = subtitle;
    changed = true;
  }
  return changed;
}

[[nodiscard]] bool syncPulseToMovedEntity(SearchSessionState &state,
                                          uint64_t entity_id,
                                          const Position &new_pos) noexcept {
  if (state.canvas_pulse_.active && entity_id != 0u &&
      state.canvas_pulse_.entity_instance_id == entity_id &&
      state.canvas_pulse_.position != new_pos) {
    state.canvas_pulse_.position = new_pos;
    return true;
  }
  return false;
}

[[nodiscard]] bool dismissPulseForEntity(SearchSessionState &state,
                                         uint64_t entity_id) noexcept {
  if (state.canvas_pulse_.active && entity_id != 0u &&
      state.canvas_pulse_.entity_instance_id == entity_id) {
    state.dismissCanvasPulse();
    return true;
  }
  return false;
}

struct ReconcileDelta {
  bool entry_changed = false;
  bool pulse_changed = false;
  std::optional<Position> moved_from;
};

[[nodiscard]] bool isEntityLiveAtPosition(const MutatedTileScan &scan,
                                          uint64_t entity_id,
                                          const Position &pos) noexcept {
  if (entity_id == 0u) {
    return false;
  }
  if (const auto *live = scan.entities.find(entity_id)) {
    return live->pos == pos;
  }
  if (const auto *spos = scan.spawns.find(entity_id)) {
    return *spos == pos;
  }
  return false;
}

[[nodiscard]] bool tileHasUngroundedEntities(const Tile *tile) noexcept {
  return tile != nullptr &&
         (tile->getItemCount() > 0u || tile->hasCreature() ||
          tile->hasSpawn());
}

[[nodiscard]] ReconcileDelta reconcileMissingGroundEntry(
    SearchResultEntry &entry, SearchSessionState &state, const ChunkedMap &map,
    const MutatedTileScan &scan) {
  // MissingGround entries track the ungrounded tile at entry.position, never
  // chasing a moved representative item/creature/spawn onto another tile.
  ReconcileDelta delta{};
  if (!scan.mutated_keys.contains(entry.position.pack())) {
    return delta;
  }

  const Tile *t = map.getTile(entry.position);
  const bool has_ground = (t != nullptr && t->hasGround());
  const bool entity_still_here =
      isEntityLiveAtPosition(scan, entry.entity_instance_id, entry.position);

  bool resolved_or_removed = has_ground;
  if (!has_ground && entry.entity_instance_id != 0u && !entity_still_here) {
    // Representative entity left entry.position. If the tile still contains
    // other ungrounded entities or is an occluded void behind a barrier, the
    // missing-ground problem at entry.position persists; otherwise it is gone.
    const bool still_ungrounded_problem =
        tileHasUngroundedEntities(t) ||
        entry.missing_ground_reason ==
            Domain::Search::MissingGroundReason::OccludedBehindBarrier;
    resolved_or_removed = !still_ungrounded_problem;
  }

  if (entry.is_removed != resolved_or_removed) {
    entry.is_removed = resolved_or_removed;
    delta.entry_changed = true;
  }

  const bool pulse_targets_this =
      state.canvas_pulse_.active &&
      state.canvas_pulse_.kind == SearchResultKind::MissingGround &&
      ((entry.entity_instance_id != 0u &&
        state.canvas_pulse_.entity_instance_id == entry.entity_instance_id) ||
       (entry.entity_instance_id == 0u &&
        state.canvas_pulse_.entity_instance_id == 0u &&
        state.canvas_pulse_.position == entry.position));
  if (pulse_targets_this &&
      (resolved_or_removed ||
       (entry.entity_instance_id != 0u && !entity_still_here))) {
    state.dismissCanvasPulse();
    delta.pulse_changed = true;
  }
  return delta;
}

[[nodiscard]] ReconcileDelta reconcileEntityEntry(
    SearchResultEntry &entry, SearchSessionState &state,
    const ItemDefinitionStore *item_store, const ClientDataService *client_data,
    const MutatedTileScan &scan) {
  ReconcileDelta delta{};
  if (entry.entity_instance_id == 0u) {
    return delta;
  }
  if (const auto *live = scan.entities.find(entry.entity_instance_id)) {
    if (entry.is_removed) {
      entry.is_removed = false;
      delta.entry_changed = true;
    }
    if (entry.position != live->pos) {
      delta.moved_from = entry.position;
      entry.position = live->pos;
      delta.entry_changed = true;
      delta.pulse_changed |=
          syncPulseToMovedEntity(state, entry.entity_instance_id, live->pos);
    }
    if (live->item != nullptr && !entry.isCreature()) {
      delta.entry_changed |=
          refreshItemEntryMetadata(entry, *live, item_store);
    } else if (live->creature != nullptr && entry.isCreature()) {
      delta.entry_changed |=
          refreshCreatureEntryMetadata(entry, *live->creature, client_data);
    }
  } else if (scan.mutated_keys.contains(entry.position.pack())) {
    if (!entry.is_removed) {
      entry.is_removed = true;
      delta.entry_changed = true;
    }
    delta.pulse_changed |=
        dismissPulseForEntity(state, entry.entity_instance_id);
  }
  return delta;
}

} // namespace

void SearchResultLiveTracker::ensureIndex(const SearchSessionState &state) {
  if (indexed_state_ == &state &&
      indexed_results_version_ == state.results_version &&
      indexed_group_count_ == state.groups.size()) {
    return;
  }

  id_index_.clear();
  pos_index_.clear();
  indexed_state_ = &state;
  indexed_results_version_ = state.results_version;
  indexed_group_count_ = state.groups.size();

  if (state.groups.empty()) {
    return;
  }

  id_index_.reserve(state.total_matches);
  pos_index_.reserve(state.total_matches);

  for (uint32_t gi = 0; gi < static_cast<uint32_t>(state.groups.size()); ++gi) {
    const auto &entries = state.groups[gi].entries;
    for (uint32_t ei = 0; ei < static_cast<uint32_t>(entries.size()); ++ei) {
      const SearchResultEntry &entry = entries[ei];
      const EntryRef ref{.group_index = gi, .entry_index = ei};
      if (entry.kind != SearchResultKind::MissingGround &&
          entry.entity_instance_id != 0u) {
        id_index_[entry.entity_instance_id].push_back(ref);
      }
      pos_index_[entry.position.pack()].push_back(ref);
    }
  }
}

void SearchResultLiveTracker::moveEntryInPositionIndex(
    EntryRef ref, const Position &old_pos, const Position &new_pos) {
  const uint64_t old_key = old_pos.pack();
  const uint64_t new_key = new_pos.pack();
  if (old_key == new_key) {
    return;
  }
  if (auto *vec = pos_index_.find(old_key)) {
    std::erase(*vec, ref);
    if (vec->empty()) {
      pos_index_.erase(old_key);
    }
  }
  auto &dst = pos_index_[new_key];
  if (std::ranges::find(dst, ref) == dst.end()) {
    dst.push_back(ref);
  }
}

bool SearchResultLiveTracker::reconcileMutatedTiles(
    SearchSessionState &state, const ChunkedMap &map,
    const ItemDefinitionStore *item_store, const ClientDataService *client_data,
    std::span<const Position> mutated_positions) {
  if (mutated_positions.empty()) {
    return false;
  }
  const bool has_results = state.has_completed_query && !state.groups.empty();
  const bool has_pulse = state.canvas_pulse_.active;
  if (!has_results && !has_pulse) {
    return false;
  }

  const MutatedTileScan scan = scanMutatedTiles(map, item_store, mutated_positions);
  bool any_entry_changed = false;
  bool any_pulse_changed = false;

  if (has_results) {
    ensureIndex(state);

    std::vector<EntryRef> candidates;
    Core::FlatHashSet<uint64_t> seen_candidates;
    auto pushCandidates = [&](const std::vector<EntryRef> *refs) {
      if (!refs) {
        return;
      }
      for (const EntryRef &ref : *refs) {
        const uint64_t key =
            SearchSessionState::packEntryKey(ref.group_index, ref.entry_index);
        if (seen_candidates.insert(key)) {
          candidates.push_back(ref);
        }
      }
    };

    for (const Position &pos : mutated_positions) {
      pushCandidates(pos_index_.find(pos.pack()));
    }
    scan.entities.forEach([&](uint64_t id, const LiveEntitySnapshot &) {
      pushCandidates(id_index_.find(id));
    });
    scan.spawns.forEach([&](uint64_t id, const Position &) {
      pushCandidates(id_index_.find(id));
    });

    for (const EntryRef &ref : candidates) {
      if (ref.group_index >= state.groups.size() ||
          ref.entry_index >= state.groups[ref.group_index].entries.size()) {
        continue;
      }
      SearchResultEntry &entry =
          state.groups[ref.group_index].entries[ref.entry_index];
      const ReconcileDelta delta =
          (entry.kind == SearchResultKind::MissingGround)
              ? reconcileMissingGroundEntry(entry, state, map, scan)
              : reconcileEntityEntry(entry, state, item_store, client_data, scan);
      if (delta.moved_from.has_value()) {
        moveEntryInPositionIndex(ref, *delta.moved_from, entry.position);
      }
      any_entry_changed |= delta.entry_changed;
      any_pulse_changed |= delta.pulse_changed;
    }
  }

  // Defensive pulse reconciliation even if pulse target was not indexed in groups.
  if (state.canvas_pulse_.active) {
    const uint64_t pid = state.canvas_pulse_.entity_instance_id;
    if (state.canvas_pulse_.kind == SearchResultKind::MissingGround) {
      if (scan.mutated_keys.contains(state.canvas_pulse_.position.pack())) {
        const Tile *t = map.getTile(state.canvas_pulse_.position);
        const bool fixed = (t != nullptr && t->hasGround());
        const bool lost_entity =
            pid != 0u &&
            !isEntityLiveAtPosition(scan, pid, state.canvas_pulse_.position);
        if (fixed || lost_entity) {
          state.dismissCanvasPulse();
          any_pulse_changed = true;
        }
      }
    } else if (pid != 0u) {
      if (const auto *live = scan.entities.find(pid)) {
        any_pulse_changed |= syncPulseToMovedEntity(state, pid, live->pos);
      } else if (const auto *spos = scan.spawns.find(pid)) {
        any_pulse_changed |= syncPulseToMovedEntity(state, pid, *spos);
      } else if (scan.mutated_keys.contains(
                     state.canvas_pulse_.position.pack())) {
        state.dismissCanvasPulse();
        any_pulse_changed = true;
      }
    }
  }

  if (any_entry_changed) {
    ++state.live_revision;
  }
  return any_entry_changed || any_pulse_changed;
}

bool SearchResultLiveTracker::reconcileTrackedEntries(
    SearchSessionState &state, const ChunkedMap &map,
    const ItemDefinitionStore *item_store,
    const ClientDataService *client_data) {
  const bool has_results = state.has_completed_query && !state.groups.empty();
  const bool has_pulse = state.canvas_pulse_.active;
  if (!has_results && !has_pulse) {
    return false;
  }

  std::vector<Position> tracked_positions;
  Core::FlatHashSet<uint64_t> seen;
  const size_t reserve_count =
      (has_results ? state.total_matches : 0u) + (has_pulse ? 1u : 0u);
  tracked_positions.reserve(reserve_count);
  seen.reserve(reserve_count);

  if (has_results) {
    for (const auto &group : state.groups) {
      for (const auto &entry : group.entries) {
        if (seen.insert(entry.position.pack())) {
          tracked_positions.push_back(entry.position);
        }
      }
    }
  }
  if (has_pulse && seen.insert(state.canvas_pulse_.position.pack())) {
    tracked_positions.push_back(state.canvas_pulse_.position);
  }
  return reconcileMutatedTiles(state, map, item_store, client_data,
                               tracked_positions);
}

} // namespace MapEditor::Services::Search
