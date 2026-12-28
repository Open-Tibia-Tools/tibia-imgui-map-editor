#include "Services/Preview/ActiveStrokeDiffTracker.h"

#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/History/TileSnapshot.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Utils/HashUtils.h"
#include <algorithm>
#include <array>
#include <utility>

namespace MapEditor::Services::Preview {

namespace {

[[nodiscard]] bool sameCreature(const Domain::Creature &a,
                                const Domain::Creature &b) noexcept {
  return a.name == b.name && a.direction == b.direction &&
         a.is_npc == b.is_npc && a.outfit.lookType == b.outfit.lookType &&
         a.outfit.lookItem == b.outfit.lookItem;
}

[[nodiscard]] bool sameRemovedItem(const Domain::Item &a,
                                   const Domain::Item &b) noexcept {
  return a.getServerId() == b.getServerId() && a.getSubtype() == b.getSubtype();
}

void resolveItemType(Domain::Item &item, const ClientDataService *clientData) {
  if (!clientData) {
    return;
  }
  if (const auto *type = clientData->getItemTypeByServerId(item.getServerId())) {
    item.setType(type);
    item.setClientId(type->client_id);
  }
}

void resolveCreatureOutfit(Domain::Creature &creature,
                           const ClientDataService *clientData) {
  if (!clientData) {
    return;
  }
  if (const auto *outfit = clientData->resolveCreatureDisplayOutfitPtr(
          &creature.outfit, creature.name, creature.is_npc)) {
    creature.setOutfit(*outfit);
  }
}

[[nodiscard]] uint64_t hashLiveTileContent(const Domain::Tile *tile) noexcept {
  uint64_t h = Utils::kFnv64OffsetBasis;
  auto mix = [&h](uint64_t v) noexcept { h = Utils::fnv1a64Mix(h, v); };
  if (!tile) {
    return h;
  }
  mix(1u);
  if (const auto *g = tile->getGround()) {
    mix(2u);
    mix(g->getServerId());
    mix(g->getSubtype());
  }
  const auto &items = tile->getItems();
  mix(items.size());
  for (const auto &it : items) {
    if (!it) {
      mix(0u);
      continue;
    }
    mix(it->getServerId());
    mix(it->getSubtype());
  }
  auto mixCreature = [&](uint64_t tag, const Domain::Creature *c) noexcept {
    if (!c) {
      return;
    }
    mix(tag);
    Utils::fnv1a64MixString(h, c->name);
    mix(static_cast<uint64_t>(c->direction));
    mix(c->is_npc ? 1u : 0u);
    mix(c->outfit.lookType);
    mix(c->outfit.lookItem);
  };
  mixCreature(3u, tile->getMonster());
  mixCreature(4u, tile->getNpc());
  return h;
}

[[nodiscard]] uint64_t chunkKeyFor(const Domain::Position &pos) noexcept {
  return Domain::packChunkKey(Domain::floorDivChunk(pos.x),
                              Domain::floorDivChunk(pos.y), pos.z);
}

} // namespace

bool ActiveStrokeTile::equalsForDiff(
    const ActiveStrokeTile &other) const noexcept {
  if (pos != other.pos || ground_role != other.ground_role ||
      item_roles != other.item_roles || monster_role != other.monster_role ||
      npc_role != other.npc_role ||
      live_content_hash != other.live_content_hash ||
      is_primary_footprint != other.is_primary_footprint ||
      is_deleted_to_void != other.is_deleted_to_void ||
      has_primary != other.has_primary ||
      has_autoborder != other.has_autoborder || has_alert != other.has_alert) {
    return false;
  }
  if (removed_ground.has_value() != other.removed_ground.has_value()) {
    return false;
  }
  if (removed_ground.has_value() &&
      !sameRemovedItem(*removed_ground, *other.removed_ground)) {
    return false;
  }
  if (removed_items.size() != other.removed_items.size()) {
    return false;
  }
  for (size_t i = 0; i < removed_items.size(); ++i) {
    if (!sameRemovedItem(removed_items[i], other.removed_items[i])) {
      return false;
    }
  }
  if (removed_monster.has_value() != other.removed_monster.has_value()) {
    return false;
  }
  if (removed_monster.has_value() &&
      !sameCreature(*removed_monster, *other.removed_monster)) {
    return false;
  }
  if (removed_npc.has_value() != other.removed_npc.has_value()) {
    return false;
  }
  if (removed_npc.has_value() &&
      !sameCreature(*removed_npc, *other.removed_npc)) {
    return false;
  }
  return true;
}

bool ActiveStrokeDiffTracker::supportsBrushType(
    ::MapEditor::Brushes::BrushType type) noexcept {
  switch (type) {
  case ::MapEditor::Brushes::BrushType::Ground:
  case ::MapEditor::Brushes::BrushType::Border:
  case ::MapEditor::Brushes::BrushType::Wall:
  case ::MapEditor::Brushes::BrushType::WallDecoration:
  case ::MapEditor::Brushes::BrushType::Table:
  case ::MapEditor::Brushes::BrushType::Carpet:
  case ::MapEditor::Brushes::BrushType::OptionalBorder:
  case ::MapEditor::Brushes::BrushType::Raw:
  case ::MapEditor::Brushes::BrushType::Doodad:
  case ::MapEditor::Brushes::BrushType::Door:
  case ::MapEditor::Brushes::BrushType::Creature:
  case ::MapEditor::Brushes::BrushType::Eraser:
    return true;
  case ::MapEditor::Brushes::BrushType::Spawn:
  case ::MapEditor::Brushes::BrushType::House:
  case ::MapEditor::Brushes::BrushType::HouseExit:
  case ::MapEditor::Brushes::BrushType::Waypoint:
  case ::MapEditor::Brushes::BrushType::TownTemple:
  case ::MapEditor::Brushes::BrushType::Flag:
  case ::MapEditor::Brushes::BrushType::Zone:
  case ::MapEditor::Brushes::BrushType::Placeholder:
    return false;
  }
  return false;
}

void ActiveStrokeDiffTracker::beginStroke(
    ::MapEditor::Brushes::BrushType brushType, bool isEraseStroke,
    const Domain::ChunkedMap *map,
    const Domain::History::HistoryManager *history,
    const ClientDataService *clientData) {
  const bool hadTiles = !tiles_.empty();
  tiles_.clear();
  pos_to_index_.clear();
  touched_chunks_.clear();
  painted_positions_.clear();
  before_cache_.clear();
  primary_tile_count_ = 0u;
  alert_tile_count_ = 0u;
  first_touched_tile_ = Domain::Position{0, 0, 0};
  world_min_tile_ = Domain::Position{0, 0, 0};
  world_max_tile_ = Domain::Position{0, 0, 0};

  brush_type_ = brushType;
  is_erase_stroke_ = isEraseStroke || (brushType == ::MapEditor::Brushes::BrushType::Eraser);
  map_ = map;
  history_ = history;
  client_data_ = clientData;
  active_ = (map_ != nullptr && history_ != nullptr &&
             supportsBrushType(brushType));

  if (hadTiles || active_) {
    bumpRevision();
  }
}

void ActiveStrokeDiffTracker::endStroke() noexcept {
  const bool hadState = active_ || !tiles_.empty();
  active_ = false;
  is_erase_stroke_ = false;
  brush_type_ = ::MapEditor::Brushes::BrushType::Placeholder;
  map_ = nullptr;
  history_ = nullptr;
  client_data_ = nullptr;
  primary_tile_count_ = 0u;
  alert_tile_count_ = 0u;
  first_touched_tile_ = Domain::Position{0, 0, 0};
  world_min_tile_ = Domain::Position{0, 0, 0};
  world_max_tile_ = Domain::Position{0, 0, 0};

  tiles_.clear();
  pos_to_index_.clear();
  touched_chunks_.clear();
  painted_positions_.clear();
  before_cache_.clear();

  if (hadState) {
    bumpRevision();
  }
}

void ActiveStrokeDiffTracker::markPaintedPosition(const Domain::Position &pos) {
  if (!active_) {
    return;
  }
  painted_positions_.insert(pos.pack());
}

void ActiveStrokeDiffTracker::setPaintedPositions(
    std::span<const Domain::Position> painted) {
  if (!active_) {
    return;
  }
  painted_positions_.clear();
  painted_positions_.reserve(painted.size());
  for (const auto &p : painted) {
    painted_positions_.insert(p.pack());
  }
}

void ActiveStrokeDiffTracker::onTilesMutated(
    std::span<const Domain::Position> changedPositions,
    std::span<const Domain::Position> newlyPainted) {
  if (!active_ || !map_ || !history_) {
    return;
  }

  for (const auto &p : newlyPainted) {
    painted_positions_.insert(p.pack());
  }
  if (changedPositions.empty()) {
    return;
  }

  bool anyChanged = false;
  for (const auto &pos : changedPositions) {
    const BeforeTileState *before = getOrLoadBeforeState(pos);
    if (!before) {
      continue;
    }
    ActiveStrokeTile candidate;
    if (buildTileDiff(pos, *before, candidate)) {
      anyChanged |= upsertTile(std::move(candidate));
    } else {
      anyChanged |= eraseTile(pos);
    }
  }

  if (anyChanged) {
    bumpRevision();
  }
}

const ActiveStrokeTile *
ActiveStrokeDiffTracker::findTile(const Domain::Position &pos) const noexcept {
  const size_t *idx = pos_to_index_.find(pos.pack());
  return idx ? &tiles_[*idx] : nullptr;
}

bool ActiveStrokeDiffTracker::hasTargetsInChunk(int32_t cx, int32_t cy,
                                                int16_t z) const noexcept {
  const uint32_t *count = touched_chunks_.find(Domain::packChunkKey(cx, cy, z));
  return count != nullptr && *count > 0u;
}

const ActiveStrokeDiffTracker::BeforeTileState *
ActiveStrokeDiffTracker::getOrLoadBeforeState(const Domain::Position &pos) {
  const uint64_t key = pos.pack();
  if (const auto *cached = before_cache_.find(key)) {
    return cached;
  }

  const Domain::History::TileSnapshot *snap =
      history_->findPendingBeforeSnapshot(pos);
  if (!snap) {
    return nullptr;
  }

  BeforeTileState state;
  if (!snap->isEmpty()) {
    if (auto restored = snap->restore()) {
      if (const auto *g = restored->getGround()) {
        state.had_content = true;
        state.ground_key = ItemKey{g->getServerId(),
                                   static_cast<uint16_t>(g->getSubtype())};
        if (is_erase_stroke_) {
          Domain::Item copy(*g);
          resolveItemType(copy, client_data_);
          state.ground_item = std::move(copy);
        }
      }
      const auto &rItems = restored->getItems();
      state.item_keys.reserve(rItems.size());
      if (is_erase_stroke_) {
        state.items.reserve(rItems.size());
      }
      for (const auto &it : rItems) {
        if (!it) {
          continue;
        }
        state.had_content = true;
        state.item_keys.push_back(
            ItemKey{it->getServerId(), static_cast<uint16_t>(it->getSubtype())});
        if (is_erase_stroke_) {
          Domain::Item copy(*it);
          resolveItemType(copy, client_data_);
          state.items.push_back(std::move(copy));
        }
      }
      auto loadCreature = [&](const Domain::Creature *c,
                              std::optional<Domain::Creature> &dst) {
        if (!c) {
          return;
        }
        state.had_content = true;
        Domain::Creature copy(*c);
        copy.setPosition(pos);
        dst = std::move(copy);
      };
      loadCreature(restored->getMonster(), state.monster);
      loadCreature(restored->getNpc(), state.npc);
    }
  }

  auto [val, inserted] = before_cache_.tryEmplace(key, std::move(state));
  (void)inserted;
  return val;
}

bool ActiveStrokeDiffTracker::buildTileDiff(const Domain::Position &pos,
                                            const BeforeTileState &before,
                                            ActiveStrokeTile &out) const {
  const Domain::Tile *after = map_->getTile(pos);
  const bool inFootprint = painted_positions_.contains(pos.pack());
  const PreviewItemRole addedRole =
      is_erase_stroke_
          ? PreviewItemRole::AutoBorderDelta
          : (inFootprint ? PreviewItemRole::Primary
                         : PreviewItemRole::AutoBorderDelta);

  out.pos = pos;
  out.is_primary_footprint = inFootprint;
  out.live_content_hash = hashLiveTileContent(after);

  // 1. Ground diff
  const Domain::Item *afterGround = after ? after->getGround() : nullptr;
  const bool sameGround =
      (afterGround != nullptr) == before.ground_key.has_value() &&
      (!afterGround ||
       (afterGround->getServerId() == before.ground_key->server_id &&
        static_cast<uint16_t>(afterGround->getSubtype()) ==
            before.ground_key->subtype));

  if (afterGround && !sameGround) {
    out.ground_role = addedRole;
    out.has_primary = true;
    out.has_autoborder |= (addedRole == PreviewItemRole::AutoBorderDelta);
  }
  if (is_erase_stroke_ && before.ground_item.has_value() && !sameGround) {
    out.removed_ground = *before.ground_item;
    out.has_alert = true;
  }

  // 2. Stack items multiset diff on (server_id, subtype)
  const size_t beforeCount = before.item_keys.size();
  std::array<uint8_t, 32> stackBeforeMatched{};
  std::vector<uint8_t> heapBeforeMatched;
  uint8_t *beforeMatched = stackBeforeMatched.data();
  if (beforeCount > stackBeforeMatched.size()) {
    heapBeforeMatched.assign(beforeCount, 0u);
    beforeMatched = heapBeforeMatched.data();
  }

  if (after) {
    const auto &afterItems = after->getItems();
    out.item_roles.assign(afterItems.size(), PreviewItemRole::ContextExisting);
    for (size_t idx = 0; idx < afterItems.size(); ++idx) {
      const auto &item = afterItems[idx];
      if (!item) {
        continue;
      }
      const uint32_t sid = item->getServerId();
      const uint16_t sub = static_cast<uint16_t>(item->getSubtype());
      bool matched = false;
      for (size_t i = 0; i < beforeCount; ++i) {
        if (beforeMatched[i] == 0u && before.item_keys[i].server_id == sid &&
            before.item_keys[i].subtype == sub) {
          beforeMatched[i] = 1u;
          matched = true;
          break;
        }
      }
      if (!matched) {
        out.item_roles[idx] = addedRole;
        out.has_primary = true;
        out.has_autoborder |= (addedRole == PreviewItemRole::AutoBorderDelta);
      }
    }
  }

  if (is_erase_stroke_) {
    for (size_t i = 0; i < beforeCount && i < before.items.size(); ++i) {
      if (beforeMatched[i] == 0u) {
        out.removed_items.push_back(before.items[i]);
        out.has_alert = true;
      }
    }
  }

  // 3. Independent Monster & NPC diff (preserves dual Monster+NPC tiles)
  auto diffCreatureSlot = [&](const Domain::Creature *afterC,
                              const std::optional<Domain::Creature> &beforeC,
                              PreviewItemRole &outRole,
                              std::optional<Domain::Creature> &outRemoved) {
    const bool same = (afterC != nullptr) == beforeC.has_value() &&
                      (!afterC || sameCreature(*afterC, *beforeC));
    if (afterC && !same) {
      outRole = addedRole;
      out.has_primary = true;
      out.has_autoborder |= (addedRole == PreviewItemRole::AutoBorderDelta);
    }
    if (is_erase_stroke_ && beforeC.has_value() && !same) {
      Domain::Creature removedCopy(*beforeC);
      resolveCreatureOutfit(removedCopy, client_data_);
      outRemoved = std::move(removedCopy);
      out.has_alert = true;
    }
  };
  diffCreatureSlot(after ? after->getMonster() : nullptr, before.monster,
                   out.monster_role, out.removed_monster);
  diffCreatureSlot(after ? after->getNpc() : nullptr, before.npc, out.npc_role,
                   out.removed_npc);

  // 4. Deleted-to-void detection on Erase strokes
  const bool afterHasContent =
      after != nullptr &&
      (after->getGround() != nullptr || !after->getItems().empty() ||
       after->hasMonster() || after->hasNpc());
  if (is_erase_stroke_ && before.had_content && !afterHasContent) {
    out.is_deleted_to_void = true;
    out.has_alert = true;
  }

  return out.has_primary || out.has_alert;
}

bool ActiveStrokeDiffTracker::upsertTile(ActiveStrokeTile &&tile) {
  const uint64_t key = tile.pos.pack();
  if (size_t *existingIdx = pos_to_index_.find(key)) {
    ActiveStrokeTile &cur = tiles_[*existingIdx];
    if (cur.equalsForDiff(tile)) {
      return false;
    }
    if (cur.has_primary != tile.has_primary) {
      if (tile.has_primary) {
        ++primary_tile_count_;
      } else {
        --primary_tile_count_;
      }
    }
    if (cur.has_alert != tile.has_alert) {
      if (tile.has_alert) {
        ++alert_tile_count_;
      } else {
        --alert_tile_count_;
      }
    }
    cur = std::move(tile);
    return true;
  }

  const Domain::Position pos = tile.pos;
  const size_t newIdx = tiles_.size();
  if (tile.has_primary) {
    ++primary_tile_count_;
  }
  if (tile.has_alert) {
    ++alert_tile_count_;
  }
  tiles_.push_back(std::move(tile));
  pos_to_index_[key] = newIdx;

  const uint64_t ckey = chunkKeyFor(pos);
  ++touched_chunks_[ckey];

  if (newIdx == 0u) {
    first_touched_tile_ = pos;
    world_min_tile_ = pos;
    world_max_tile_ = pos;
  } else {
    world_min_tile_.x = std::min(world_min_tile_.x, pos.x);
    world_min_tile_.y = std::min(world_min_tile_.y, pos.y);
    world_min_tile_.z = std::min(world_min_tile_.z, pos.z);
    world_max_tile_.x = std::max(world_max_tile_.x, pos.x);
    world_max_tile_.y = std::max(world_max_tile_.y, pos.y);
    world_max_tile_.z = std::max(world_max_tile_.z, pos.z);
  }
  return true;
}

bool ActiveStrokeDiffTracker::eraseTile(const Domain::Position &pos) {
  const uint64_t key = pos.pack();
  const size_t *idxPtr = pos_to_index_.find(key);
  if (!idxPtr) {
    return false;
  }
  const size_t idx = *idxPtr;
  const ActiveStrokeTile &removed = tiles_[idx];
  if (removed.has_primary && primary_tile_count_ > 0u) {
    --primary_tile_count_;
  }
  if (removed.has_alert && alert_tile_count_ > 0u) {
    --alert_tile_count_;
  }

  const uint64_t ckey = chunkKeyFor(pos);
  if (uint32_t *cnt = touched_chunks_.find(ckey)) {
    if (*cnt <= 1u) {
      touched_chunks_.erase(ckey);
    } else {
      --(*cnt);
    }
  }

  const bool onBoundary =
      pos.x == world_min_tile_.x || pos.x == world_max_tile_.x ||
      pos.y == world_min_tile_.y || pos.y == world_max_tile_.y ||
      pos.z == world_min_tile_.z || pos.z == world_max_tile_.z ||
      pos == first_touched_tile_;

  const size_t lastIdx = tiles_.size() - 1u;
  if (idx != lastIdx) {
    tiles_[idx] = std::move(tiles_[lastIdx]);
    pos_to_index_[tiles_[idx].pos.pack()] = idx;
  }
  tiles_.pop_back();
  pos_to_index_.erase(key);

  if (tiles_.empty()) {
    first_touched_tile_ = Domain::Position{0, 0, 0};
    world_min_tile_ = Domain::Position{0, 0, 0};
    world_max_tile_ = Domain::Position{0, 0, 0};
  } else if (onBoundary) {
    if (pos == first_touched_tile_) {
      first_touched_tile_ = tiles_.front().pos;
    }
    recomputeBounds();
  }
  return true;
}

void ActiveStrokeDiffTracker::recomputeBounds() noexcept {
  if (tiles_.empty()) {
    world_min_tile_ = Domain::Position{0, 0, 0};
    world_max_tile_ = Domain::Position{0, 0, 0};
    return;
  }
  world_min_tile_ = tiles_.front().pos;
  world_max_tile_ = tiles_.front().pos;
  for (size_t i = 1u; i < tiles_.size(); ++i) {
    const auto &p = tiles_[i].pos;
    world_min_tile_.x = std::min(world_min_tile_.x, p.x);
    world_min_tile_.y = std::min(world_min_tile_.y, p.y);
    world_min_tile_.z = std::min(world_min_tile_.z, p.z);
    world_max_tile_.x = std::max(world_max_tile_.x, p.x);
    world_max_tile_.y = std::max(world_max_tile_.y, p.y);
    world_max_tile_.z = std::max(world_max_tile_.z, p.z);
  }
}

void ActiveStrokeDiffTracker::bumpRevision() noexcept {
  if (++stroke_diff_revision_ == 0u) {
    stroke_diff_revision_ = 1u;
  }
}

} // namespace MapEditor::Services::Preview
