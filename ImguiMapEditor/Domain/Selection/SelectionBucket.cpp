#include "SelectionBucket.h"
#include "Domain/Chunk.h"
#include <algorithm>
#include <bit>
#include <limits>

namespace MapEditor::Domain::Selection {

void SelectionBucket::TileSelectionState::addItem(uint32_t stack_index) {
  if (stack_index < 64u) {
    item_mask |= (1ULL << stack_index);
    return;
  }
  auto it = std::lower_bound(overflow_items.begin(), overflow_items.end(),
                             stack_index);
  if (it == overflow_items.end() || *it != stack_index) {
    overflow_items.insert(it, stack_index);
  }
}

void SelectionBucket::TileSelectionState::removeItem(uint32_t stack_index) {
  if (stack_index < 64u) {
    item_mask &= ~(1ULL << stack_index);
    return;
  }
  auto it = std::lower_bound(overflow_items.begin(), overflow_items.end(),
                             stack_index);
  if (it != overflow_items.end() && *it == stack_index) {
    overflow_items.erase(it);
  }
}

void SelectionBucket::reserve(size_t entry_count, size_t tile_count) {
  if (entry_count > 0u) {
    entries_.reserve(entry_count);
  }
  const size_t tcount = (tile_count > 0u) ? tile_count : entry_count;
  if (tcount > 0u) {
    position_index_.reserve(tcount);
  }
}

bool SelectionBucket::add(const SelectionEntry &entry) {
  SelectionEntry normalized = entry;
  normalized.id = normalizeId(entry.id);
  auto [slot, inserted] = entries_.tryEmplace(normalized.id, normalized);
  if (!inserted) {
    return false;
  }

  auto [state, tile_inserted] =
      position_index_.tryEmplace(normalized.id.position);
  switch (normalized.id.type) {
  case EntityType::Ground:
    state->ground = true;
    break;
  case EntityType::Item:
    state->addItem(normalized.id.stack_index);
    break;
  case EntityType::Creature:
    state->creature = true;
    ++creature_count_;
    break;
  case EntityType::Spawn:
    state->spawn = true;
    ++spawn_count_;
    break;
  }

  if (tile_inserted) {
    incrementChunkCount(normalized.id.position);
    updateBoundsOnAdd(normalized.id.position);
  }
  return true;
}

bool SelectionBucket::remove(const EntityId &id) {
  const EntityId normalized = normalizeId(id);
  if (!entries_.erase(normalized)) {
    return false;
  }

  TileSelectionState *state = position_index_.find(normalized.position);
  if (!state) {
    return true;
  }

  switch (normalized.type) {
  case EntityType::Ground:
    state->ground = false;
    state->whole_tile = false;
    break;
  case EntityType::Item:
    state->removeItem(normalized.stack_index);
    break;
  case EntityType::Creature:
    state->creature = false;
    if (creature_count_ > 0u) --creature_count_;
    break;
  case EntityType::Spawn:
    state->spawn = false;
    if (spawn_count_ > 0u) --spawn_count_;
    break;
  }

  if (state->empty()) {
    position_index_.erase(normalized.position);
    decrementChunkCount(normalized.position);
    if (position_index_.empty()) {
      bounds_dirty_ = false;
      cached_min_ = Position{0, 0, 0};
      cached_max_ = Position{0, 0, 0};
    } else {
      markBoundsDirtyIfOnEdge(normalized.position);
    }
  }
  return true;
}

bool SelectionBucket::setWholeTile(const Position &pos,
                                   bool whole_tile) noexcept {
  TileSelectionState *state = position_index_.find(pos);
  if (!state || state->empty() || state->whole_tile == whole_tile) {
    return false;
  }
  state->whole_tile = whole_tile;
  return true;
}

void SelectionBucket::removeAllAt(const Position &pos) {
  const TileSelectionState *state = position_index_.find(pos);
  if (!state) {
    return;
  }

  if (state->ground) {
    entries_.erase(EntityId{pos, EntityType::Ground, 0});
  }
  if (state->creature) {
    if (entries_.erase(EntityId{pos, EntityType::Creature, 0}) &&
        creature_count_ > 0u) {
      --creature_count_;
    }
  }
  if (state->spawn) {
    if (entries_.erase(EntityId{pos, EntityType::Spawn, 0}) && spawn_count_ > 0u) {
      --spawn_count_;
    }
  }

  uint64_t mask = state->item_mask;
  while (mask != 0) {
    const uint32_t idx = static_cast<uint32_t>(std::countr_zero(mask));
    mask &= (mask - 1u);
    entries_.erase(EntityId{pos, EntityType::Item, idx});
  }
  for (uint32_t idx : state->overflow_items) {
    entries_.erase(EntityId{pos, EntityType::Item, idx});
  }

  position_index_.erase(pos);
  decrementChunkCount(pos);

  if (position_index_.empty()) {
    bounds_dirty_ = false;
    cached_min_ = Position{0, 0, 0};
    cached_max_ = Position{0, 0, 0};
  } else {
    markBoundsDirtyIfOnEdge(pos);
  }
}

void SelectionBucket::clear() {
  entries_.clear();
  position_index_.clear();
  chunk_counts_.clear();
  spawn_count_ = 0;
  creature_count_ = 0;
  bounds_dirty_ = false;
  cached_min_ = Position{0, 0, 0};
  cached_max_ = Position{0, 0, 0};
}

bool SelectionBucket::contains(const EntityId &id) const noexcept {
  return entries_.contains(normalizeId(id));
}

const SelectionEntry *SelectionBucket::find(const EntityId &id) const noexcept {
  return entries_.find(normalizeId(id));
}

bool SelectionBucket::hasEntriesAt(const Position &pos) const noexcept {
  const TileSelectionState *state = position_index_.find(pos);
  return state != nullptr && !state->empty();
}

bool SelectionBucket::isGroundSelected(const Position &pos) const noexcept {
  const TileSelectionState *state = position_index_.find(pos);
  return state != nullptr && state->ground;
}

bool SelectionBucket::isItemSelected(const Position &pos,
                                     uint32_t stack_index) const noexcept {
  const TileSelectionState *state = position_index_.find(pos);
  return state != nullptr && state->hasItem(stack_index);
}

bool SelectionBucket::isCreatureSelected(const Position &pos) const noexcept {
  const TileSelectionState *state = position_index_.find(pos);
  return state != nullptr && state->creature;
}

bool SelectionBucket::isSpawnSelected(const Position &pos) const noexcept {
  const TileSelectionState *state = position_index_.find(pos);
  return state != nullptr && state->spawn;
}

bool SelectionBucket::isWholeTileSelected(const Position &pos) const noexcept {
  const TileSelectionState *state = position_index_.find(pos);
  return state != nullptr && state->whole_tile;
}

bool SelectionBucket::isAreaTileSelected(const Position &pos) const noexcept {
  const TileSelectionState *state = position_index_.find(pos);
  return state != nullptr &&
         (state->ground || state->spawn || state->whole_tile);
}

bool SelectionBucket::hasSelectionInChunk(int32_t cx, int32_t cy,
                                          int32_t z) const noexcept {
  const uint32_t *count =
      chunk_counts_.find(packChunkKey(cx, cy, static_cast<int16_t>(z)));
  return count != nullptr && *count > 0u;
}

std::vector<SelectionEntry>
SelectionBucket::getEntriesAt(const Position &pos) const {
  std::vector<SelectionEntry> result;

  const TileSelectionState *state = position_index_.find(pos);
  if (!state) {
    return result;
  }

  const size_t expected =
      (state->ground ? 1u : 0u) + (state->creature ? 1u : 0u) +
      (state->spawn ? 1u : 0u) +
      static_cast<size_t>(std::popcount(state->item_mask)) +
      state->overflow_items.size();
  result.reserve(expected);

  if (state->ground) {
    if (const SelectionEntry *e =
            entries_.find(EntityId{pos, EntityType::Ground, 0})) {
      result.push_back(*e);
    }
  }

  uint64_t mask = state->item_mask;
  while (mask != 0) {
    const uint32_t idx = static_cast<uint32_t>(std::countr_zero(mask));
    mask &= (mask - 1u);
    if (const SelectionEntry *e =
            entries_.find(EntityId{pos, EntityType::Item, idx})) {
      result.push_back(*e);
    }
  }
  for (uint32_t idx : state->overflow_items) {
    if (const SelectionEntry *e =
            entries_.find(EntityId{pos, EntityType::Item, idx})) {
      result.push_back(*e);
    }
  }

  if (state->creature) {
    if (const SelectionEntry *e =
            entries_.find(EntityId{pos, EntityType::Creature, 0})) {
      result.push_back(*e);
    }
  }

  if (state->spawn) {
    if (const SelectionEntry *e =
            entries_.find(EntityId{pos, EntityType::Spawn, 0})) {
      result.push_back(*e);
    }
  }

  return result;
}

std::vector<SelectionEntry> SelectionBucket::getAllEntries() const {
  std::vector<SelectionEntry> result;
  result.reserve(entries_.size());

  entries_.forEach([&result](const EntityId &, const SelectionEntry &entry) {
    result.push_back(entry);
  });

  return result;
}

std::vector<Position> SelectionBucket::getPositions() const {
  std::vector<Position> result;
  result.reserve(position_index_.size());

  position_index_.forEach(
      [&result](const Position &pos, const TileSelectionState &) {
        result.push_back(pos);
      });

  return result;
}

Position SelectionBucket::getMinBound() const noexcept {
  if (position_index_.empty()) {
    return Position{0, 0, 0};
  }
  ensureBoundsValid();
  return cached_min_;
}

Position SelectionBucket::getMaxBound() const noexcept {
  if (position_index_.empty()) {
    return Position{0, 0, 0};
  }
  ensureBoundsValid();
  return cached_max_;
}

std::vector<SelectionEntry>
SelectionBucket::getEntriesOnFloor(int16_t floor) const {
  std::vector<SelectionEntry> result;

  entries_.forEach(
      [floor, &result](const EntityId &id, const SelectionEntry &entry) {
        if (id.position.z == floor) {
          result.push_back(entry);
        }
      });

  return result;
}

std::vector<Position>
SelectionBucket::getPositionsOnFloor(int16_t floor) const {
  std::vector<Position> result;

  position_index_.forEach(
      [floor, &result](const Position &pos, const TileSelectionState &) {
        if (pos.z == floor) {
          result.push_back(pos);
        }
      });

  return result;
}

std::vector<Position> SelectionBucket::getWholeTilePositions() const {
  std::vector<Position> result;

  position_index_.forEach(
      [&result](const Position &pos, const TileSelectionState &state) {
        if (state.whole_tile) {
          result.push_back(pos);
        }
      });

  return result;
}

void SelectionBucket::incrementChunkCount(const Position &pos) {
  ++chunk_counts_[packChunkKey(floorDivChunk(pos.x), floorDivChunk(pos.y),
                               pos.z)];
}

void SelectionBucket::decrementChunkCount(const Position &pos) {
  const uint64_t key =
      packChunkKey(floorDivChunk(pos.x), floorDivChunk(pos.y), pos.z);
  if (uint32_t *count = chunk_counts_.find(key)) {
    if (*count <= 1u) {
      chunk_counts_.erase(key);
    } else {
      --(*count);
    }
  }
}

void SelectionBucket::updateBoundsOnAdd(const Position &pos) noexcept {
  if (position_index_.size() == 1u) {
    cached_min_ = pos;
    cached_max_ = pos;
    bounds_dirty_ = false;
    return;
  }
  if (bounds_dirty_) {
    return;
  }
  cached_min_.x = std::min(cached_min_.x, pos.x);
  cached_min_.y = std::min(cached_min_.y, pos.y);
  cached_min_.z = std::min(cached_min_.z, pos.z);
  cached_max_.x = std::max(cached_max_.x, pos.x);
  cached_max_.y = std::max(cached_max_.y, pos.y);
  cached_max_.z = std::max(cached_max_.z, pos.z);
}

void SelectionBucket::markBoundsDirtyIfOnEdge(const Position &pos) noexcept {
  if (bounds_dirty_) {
    return;
  }
  if (pos.x == cached_min_.x || pos.x == cached_max_.x ||
      pos.y == cached_min_.y || pos.y == cached_max_.y ||
      pos.z == cached_min_.z || pos.z == cached_max_.z) {
    bounds_dirty_ = true;
  }
}

void SelectionBucket::ensureBoundsValid() const noexcept {
  if (!bounds_dirty_) {
    return;
  }
  if (position_index_.empty()) {
    cached_min_ = Position{0, 0, 0};
    cached_max_ = Position{0, 0, 0};
    bounds_dirty_ = false;
    return;
  }

  int32_t min_x = std::numeric_limits<int32_t>::max();
  int32_t min_y = std::numeric_limits<int32_t>::max();
  int16_t min_z = std::numeric_limits<int16_t>::max();
  int32_t max_x = std::numeric_limits<int32_t>::min();
  int32_t max_y = std::numeric_limits<int32_t>::min();
  int16_t max_z = std::numeric_limits<int16_t>::min();

  position_index_.forEach([&](const Position &pos, const TileSelectionState &) {
    min_x = std::min(min_x, pos.x);
    min_y = std::min(min_y, pos.y);
    min_z = std::min(min_z, pos.z);
    max_x = std::max(max_x, pos.x);
    max_y = std::max(max_y, pos.y);
    max_z = std::max(max_z, pos.z);
  });

  cached_min_ = Position{min_x, min_y, min_z};
  cached_max_ = Position{max_x, max_y, max_z};
  bounds_dirty_ = false;
}

} // namespace MapEditor::Domain::Selection
