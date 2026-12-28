#include "Application/Selection/StrokeAlertTileOverrideProvider.h"

#include "Application/Selection/SilhouetteTargetUtils.h"
#include "Application/Selection/TilePartCollector.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/ActiveStrokeDiffTracker.h"
#include <array>
#include <memory>
#include <utility>

namespace MapEditor::AppLogic {

namespace {

enum class AlertStackTier : uint8_t {
  OnBottomOrder1 = 0,
  OnBottomOther = 1,
  Common = 2,
  OnTop = 3,
};

[[nodiscard]] AlertStackTier
classifyAlertStackTier(const Domain::ItemType *type) noexcept {
  if (!type) return AlertStackTier::Common;
  if (type->isOnTop()) return AlertStackTier::OnTop;
  if (type->isOnBottom()) {
    return (type->always_on_top_order == 1) ? AlertStackTier::OnBottomOrder1
                                            : AlertStackTier::OnBottomOther;
  }
  return AlertStackTier::Common;
}

} // namespace

void StrokeAlertTileOverrideProvider::clear() noexcept {
  entries_.clear();
  item_doomed_flags_.clear();
  pos_to_index_.clear();
  chunk_keys_.clear();
  for (auto &fc : floor_chunks_) fc.clear();
}

void StrokeAlertTileOverrideProvider::rebuild(
    const Domain::ChunkedMap &map,
    const Domain::ITileOverrideProvider *replace_overrides,
    const Services::ClientDataService *client_data,
    const Services::Preview::ActiveStrokeDiffTracker &tracker,
    std::span<const Domain::Position> alert_positions) {
  clear();
  if (alert_positions.empty()) return;
  entries_.reserve(alert_positions.size());
  pos_to_index_.reserve(alert_positions.size());

  static constexpr std::array<AlertStackTier, 4> kTierOrder{{
      AlertStackTier::OnBottomOrder1,
      AlertStackTier::OnBottomOther,
      AlertStackTier::Common,
      AlertStackTier::OnTop,
  }};

  for (const Domain::Position &pos : alert_positions) {
    const Services::Preview::ActiveStrokeTile *st = tracker.findTile(pos);
    if (!st) continue;
    const bool has_removed = st->removed_ground.has_value() ||
                             !st->removed_items.empty() ||
                             st->removed_monster.has_value() ||
                             st->removed_npc.has_value();
    if (!has_removed) continue;
    if (pos.z < Config::Map::MIN_FLOOR || pos.z > Config::Map::MAX_FLOOR) {
      continue;
    }

    const Domain::Tile *live =
        resolveEffectiveLiveTile(map, replace_overrides, pos);
    Entry entry{.pos = pos, .tile = Domain::Tile(pos)};
    if (live) {
      entry.tile.setFlags(live->getFlags());
      entry.tile.setHouseId(live->getHouseId());
    }

    if (st->removed_ground.has_value()) {
      entry.tile.setGround(st->removed_ground->clone());
      entry.ground_is_doomed = true;
    } else if (live && live->getGround()) {
      entry.tile.setGround(live->getGround()->clone());
    }

    // Strict 4-tier Tibia stack ordering (OnBottom order==1 -> OnBottom
    // order!=1 -> Common -> OnTop). Within each tier: surviving elevated
    // support items first -> removed Doomed items -> surviving non-elevated
    // occluders, preventing surviving OnBottom borders from occluding removed
    // Common items or surviving Common items from occluding removed OnTop.
    entry.flags_offset = static_cast<uint32_t>(item_doomed_flags_.size());
    for (const AlertStackTier tier : kTierOrder) {
      if (live) {
        for (const auto &it : live->getItems()) {
          if (!it) continue;
          const Domain::ItemType *t =
              TilePartCollector::lookupItemType(it.get(), client_data);
          if (classifyAlertStackTier(t) == tier && t &&
              t->elevationPixels() > 0u) {
            entry.tile.addItemDirect(it->clone());
            item_doomed_flags_.push_back(0u);
          }
        }
      }
      for (const auto &rem : st->removed_items) {
        const Domain::ItemType *t =
            TilePartCollector::lookupItemType(&rem, client_data);
        if (classifyAlertStackTier(t) == tier) {
          entry.tile.addItemDirect(rem.clone());
          item_doomed_flags_.push_back(1u);
        }
      }
      if (live) {
        for (const auto &it : live->getItems()) {
          if (!it) continue;
          const Domain::ItemType *t =
              TilePartCollector::lookupItemType(it.get(), client_data);
          if (classifyAlertStackTier(t) == tier &&
              (!t || t->elevationPixels() == 0u)) {
            entry.tile.addItemDirect(it->clone());
            item_doomed_flags_.push_back(0u);
          }
        }
      }
    }
    entry.flags_count =
        static_cast<uint32_t>(item_doomed_flags_.size()) - entry.flags_offset;

    if (st->removed_monster.has_value()) {
      entry.tile.setMonster(
          std::make_unique<Domain::Creature>(*st->removed_monster));
      entry.monster_is_doomed = true;
    } else if (live && live->getMonster()) {
      entry.tile.setMonster(
          std::make_unique<Domain::Creature>(*live->getMonster()));
    }
    if (st->removed_npc.has_value()) {
      entry.tile.setNpc(std::make_unique<Domain::Creature>(*st->removed_npc));
      entry.npc_is_doomed = true;
    } else if (live && live->getNpc()) {
      entry.tile.setNpc(std::make_unique<Domain::Creature>(*live->getNpc()));
    }

    const size_t idx = entries_.size();
    entries_.push_back(std::move(entry));
    pos_to_index_.tryEmplace(pos.pack(), idx);

    const int32_t cx = Domain::floorDivChunk(pos.x);
    const int32_t cy = Domain::floorDivChunk(pos.y);
    const uint64_t ckey = Domain::packChunkKey(cx, cy, pos.z);
    if (chunk_keys_.insert(ckey)) {
      floor_chunks_[static_cast<size_t>(pos.z)].emplace_back(cx, cy);
    }
  }
  if (++revision_ == 0u) revision_ = 1u;
}

const StrokeAlertTileOverrideProvider::Entry *
StrokeAlertTileOverrideProvider::findEntry(
    const Domain::Position &pos) const noexcept {
  const size_t *idx = pos_to_index_.find(pos.pack());
  return idx ? &entries_[*idx] : nullptr;
}

bool StrokeAlertTileOverrideProvider::isItemDoomed(
    const Entry &entry, uint32_t stack_index) const noexcept {
  if (stack_index >= entry.flags_count) return false;
  const size_t idx = static_cast<size_t>(entry.flags_offset) + stack_index;
  return idx < item_doomed_flags_.size() && item_doomed_flags_[idx] != 0u;
}

bool StrokeAlertTileOverrideProvider::hasOverridesInChunk(
    int32_t chunk_x, int32_t chunk_y, int16_t floor_z) const noexcept {
  return !entries_.empty() &&
         chunk_keys_.contains(Domain::packChunkKey(chunk_x, chunk_y, floor_z));
}

const Domain::Tile *StrokeAlertTileOverrideProvider::findOverrideTile(
    int32_t x, int32_t y, int16_t z) const noexcept {
  const auto *e = findEntry(Domain::Position{x, y, z});
  return e ? &e->tile : nullptr;
}

Domain::TileOverrideView StrokeAlertTileOverrideProvider::resolveOverride(
    int32_t x, int32_t y, int16_t z) const noexcept {
  const auto *e = findEntry(Domain::Position{x, y, z});
  if (!e) return {};
  return Domain::TileOverrideView{
      .kind = Domain::TileOverrideKind::Replace,
      .tile = &e->tile,
  };
}

void StrokeAlertTileOverrideProvider::collectOverrideChunks(
    int32_t min_cx, int32_t min_cy, int32_t max_cx, int32_t max_cy,
    int16_t floor_z,
    std::vector<std::pair<int32_t, int32_t>> &out_chunks) const {
  if (entries_.empty() || floor_z < Config::Map::MIN_FLOOR ||
      floor_z > Config::Map::MAX_FLOOR) {
    return;
  }
  for (const auto &[cx, cy] : floor_chunks_[static_cast<size_t>(floor_z)]) {
    if (cx >= min_cx && cx <= max_cx && cy >= min_cy && cy <= max_cy) {
      out_chunks.emplace_back(cx, cy);
    }
  }
}

} // namespace MapEditor::AppLogic
