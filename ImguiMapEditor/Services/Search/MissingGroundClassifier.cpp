#include "Services/Search/MissingGroundClassifier.h"

#include <algorithm>
#include <array>
#include <limits>

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Domain/Zones/IZoneStore.h"
#include "Utils/PositionUtils.h"

namespace MapEditor::Services::Search {

using ::MapEditor::Brushes::BrushRegistry;
using ::MapEditor::Brushes::BrushType;
using ::MapEditor::Brushes::IBrush;
using Domain::Chunk;
using Domain::ChunkedMap;
using Domain::Item;
using Domain::ItemDefinitionStore;
using Domain::ItemFlag;
using Domain::ItemType;
using Domain::IZoneStore;
using Domain::Position;
using Domain::Tile;
using Domain::TileFlag;
using Domain::Search::evaluateMissingGroundWithReason;
using Domain::Search::FlatBorderCriteria;
using Domain::Search::hasRole;
using Domain::Search::isFlatBorder;
using Domain::Search::MissingGroundNeighbors;
using Domain::Search::MissingGroundReason;
using Domain::Search::MissingGroundRoleFlags;

namespace {

constexpr uint32_t kMaxCachedServerId = std::numeric_limits<uint16_t>::max();
constexpr int32_t kChunkSize = Chunk::SIZE;
constexpr int32_t kChunkLast = kChunkSize - 1;

struct TileOffset {
  int32_t dx = 0;
  int32_t dy = 0;
};

constexpr std::array<TileOffset, 3> kUpstreamOffsets{
    {{.dx = -1, .dy = 0}, {.dx = 0, .dy = -1}, {.dx = -1, .dy = -1}}};

[[nodiscard]] bool isWalkableGround(const ItemType *ground_type) noexcept {
  return ground_type == nullptr ||
         (!ground_type->isBlocking() &&
          !ground_type->hasFlag(ItemFlag::BlockPathfinder) &&
          !ground_type->isTrashHolder());
}

[[nodiscard]] bool isUsableTemplePosition(const Position &pos) noexcept {
  return pos.isValid() && (pos.x != 0 || pos.y != 0 || pos.z != 0);
}

void computeAxisSpan(int64_t base, int64_t limit, int32_t &out_begin,
                     int32_t &out_end) noexcept {
  if (base >= limit || base + kChunkSize <= 0) {
    out_begin = 0;
    out_end = 0;
    return;
  }
  out_begin = base < 0 ? static_cast<int32_t>(-base) : 0;
  if (limit == std::numeric_limits<int64_t>::max()) {
    out_end = kChunkSize;
  } else {
    const int64_t rem = limit - base;
    out_end = rem < kChunkSize ? static_cast<int32_t>(rem) : kChunkSize;
  }
}

[[nodiscard]] MissingGroundReason
evaluateHaloCell(const std::array<MissingGroundRoleFlags, 34 * 34> &grid,
                 int32_t tx, int32_t ty) noexcept {
  using Role = MissingGroundRoleFlags;
  constexpr int32_t kStride = 34;
  const int32_t idx = (ty + 1) * kStride + (tx + 1);
  const Role self = grid[static_cast<size_t>(idx)];
  if (hasRole(self, Role::HasGround)) return MissingGroundReason::None;

  const Role e = grid[static_cast<size_t>(idx + 1)];
  const Role s = grid[static_cast<size_t>(idx + kStride)];
  const Role se = grid[static_cast<size_t>(idx + kStride + 1)];
  if (self == Role::None && !hasRole(e | s | se, Role::Barrier)) {
    return MissingGroundReason::None;
  }

  MissingGroundNeighbors nb{
      .n = grid[static_cast<size_t>(idx - kStride)],
      .e = e,
      .s = s,
      .w = grid[static_cast<size_t>(idx - 1)],
      .se = se,
  };
  if (hasRole(self, Role::HasWall)) {
    nb.nw = grid[static_cast<size_t>(idx - kStride - 1)];
    nb.ne = grid[static_cast<size_t>(idx - kStride + 1)];
    nb.sw = grid[static_cast<size_t>(idx + kStride - 1)];
  }
  return evaluateMissingGroundWithReason(self, nb);
}

} // namespace

MissingGroundClassifier::MissingGroundClassifier(
    const ChunkedMap &map, const ItemDefinitionStore *item_store,
    const BrushRegistry *brush_registry) {
  prepare(map, item_store, brush_registry);
}

void MissingGroundClassifier::refreshMapMetadata(const ChunkedMap &map) {
  zone_store_ = map.getZoneStore();
  town_temple_positions_.clear();
  const auto &towns = map.getTowns();
  if (!towns.empty()) {
    town_temple_positions_.reserve(towns.size());
    for (const auto &town : towns) {
      if (isUsableTemplePosition(town.temple_position)) {
        town_temple_positions_.insert(town.temple_position.pack());
      }
    }
  }
}

void MissingGroundClassifier::prepare(const ChunkedMap &map,
                                      const ItemDefinitionStore *item_store,
                                      const BrushRegistry *brush_registry) {
  reset();
  item_store_ = item_store;
  brush_registry_ = brush_registry;
  prepared_ = true;
  refreshMapMetadata(map);

  uint32_t max_id = item_store_ != nullptr
                        ? std::min(item_store_->getMaxServerId(),
                                   kMaxCachedServerId)
                        : 0u;

  std::vector<uint16_t> brush_owned_ids;
  if (brush_registry_ != nullptr) {
    for (const IBrush *brush : brush_registry_->getAllBrushes()) {
      if (!brush) continue;
      switch (brush->getType()) {
      case BrushType::Wall:
      case BrushType::Carpet:
      case BrushType::Table:
      case BrushType::Border:
      case BrushType::OptionalBorder:
      case BrushType::Ground:
        brush->collectOwnedItemIds(brush_owned_ids);
        break;
      default:
        break;
      }
    }
    for (const uint16_t id : brush_owned_ids) {
      max_id = std::max(max_id, static_cast<uint32_t>(id));
    }
  }
  if (max_id == 0) return;

  item_roles_.assign(static_cast<size_t>(max_id) + 1u, kRoleNone);
  if (item_store_ != nullptr) {
    for (const ItemType &type : item_store_->getItemTypes()) {
      if (type.server_id > 0 && type.server_id <= max_id) {
        item_roles_[type.server_id] = computeItemRoleBits(type.server_id, &type);
      }
    }
  }
  for (const uint16_t id : brush_owned_ids) {
    if (id > 0 && id <= max_id && (item_roles_[id] & kRoleResolved) == 0u) {
      const ItemType *type =
          item_store_ ? item_store_->getItemTypeByServerId(id) : nullptr;
      item_roles_[id] = computeItemRoleBits(id, type);
    }
  }
}

void MissingGroundClassifier::reset() noexcept {
  item_store_ = nullptr;
  brush_registry_ = nullptr;
  zone_store_ = nullptr;
  prepared_ = false;
  item_roles_.clear();
  town_temple_positions_.clear();
}

const ItemType *
MissingGroundClassifier::resolveItemType(const Item &item) const noexcept {
  if (const ItemType *type = item.getType()) return type;
  return item_store_ ? item_store_->getItemTypeByServerId(item.getServerId())
                     : nullptr;
}

uint8_t MissingGroundClassifier::computeItemRoleBits(
    uint32_t server_id, const ItemType *type) const noexcept {
  uint8_t bits = kRoleResolved;
  if (isWalkableGround(type)) {
    bits |= kRoleWalkableGround;
  }
  if (type != nullptr && type->blocksProjectile() && type->isBlocking()) {
    bits |= kRoleBlockingBarrier;
  }

  if (brush_registry_ != nullptr && server_id > 0 &&
      server_id <= kMaxCachedServerId) {
    const auto id16 = static_cast<uint16_t>(server_id);
    for (const IBrush *brush :
         brush_registry_->getRegisteredBrushesForItem(id16)) {
      if (!brush) continue;
      switch (brush->getType()) {
      case BrushType::Wall:           bits |= kRoleWall; break;
      case BrushType::Carpet:         bits |= kRoleCarpet; break;
      case BrushType::Table:          bits |= kRoleTable; break;
      case BrushType::Border:         bits |= kRoleBorder; break;
      case BrushType::OptionalBorder: bits |= kRoleOptionalBorder; break;
      default:                        break;
      }
    }
    if (brush_registry_->isRegisteredBorderItem(id16)) bits |= kRoleBorder;
    if (brush_registry_->isOptionalBorderItem(id16)) bits |= kRoleOptionalBorder;
    return bits;
  }

  if (type != nullptr) {
    if (type->isWall()) bits |= kRoleWall;
    if (type->isBorder()) bits |= kRoleBorder;
  }
  return bits;
}

uint8_t MissingGroundClassifier::lookupItemRoles(
    uint32_t server_id, const ItemType *type) const noexcept {
  if (server_id < item_roles_.size()) {
    const uint8_t cached = item_roles_[server_id];
    if ((cached & kRoleResolved) != 0u) return cached;
  }
  return computeItemRoleBits(server_id, type);
}

uint8_t MissingGroundClassifier::lookupNeighborItemRoles(
    const Item &item) const noexcept {
  const uint32_t server_id = item.getServerId();
  if (item_store_ != nullptr && server_id < item_roles_.size()) {
    const uint8_t cached = item_roles_[server_id];
    if ((cached & kRoleResolved) != 0u) return cached;
  }
  return computeItemRoleBits(server_id, resolveItemType(item));
}

bool MissingGroundClassifier::isTownTemplePosition(
    const Position &pos) const noexcept {
  return !town_temple_positions_.empty() &&
         town_temple_positions_.contains(pos.pack());
}

MissingGroundRoleFlags
MissingGroundClassifier::classifyNeighborTile(const Tile *tile) const noexcept {
  using Role = MissingGroundRoleFlags;
  if (tile == nullptr) return Role::None;

  const Item *ground = tile->getGround();
  Role mask = ground != nullptr ? Role::HasGround : Role::None;

  const auto &items = tile->getItems();
  if (!items.empty()) {
    for (const auto &item : items) {
      if (!item) continue;
      const uint8_t bits = lookupNeighborItemRoles(*item);
      if ((bits & kRoleWall) != 0u) {
        mask |= Role::HasWall | Role::Barrier;
        break;
      }
      if ((bits & kRoleBlockingBarrier) != 0u) {
        mask |= Role::Barrier;
      }
    }
  }

  if (ground != nullptr && !hasRole(mask, Role::HasWall | Role::Barrier) &&
      (lookupNeighborItemRoles(*ground) & kRoleWalkableGround) != 0u) {
    mask |= Role::OpenFloor;
  }
  return mask;
}

MissingGroundRoleFlags MissingGroundClassifier::classifyTileWithZoneStore(
    const Tile &tile, const IZoneStore *zone_store) const noexcept {
  using Role = MissingGroundRoleFlags;

  const Item *ground = tile.getGround();
  Role mask = ground != nullptr ? Role::HasGround : Role::None;

  if (tile.hasCreature() || tile.hasSpawn() || tile.isHouseExit() ||
      isTownTemplePosition(tile.getPosition())) {
    mask |= Role::Functional;
  }

  const bool has_house_or_zone =
      tile.isHouseTile() || tile.hasFlag(TileFlag::ProtectionZone) ||
      (zone_store != nullptr && zone_store->hasDataAt(tile.getPosition()));

  bool has_unpassable_trim = false;
  for (const auto &item : tile.getItems()) {
    if (!item) continue;
    const ItemType *type = resolveItemType(*item);
    const uint8_t role_bits = lookupItemRoles(item->getServerId(), type);

    const bool is_blocking = type != nullptr && type->isBlocking();
    const bool blocks_missiles = type != nullptr && type->blocksProjectile();
    const bool is_wall = (role_bits & kRoleWall) != 0u;
    const bool is_border = (role_bits & kRoleBorder) != 0u;
    const bool is_always_on_bottom = type != nullptr && type->isOnBottom();
    const bool is_optional_border = (role_bits & kRoleOptionalBorder) != 0u;
    const int32_t top_order =
        (type != nullptr && !is_blocking && !blocks_missiles && !is_border &&
         is_always_on_bottom && !is_optional_border)
            ? static_cast<int32_t>(type->alwaysOnTopOrder())
            : 0;
    const bool is_flat = isFlatBorder(FlatBorderCriteria{
        .is_border = is_border,
        .is_always_on_bottom = is_always_on_bottom,
        .top_order = top_order,
        .is_optional_border = is_optional_border,
        .is_blocking = is_blocking,
        .blocks_missiles = blocks_missiles,
    });

    if (is_wall) {
      mask |= Role::HasWall | Role::Barrier;
    } else if (blocks_missiles && is_blocking) {
      mask |= Role::Barrier;
    }

    const bool is_functional_item =
        type != nullptr &&
        (type->floor_change || type->hasFlag(ItemFlag::FloorChange) ||
         type->isTeleport() || (type->isDoor() && !is_wall));
    if (is_functional_item) mask |= Role::Functional;

    const bool is_soft_item =
        ((role_bits & (kRoleCarpet | kRoleTable)) != 0u) ||
        (type != nullptr && (type->isMoveable() || type->isPickupable()));
    if (is_soft_item) mask |= Role::HasSoftContent;

    if (!is_flat && !is_wall && !blocks_missiles && !is_functional_item &&
        !is_soft_item) {
      if (is_blocking) {
        has_unpassable_trim = true;
      } else {
        mask |= Role::HasStaticContent;
      }
    } else if (is_flat && !is_border && !is_optional_border && !is_wall &&
               !is_functional_item && !is_soft_item) {
      mask |= Role::IsBottomClip;
    }
  }

  // Outer walls/trims of houses or zones over exterior void stay subject to
  // edge checks.
  if (has_house_or_zone && !hasRole(mask, Role::HasWall | Role::IsTrim) &&
      !has_unpassable_trim) {
    mask |= Role::Functional;
  }

  if (ground != nullptr && !hasRole(mask, Role::HasWall | Role::Barrier) &&
      (lookupNeighborItemRoles(*ground) & kRoleWalkableGround) != 0u) {
    mask |= Role::OpenFloor;
  }

  if (has_unpassable_trim &&
      !hasRole(mask, Role::HasWall | Role::Barrier | Role::Functional |
                         Role::HasSoftContent)) {
    mask |= Role::IsTrim;
  }
  return mask;
}

MissingGroundRoleFlags
MissingGroundClassifier::classifyTile(const Tile &tile) const noexcept {
  return classifyTileWithZoneStore(tile, zone_store_);
}

MissingGroundRoleFlags
MissingGroundClassifier::classifyTile(const Tile *tile) const noexcept {
  return tile != nullptr ? classifyTile(*tile) : MissingGroundRoleFlags::None;
}

MissingGroundRoleFlags
MissingGroundClassifier::classifyNeighbor(const ChunkedMap &map,
                                          const Position &pos) const noexcept {
  return Utils::isWithinMapBounds(map, pos)
             ? classifyNeighborTile(map.getTile(pos))
             : MissingGroundRoleFlags::None;
}

MissingGroundReason
MissingGroundClassifier::evaluateTile(const ChunkedMap &map,
                                      const Position &pos,
                                      const Tile *tile) const noexcept {
  if (!Utils::isWithinMapBounds(map, pos) ||
      (tile != nullptr && tile->hasGround())) {
    return MissingGroundReason::None;
  }
  const MissingGroundRoleFlags self_role =
      tile != nullptr ? classifyTileWithZoneStore(*tile, map.getZoneStore())
                      : MissingGroundRoleFlags::None;
  return evaluateTileWithRole(map, pos, self_role);
}

MissingGroundReason MissingGroundClassifier::evaluateTileWithRole(
    const ChunkedMap &map, const Position &pos,
    MissingGroundRoleFlags self_role) const noexcept {
  using Role = MissingGroundRoleFlags;
  if (!Utils::isWithinMapBounds(map, pos) || hasRole(self_role, Role::HasGround)) {
    return MissingGroundReason::None;
  }

  MissingGroundNeighbors nb{
      .n = classifyNeighbor(map, Position{pos.x, pos.y - 1, pos.z}),
      .e = classifyNeighbor(map, Position{pos.x + 1, pos.y, pos.z}),
      .s = classifyNeighbor(map, Position{pos.x, pos.y + 1, pos.z}),
      .w = classifyNeighbor(map, Position{pos.x - 1, pos.y, pos.z}),
      .se = classifyNeighbor(map, Position{pos.x + 1, pos.y + 1, pos.z}),
  };
  if (hasRole(self_role, Role::HasWall)) {
    nb.nw = classifyNeighbor(map, Position{pos.x - 1, pos.y - 1, pos.z});
    nb.ne = classifyNeighbor(map, Position{pos.x + 1, pos.y - 1, pos.z});
    nb.sw = classifyNeighbor(map, Position{pos.x - 1, pos.y + 1, pos.z});
  }
  return evaluateMissingGroundWithReason(self_role, nb);
}

MissingGroundClassifier::ChunkBounds
MissingGroundClassifier::fillChunkHaloGrid(
    const ChunkedMap &map, int32_t cx, int32_t cy, int16_t z,
    std::array<const Chunk *, 9> &out_neighbors,
    HaloRoleGrid &out_grid) const noexcept {
  ChunkBounds bounds;
  bounds.base_wx = static_cast<int64_t>(cx) * kChunkSize;
  bounds.base_wy = static_cast<int64_t>(cy) * kChunkSize;
  bounds.limit_x = map.getWidth() > 0
                       ? static_cast<int64_t>(map.getWidth())
                       : std::numeric_limits<int64_t>::max();
  bounds.limit_y = map.getHeight() > 0
                       ? static_cast<int64_t>(map.getHeight())
                       : std::numeric_limits<int64_t>::max();
  computeAxisSpan(bounds.base_wx, bounds.limit_x, bounds.tx_begin,
                  bounds.tx_end);
  computeAxisSpan(bounds.base_wy, bounds.limit_y, bounds.ty_begin,
                  bounds.ty_end);
  out_neighbors.fill(nullptr);
  if (bounds.tx_begin >= bounds.tx_end || bounds.ty_begin >= bounds.ty_end ||
      z < ChunkedMap::FLOOR_MIN || z > ChunkedMap::FLOOR_MAX) {
    return bounds;
  }

  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      out_neighbors[static_cast<size_t>((dy + 1) * 3 + (dx + 1))] =
          map.getChunk(cx + dx, cy + dy, z);
    }
  }

  out_grid.fill(MissingGroundRoleFlags::None);
  const Chunk *center = out_neighbors[4];
  const IZoneStore *active_zone_store = map.getZoneStore();
  if (center != nullptr && !center->isEmpty()) {
    center->forEachTileWithCoords([&](const Tile *tile, int lx, int ly) {
      if (tile == nullptr ||
          !bounds.contains(bounds.base_wx + lx, bounds.base_wy + ly)) {
        return;
      }
      const size_t idx =
          static_cast<size_t>(ly + 1) * kHaloDim + static_cast<size_t>(lx + 1);
      out_grid[idx] =
          tile->hasGround()
              ? classifyNeighborTile(tile)
              : classifyTileWithZoneStore(*tile, active_zone_store);
    });
  }

  const auto loadHalo = [&](const Chunk *chunk, int lx, int ly, int gx,
                            int gy) noexcept {
    if (chunk == nullptr || chunk->isEmpty()) return;
    if (!bounds.contains(bounds.base_wx + (gx - 1),
                         bounds.base_wy + (gy - 1))) {
      return;
    }
    if (const Tile *tile = chunk->getTileUnsafe(lx, ly)) {
      out_grid[static_cast<size_t>(gy) * kHaloDim + static_cast<size_t>(gx)] =
          classifyNeighborTile(tile);
    }
  };

  if (const Chunk *n_chunk = out_neighbors[1];
      n_chunk != nullptr && !n_chunk->isEmpty()) {
    for (int32_t tx = bounds.tx_begin; tx < bounds.tx_end; ++tx) {
      loadHalo(n_chunk, tx, kChunkLast, tx + 1, 0);
    }
  }
  if (const Chunk *s_chunk = out_neighbors[7];
      s_chunk != nullptr && !s_chunk->isEmpty()) {
    for (int32_t tx = bounds.tx_begin; tx < bounds.tx_end; ++tx) {
      loadHalo(s_chunk, tx, 0, tx + 1, kHaloDim - 1);
    }
  }
  if (const Chunk *w_chunk = out_neighbors[3];
      w_chunk != nullptr && !w_chunk->isEmpty()) {
    for (int32_t ty = bounds.ty_begin; ty < bounds.ty_end; ++ty) {
      loadHalo(w_chunk, kChunkLast, ty, 0, ty + 1);
    }
  }
  if (const Chunk *e_chunk = out_neighbors[5];
      e_chunk != nullptr && !e_chunk->isEmpty()) {
    for (int32_t ty = bounds.ty_begin; ty < bounds.ty_end; ++ty) {
      loadHalo(e_chunk, 0, ty, kHaloDim - 1, ty + 1);
    }
  }

  loadHalo(out_neighbors[0], kChunkLast, kChunkLast, 0, 0);
  loadHalo(out_neighbors[2], 0, kChunkLast, kHaloDim - 1, 0);
  loadHalo(out_neighbors[6], kChunkLast, 0, 0, kHaloDim - 1);
  loadHalo(out_neighbors[8], 0, 0, kHaloDim - 1, kHaloDim - 1);
  return bounds;
}

bool MissingGroundClassifier::evaluateChunkMask(
    const ChunkedMap &map, int32_t cx, int32_t cy, int16_t z,
    std::array<uint64_t, 16> &out_mask) const noexcept {
  out_mask.fill(0u);
  std::array<const Chunk *, 9> neighbors{};
  HaloRoleGrid grid{};
  const ChunkBounds bounds =
      fillChunkHaloGrid(map, cx, cy, z, neighbors, grid);
  if (bounds.tx_begin >= bounds.tx_end || bounds.ty_begin >= bounds.ty_end) {
    return false;
  }

  bool any = false;
  const Chunk *center = neighbors[4];
  const auto testCell = [&](int32_t tx, int32_t ty) noexcept {
    if (evaluateHaloCell(grid, tx, ty) != MissingGroundReason::None) {
      const uint32_t bit = static_cast<uint32_t>((ty << 5) | tx);
      out_mask[bit >> 6] |= (1ULL << (bit & 63u));
      any = true;
    }
  };

  if (center == nullptr || center->isEmpty()) {
    // Empty center chunks can only have OccludedBehindBarrier voids along
    // row 31 or column 31 touching populated E/S/SE neighbor chunks.
    if (bounds.ty_end == kChunkSize) {
      for (int32_t tx = bounds.tx_begin; tx < bounds.tx_end; ++tx) {
        testCell(tx, kChunkLast);
      }
    }
    if (bounds.tx_end == kChunkSize) {
      const int32_t last_y = std::min(bounds.ty_end, kChunkLast);
      for (int32_t ty = bounds.ty_begin; ty < last_y; ++ty) {
        testCell(kChunkLast, ty);
      }
    }
    return any;
  }

  for (int32_t ty = bounds.ty_begin; ty < bounds.ty_end; ++ty) {
    for (int32_t tx = bounds.tx_begin; tx < bounds.tx_end; ++tx) {
      testCell(tx, ty);
    }
  }
  return any;
}

void MissingGroundClassifier::probeCrossChunkBorderVoids(
    const ChunkedMap &map, int16_t z, const ChunkBounds &bounds,
    const std::array<const Chunk *, 9> &neighbors, const HaloRoleGrid &grid,
    std::vector<MissingGroundHit> &out_hits) const {
  const auto probe = [&](const Chunk *nb_chunk, int lx, int ly, int64_t uwx,
                         int64_t uwy) {
    if (!bounds.contains(uwx, uwy)) return;
    if (nb_chunk != nullptr && nb_chunk->getTileUnsafe(lx, ly) != nullptr) {
      return;
    }
    const Position up_pos{static_cast<int32_t>(uwx), static_cast<int32_t>(uwy),
                          z};
    const MissingGroundReason reason =
        evaluateTileWithRole(map, up_pos, MissingGroundRoleFlags::None);
    if (reason != MissingGroundReason::None) {
      out_hits.push_back(MissingGroundHit{.position = up_pos, .reason = reason});
    }
  };

  if (bounds.ty_begin == 0 && bounds.ty_end > 0) {
    for (int32_t tx = bounds.tx_begin; tx < bounds.tx_end; ++tx) {
      const auto role = grid[static_cast<size_t>(kHaloDim + tx + 1)];
      if (!hasRole(role, MissingGroundRoleFlags::Barrier)) continue;
      probe(neighbors[1], tx, kChunkLast, bounds.base_wx + tx,
            bounds.base_wy - 1);
      if (tx > 0) {
        probe(neighbors[1], tx - 1, kChunkLast, bounds.base_wx + tx - 1,
              bounds.base_wy - 1);
      } else {
        probe(neighbors[0], kChunkLast, kChunkLast, bounds.base_wx - 1,
              bounds.base_wy - 1);
        probe(neighbors[3], kChunkLast, 0, bounds.base_wx - 1, bounds.base_wy);
      }
    }
  }

  if (bounds.tx_begin == 0 && bounds.tx_end > 0) {
    const int32_t y_start = std::max(bounds.ty_begin, int32_t{1});
    for (int32_t ty = y_start; ty < bounds.ty_end; ++ty) {
      const auto role = grid[static_cast<size_t>((ty + 1) * kHaloDim + 1)];
      if (!hasRole(role, MissingGroundRoleFlags::Barrier)) continue;
      probe(neighbors[3], kChunkLast, ty, bounds.base_wx - 1,
            bounds.base_wy + ty);
      probe(neighbors[3], kChunkLast, ty - 1, bounds.base_wx - 1,
            bounds.base_wy + ty - 1);
    }
  }
}

void MissingGroundClassifier::evaluateChunkHits(
    const ChunkedMap &map, int32_t cx, int32_t cy, int16_t z,
    std::vector<MissingGroundHit> &out_hits,
    bool include_cross_chunk_voids) const {
  std::array<const Chunk *, 9> neighbors{};
  HaloRoleGrid grid{};
  const ChunkBounds bounds =
      fillChunkHaloGrid(map, cx, cy, z, neighbors, grid);
  if (bounds.tx_begin >= bounds.tx_end || bounds.ty_begin >= bounds.ty_end) {
    return;
  }

  const auto emitCell = [&](int32_t tx, int32_t ty) {
    const MissingGroundReason reason = evaluateHaloCell(grid, tx, ty);
    if (reason != MissingGroundReason::None) {
      out_hits.push_back(MissingGroundHit{
          .position = Position{static_cast<int32_t>(bounds.base_wx + tx),
                               static_cast<int32_t>(bounds.base_wy + ty), z},
          .reason = reason,
      });
    }
  };

  const Chunk *center = neighbors[4];
  if (center == nullptr || center->isEmpty()) {
    if (bounds.ty_end == kChunkSize) {
      for (int32_t tx = bounds.tx_begin; tx < bounds.tx_end; ++tx) {
        emitCell(tx, kChunkLast);
      }
    }
    if (bounds.tx_end == kChunkSize) {
      const int32_t last_y = std::min(bounds.ty_end, kChunkLast);
      for (int32_t ty = bounds.ty_begin; ty < last_y; ++ty) {
        emitCell(kChunkLast, ty);
      }
    }
    return;
  }

  for (int32_t ty = bounds.ty_begin; ty < bounds.ty_end; ++ty) {
    for (int32_t tx = bounds.tx_begin; tx < bounds.tx_end; ++tx) {
      emitCell(tx, ty);
    }
  }

  if (include_cross_chunk_voids) {
    probeCrossChunkBorderVoids(map, z, bounds, neighbors, grid, out_hits);
  }
}

void MissingGroundClassifier::probeUpstreamVoids(
    const ChunkedMap &map, const Position &barrier_pos,
    MissingGroundRoleFlags barrier_role,
    std::vector<MissingGroundHit> &out_hits) const {
  if (!hasRole(barrier_role, MissingGroundRoleFlags::Barrier) ||
      !Utils::isWithinMapBounds(map, barrier_pos)) {
    return;
  }
  for (const TileOffset &offset : kUpstreamOffsets) {
    const Position upstream{barrier_pos.x + offset.dx,
                            barrier_pos.y + offset.dy, barrier_pos.z};
    if (!Utils::isWithinMapBounds(map, upstream) ||
        map.getTile(upstream) != nullptr) {
      continue;
    }
    const MissingGroundReason reason =
        evaluateTileWithRole(map, upstream, MissingGroundRoleFlags::None);
    if (reason != MissingGroundReason::None) {
      out_hits.push_back(
          MissingGroundHit{.position = upstream, .reason = reason});
    }
  }
}

void MissingGroundClassifier::probeUpstreamVoids(
    const ChunkedMap &map, const Position &barrier_pos,
    const Tile *barrier_tile, std::vector<MissingGroundHit> &out_hits) const {
  if (barrier_tile != nullptr) {
    probeUpstreamVoids(map, barrier_pos, classifyNeighborTile(barrier_tile),
                       out_hits);
  }
}

} // namespace MapEditor::Services::Search
