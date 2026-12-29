#include "Services/Preview/ActiveStrokeDiffTracker.h"

#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/History/TileSnapshot.h"
#include "Domain/ItemType.h"
#include "Domain/IClientDataProvider.h"
#include <array>
#include <bit>
#include <utility>

namespace MapEditor::Services::Preview {

namespace {

[[nodiscard]] bool sameCreature(const Domain::Creature &a,
                                const Domain::Creature &b) noexcept {
  return a.name == b.name && a.direction == b.direction &&
         a.is_npc == b.is_npc && a.outfit.lookType == b.outfit.lookType &&
         a.outfit.lookItem == b.outfit.lookItem;
}

void resolveItemType(Domain::Item &item, const Domain::IClientDataProvider *clientData) {
  if (!clientData) return;
  if (const auto *type = clientData->getItemTypeByServerId(item.getServerId())) {
    item.setType(type);
    item.setClientId(type->client_id);
  }
}

void resolveCreatureOutfit(Domain::Creature &creature,
                           const Domain::IClientDataProvider *clientData) {
  if (!clientData) return;
  if (const auto *outfit = clientData->resolveCreatureDisplayOutfitPtr(
          &creature.outfit, creature.name, creature.is_npc)) {
    creature.setOutfit(*outfit);
  }
}

[[nodiscard]] bool tileHasVisualContent(const Domain::Tile *tile) noexcept {
  return tile != nullptr &&
         (tile->getGround() != nullptr || !tile->getItems().empty() ||
          tile->hasMonster() || tile->hasNpc());
}

} // namespace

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
    const Domain::IClientDataProvider *clientData) {
  const bool hadTiles = !touched_mask_.empty();
  touched_mask_.clear();
  painted_mask_.clear();
  dirty_mask_.clear();
  tiles_.clear();
  pos_to_slot_.clear();
  before_tiles_.clear();
  primary_tile_count_ = 0u;
  alert_tile_count_ = 0u;
  has_first_touched_ = false;
  first_touched_tile_ = Domain::Position{0, 0, 0};

  brush_type_ = brushType;
  is_erase_stroke_ =
      isEraseStroke || (brushType == ::MapEditor::Brushes::BrushType::Eraser);
  map_ = map;
  history_ = history;
  client_data_ = clientData;
  active_ = (map_ != nullptr && history_ != nullptr &&
             supportsBrushType(brushType));

  if (hadTiles || active_) bumpRevision();
}

void ActiveStrokeDiffTracker::endStroke() noexcept {
  const bool hadState = active_ || !touched_mask_.empty();
  active_ = false;
  is_erase_stroke_ = false;
  has_first_touched_ = false;
  brush_type_ = ::MapEditor::Brushes::BrushType::Placeholder;
  map_ = nullptr;
  history_ = nullptr;
  client_data_ = nullptr;
  first_touched_tile_ = Domain::Position{0, 0, 0};

  touched_mask_.clear();
  painted_mask_.clear();
  dirty_mask_.clear();
  tiles_.clear();
  pos_to_slot_.clear();
  before_tiles_.clear();
  primary_tile_count_ = 0u;
  alert_tile_count_ = 0u;

  if (hadState) bumpRevision();
}

void ActiveStrokeDiffTracker::markPaintedPosition(const Domain::Position &pos) {
  if (!active_) return;
  (void)painted_mask_.set(pos);
}

void ActiveStrokeDiffTracker::setPaintedPositions(
    std::span<const Domain::Position> painted) {
  if (!active_) return;
  painted_mask_.clear();
  for (const auto &p : painted) {
    (void)painted_mask_.set(p);
  }
}

void ActiveStrokeDiffTracker::onTilesMutated(
    std::span<const Domain::Position> changedPositions,
    std::span<const Domain::Position> newlyPainted) {
  if (!active_ || !map_ || !history_) return;

  for (const auto &p : newlyPainted) {
    (void)painted_mask_.set(p);
  }
  if (changedPositions.empty()) return;

  bool any_change = false;
  bool cleared_first = false;
  for (const auto &pos : changedPositions) {
    const auto beforeHash = history_->findPendingBeforeVisualHash(pos);
    const uint64_t afterHash =
        Domain::History::TileSnapshot::computeVisualContentHash(
            map_->getTile(pos));
    if (!beforeHash.has_value() || *beforeHash == afterHash) {
      const bool removed_touched = touched_mask_.clear(pos);
      if (is_erase_stroke_) {
        (void)painted_mask_.clear(pos);
      }
      (void)dirty_mask_.clear(pos);
      const bool removed_cached = eraseCachedTile(pos);
      if (removed_touched || removed_cached) {
        any_change = true;
        if (has_first_touched_ && pos == first_touched_tile_) {
          cleared_first = true;
        }
      }
      continue;
    }

    if (!has_first_touched_) {
      first_touched_tile_ = pos;
      has_first_touched_ = true;
    }
    (void)touched_mask_.set(pos);
    (void)dirty_mask_.set(pos);
    any_change = true;
  }

  if (touched_mask_.empty()) {
    has_first_touched_ = false;
    first_touched_tile_ = Domain::Position{0, 0, 0};
  } else if (cleared_first) {
    refreshFirstTouchedTile();
  }
  if (any_change) bumpRevision();
}

void ActiveStrokeDiffTracker::clearTouchedPositions(
    std::span<const Domain::Position> positions) {
  if (!active_ || positions.empty()) return;
  bool any_removed = false;
  bool cleared_first = false;
  for (const auto &pos : positions) {
    const bool removed_touched = touched_mask_.clear(pos);
    (void)painted_mask_.clear(pos);
    (void)dirty_mask_.clear(pos);
    const bool removed_cached = eraseCachedTile(pos);
    if (removed_touched || removed_cached) {
      any_removed = true;
      if (has_first_touched_ && pos == first_touched_tile_) {
        cleared_first = true;
      }
    }
  }
  if (touched_mask_.empty()) {
    has_first_touched_ = false;
    first_touched_tile_ = Domain::Position{0, 0, 0};
  } else if (cleared_first) {
    refreshFirstTouchedTile();
  }
  if (any_removed) bumpRevision();
}

bool ActiveStrokeDiffTracker::hasAnyPrimary() const noexcept {
  if (!active_ || touched_mask_.empty()) return false;
  if (!is_erase_stroke_) {
    return dirty_mask_.empty() ? (primary_tile_count_ > 0u) : true;
  }
  if (primary_tile_count_ > 0u) return true;
  if (dirty_mask_.empty()) return false;
  return touched_mask_.tileCount() > painted_mask_.tileCount();
}

bool ActiveStrokeDiffTracker::hasAnyAlert() const noexcept {
  if (!active_ || !is_erase_stroke_ || touched_mask_.empty()) return false;
  if (alert_tile_count_ > 0u) return true;
  return !dirty_mask_.empty();
}

const ActiveStrokeTile *
ActiveStrokeDiffTracker::findTile(const Domain::Position &pos) {
  if (!active_ || !touched_mask_.contains(pos)) return nullptr;
  if (dirty_mask_.contains(pos)) {
    materializeTile(pos);
  }
  return findCachedTile(pos);
}

const ActiveStrokeTile *
ActiveStrokeDiffTracker::findCachedTile(
    const Domain::Position &pos) const noexcept {
  if (!active_) return nullptr;
  const size_t *slot = pos_to_slot_.find(pos.pack());
  return slot ? &tiles_[*slot] : nullptr;
}

bool ActiveStrokeDiffTracker::hasTargetsInChunk(int32_t cx, int32_t cy,
                                                int16_t z) const noexcept {
  return active_ && touched_mask_.findChunk(cx, cy, z) != nullptr;
}

std::optional<const Domain::Tile *>
ActiveStrokeDiffTracker::getOrLoadBeforeTile(const Domain::Position &pos) {
  const uint64_t key = pos.pack();
  if (const auto *cached = before_tiles_.find(key)) {
    return cached->get();
  }
  const auto bytes = history_->findPendingBeforeBytes(pos);
  if (!bytes.has_value()) {
    return std::nullopt;
  }
  std::unique_ptr<Domain::Tile> restored =
      bytes->empty() ? nullptr
                     : Domain::History::TileSnapshot::restoreFromBytes(*bytes);
  auto [slot, inserted] = before_tiles_.tryEmplace(key, std::move(restored));
  (void)inserted;
  return slot->get();
}

bool ActiveStrokeDiffTracker::buildTileDiff(const Domain::Position &pos,
                                            const Domain::Tile *before,
                                            ActiveStrokeTile &out) const {
  const Domain::Tile *after = map_->getTile(pos);
  const bool inFootprint = painted_mask_.contains(pos);
  const PreviewItemRole addedRole =
      is_erase_stroke_
          ? PreviewItemRole::AutoBorderDelta
          : (inFootprint ? PreviewItemRole::Primary
                         : PreviewItemRole::AutoBorderDelta);

  out.pos = pos;
  out.is_primary_footprint = inFootprint;

  // 1. Ground diff
  const Domain::Item *beforeGround = before ? before->getGround() : nullptr;
  const Domain::Item *afterGround = after ? after->getGround() : nullptr;
  const bool sameGround =
      (afterGround != nullptr) == (beforeGround != nullptr) &&
      (!afterGround ||
       (afterGround->getServerId() == beforeGround->getServerId() &&
        static_cast<uint16_t>(afterGround->getSubtype()) ==
            static_cast<uint16_t>(beforeGround->getSubtype())));

  if (afterGround && !sameGround) {
    out.ground_role = addedRole;
    out.has_primary = true;
    out.has_autoborder |= (addedRole == PreviewItemRole::AutoBorderDelta);
  }
  if (is_erase_stroke_ && beforeGround && !sameGround) {
    Domain::Item removedCopy(*beforeGround);
    resolveItemType(removedCopy, client_data_);
    out.removed_ground = std::move(removedCopy);
    out.has_alert = true;
  }

  // 2. Stack items multiset diff on (server_id, subtype)
  const size_t beforeCount = before ? before->getItems().size() : 0u;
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
      if (!item) continue;
      const uint32_t sid = item->getServerId();
      const uint16_t sub = static_cast<uint16_t>(item->getSubtype());
      bool matched = false;
      if (before) {
        const auto &beforeItems = before->getItems();
        for (size_t i = 0; i < beforeCount; ++i) {
          const auto &bi = beforeItems[i];
          if (beforeMatched[i] == 0u && bi && bi->getServerId() == sid &&
              static_cast<uint16_t>(bi->getSubtype()) == sub) {
            beforeMatched[i] = 1u;
            matched = true;
            break;
          }
        }
      }
      if (!matched) {
        out.item_roles[idx] = addedRole;
        out.has_primary = true;
        out.has_autoborder |= (addedRole == PreviewItemRole::AutoBorderDelta);
      }
    }
  }

  if (is_erase_stroke_ && before) {
    const auto &beforeItems = before->getItems();
    for (size_t i = 0; i < beforeCount; ++i) {
      if (beforeMatched[i] == 0u && beforeItems[i]) {
        Domain::Item removedCopy(*beforeItems[i]);
        resolveItemType(removedCopy, client_data_);
        out.removed_items.push_back(std::move(removedCopy));
        out.has_alert = true;
      }
    }
  }

  // 3. Independent Monster & NPC diff
  auto diffCreatureSlot = [&](const Domain::Creature *afterC,
                              const Domain::Creature *beforeC,
                              PreviewItemRole &outRole,
                              std::optional<Domain::Creature> &outRemoved) {
    const bool same = (afterC != nullptr) == (beforeC != nullptr) &&
                      (!afterC || sameCreature(*afterC, *beforeC));
    if (afterC && !same) {
      outRole = addedRole;
      out.has_primary = true;
      out.has_autoborder |= (addedRole == PreviewItemRole::AutoBorderDelta);
    }
    if (is_erase_stroke_ && beforeC && !same) {
      Domain::Creature removedCopy(*beforeC);
      resolveCreatureOutfit(removedCopy, client_data_);
      outRemoved = std::move(removedCopy);
      out.has_alert = true;
    }
  };
  diffCreatureSlot(after ? after->getMonster() : nullptr,
                   before ? before->getMonster() : nullptr, out.monster_role,
                   out.removed_monster);
  diffCreatureSlot(after ? after->getNpc() : nullptr,
                   before ? before->getNpc() : nullptr, out.npc_role,
                   out.removed_npc);

  // 4. Deleted-to-void detection on Erase strokes
  if (is_erase_stroke_ && tileHasVisualContent(before) &&
      !tileHasVisualContent(after)) {
    out.is_deleted_to_void = true;
    out.has_alert = true;
  }

  return out.has_primary || out.has_alert;
}

void ActiveStrokeDiffTracker::materializeTile(const Domain::Position &pos) {
  if (!active_ || !map_ || !history_) return;
  (void)dirty_mask_.clear(pos);
  const auto before = getOrLoadBeforeTile(pos);
  if (!before.has_value()) {
    (void)eraseCachedTile(pos);
    return;
  }
  ActiveStrokeTile candidate;
  if (buildTileDiff(pos, *before, candidate)) {
    upsertCachedTile(std::move(candidate));
  } else {
    (void)eraseCachedTile(pos);
  }
}

void ActiveStrokeDiffTracker::upsertCachedTile(ActiveStrokeTile &&tile) {
  const uint64_t key = tile.pos.pack();
  if (size_t *existingSlot = pos_to_slot_.find(key)) {
    ActiveStrokeTile &cur = tiles_[*existingSlot];
    if (cur.has_primary != tile.has_primary) {
      tile.has_primary ? ++primary_tile_count_ : --primary_tile_count_;
    }
    if (cur.has_alert != tile.has_alert) {
      tile.has_alert ? ++alert_tile_count_ : --alert_tile_count_;
    }
    cur = std::move(tile);
    return;
  }

  if (tile.has_primary) ++primary_tile_count_;
  if (tile.has_alert) ++alert_tile_count_;
  const size_t slotIdx = tiles_.size();
  tiles_.push_back(std::move(tile));
  pos_to_slot_[key] = slotIdx;
}

bool ActiveStrokeDiffTracker::eraseCachedTile(const Domain::Position &pos) {
  const uint64_t key = pos.pack();
  const size_t *slotPtr = pos_to_slot_.find(key);
  if (!slotPtr) return false;
  const size_t slotIdx = *slotPtr;
  const ActiveStrokeTile &removed = tiles_[slotIdx];
  if (removed.has_primary && primary_tile_count_ > 0u) --primary_tile_count_;
  if (removed.has_alert && alert_tile_count_ > 0u) --alert_tile_count_;

  tiles_[slotIdx] = ActiveStrokeTile{};
  pos_to_slot_.erase(key);
  return true;
}

void ActiveStrokeDiffTracker::refreshFirstTouchedTile() noexcept {
  has_first_touched_ = false;
  first_touched_tile_ = Domain::Position{0, 0, 0};
  touched_mask_.forEachChunk(
      [this](const Domain::ChunkCoord &coord, const Domain::ChunkBitmask32 &ch) {
        if (has_first_touched_ || ch.count == 0u) return;
        for (int ly = 0; ly < 32; ++ly) {
          const uint32_t row = ch.rows[static_cast<size_t>(ly)];
          if (row == 0u) continue;
          const int lx = std::countr_zero(row);
          first_touched_tile_ = {coord.x * Domain::Chunk::SIZE + lx,
                                 coord.y * Domain::Chunk::SIZE + ly, coord.z};
          has_first_touched_ = true;
          return;
        }
      });
}

void ActiveStrokeDiffTracker::bumpRevision() noexcept {
  if (++stroke_diff_revision_ == 0u) stroke_diff_revision_ = 1u;
}

} // namespace MapEditor::Services::Preview
