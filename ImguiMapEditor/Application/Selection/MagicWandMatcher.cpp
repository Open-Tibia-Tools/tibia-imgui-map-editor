#include "MagicWandMatcher.h"
#include "Application/Selection/FloorScopeHelper.h"
#include "Application/Selection/MagicWandVisualMatcher.h"
#include "Core/Config.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/SelectionSettings.h"
#include "Domain/Tile.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <array>
#include <queue>
#include <unordered_set>

namespace MapEditor::AppLogic {

using namespace Domain::Selection;
using Bounds = MagicWandSelector::ViewportTileBounds;

namespace {

bool inBounds(const Bounds &b, int32_t x, int32_t y) noexcept {
  return x >= b.min_x && x <= b.max_x && y >= b.min_y && y <= b.max_y;
}

class PlanarTileSet {
public:
  void reset(const Bounds &bounds) {
    min_x_ = bounds.min_x;
    min_y_ = bounds.min_y;
    width_ = height_ = count_ = 0;
    use_flat_ = false;
    flat_.clear();
    sparse_.clear();
    if (bounds.max_x >= bounds.min_x && bounds.max_y >= bounds.min_y) {
      const uint64_t w = static_cast<uint64_t>(static_cast<int64_t>(bounds.max_x) - bounds.min_x) + 1u;
      const uint64_t h = static_cast<uint64_t>(static_cast<int64_t>(bounds.max_y) - bounds.min_y) + 1u;
      if (h != 0 && w <= kFlatAreaLimit / h) {
        width_ = static_cast<size_t>(w); height_ = static_cast<size_t>(h);
        use_flat_ = true; return;
      }
    }
    sparse_.reserve(64);
  }
  [[nodiscard]] bool empty() const noexcept { return count_ == 0; }
  [[nodiscard]] bool contains(const Domain::Position &p) const {
    if (count_ == 0) return false;
    if (!use_flat_) return sparse_.contains(packXY(p.x, p.y));
    if (p.x < min_x_ || p.y < min_y_) return false;
    const uint64_t dx = static_cast<uint64_t>(static_cast<int64_t>(p.x) - min_x_);
    const uint64_t dy = static_cast<uint64_t>(static_cast<int64_t>(p.y) - min_y_);
    if (dx >= width_ || dy >= height_) return false;
    const size_t bit = static_cast<size_t>(dy * width_ + dx);
    return ((flat_[bit >> 6] >> (bit & 63u)) & 1ull) != 0ull;
  }
  bool insert(const Domain::Position &p) {
    if (!use_flat_) { if (!sparse_.insert(packXY(p.x, p.y)).second) return false; ++count_; return true; }
    if (p.x < min_x_ || p.y < min_y_) return false;
    const uint64_t dx = static_cast<uint64_t>(static_cast<int64_t>(p.x) - min_x_);
    const uint64_t dy = static_cast<uint64_t>(static_cast<int64_t>(p.y) - min_y_);
    if (dx >= width_ || dy >= height_) return false;
    if (flat_.empty()) flat_.assign((width_ * height_ + 63u) >> 6, 0ull);
    const size_t bit = static_cast<size_t>(dy * width_ + dx);
    const uint64_t mask = 1ull << (bit & 63u);
    if ((flat_[bit >> 6] & mask) != 0ull) return false;
    flat_[bit >> 6] |= mask; ++count_; return true;
  }

private:
  static constexpr uint64_t kFlatAreaLimit = 2'097'152ull; // 256 KB bitset max
  static uint64_t packXY(int32_t x, int32_t y) noexcept {
    return (static_cast<uint64_t>(static_cast<uint32_t>(x)) << 32) |
           static_cast<uint32_t>(y);
  }
  int32_t min_x_ = 0, min_y_ = 0;
  size_t width_ = 0, height_ = 0, count_ = 0;
  bool use_flat_ = false;
  std::vector<uint64_t> flat_;
  std::unordered_set<uint64_t> sparse_;
};

struct RoomRegion {
  bool active = false;
  bool blocked = false;
  bool allow_wall_boundary = false;
  PlanarTileSet interior;
  PlanarTileSet wall_boundary;
  [[nodiscard]] bool allows(const Domain::Position &pos) const {
    if (blocked) return false;
    return !active || interior.contains(pos) ||
           (allow_wall_boundary && wall_boundary.contains(pos));
  }
  [[nodiscard]] bool canExpandFrom(const Domain::Position &pos) const {
    if (blocked) return false;
    return !active || interior.contains(pos);
  }
};

RoomRegion buildRoomRegion(const Domain::ChunkedMap &map, const MagicWandTarget &target,
                           const Domain::Position &seed, const Bounds &bounds,
                           bool constrain_to_room, const Brushes::BrushRegistry *registry,
                           const Services::ClientDataService *client_data,
                           const MagicWandVisualMatcher *vm) {
  RoomRegion region;
  if (!constrain_to_room || target.kind == MagicWandTargetKind::WallBrush ||
      (vm && vm->isWallStructureSeed())) {
    return region;
  }
  if (!inBounds(bounds, seed.x, seed.y)) {
    region.blocked = (seed.z != target.origin.z);
    return region;
  }
  const Domain::Tile *origin = map.getTile(seed);
  if (!origin || !origin->hasGround() ||
      MagicWandTargetResolver::tileHasWallOrDoor(*origin, registry,
                                                 client_data)) {
    region.blocked = (seed.z != target.origin.z);
    return region;
  }

  region.active = true;
  region.allow_wall_boundary =
      (target.kind == MagicWandTargetKind::GroundBrush) ||
      (target.kind == MagicWandTargetKind::ItemFamily &&
       target.clicked_ground_slot);
  region.interior.reset(bounds);
  std::vector<Domain::Position> interior_positions;
  interior_positions.reserve(256);
  std::queue<Domain::Position> frontier;
  region.interior.insert(seed);
  interior_positions.push_back(seed);
  frontier.push(seed);
  static constexpr int32_t kDirs4[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
  while (!frontier.empty()) {
    const Domain::Position cur = frontier.front(); frontier.pop();
    for (const auto &d : kDirs4) {
      const Domain::Position next{cur.x + d[0], cur.y + d[1], cur.z};
      if (!inBounds(bounds, next.x, next.y) || region.interior.contains(next)) continue;
      const Domain::Tile *t = map.getTile(next);
      if (t && t->hasGround() && !MagicWandTargetResolver::tileHasWallOrDoor(*t, registry, client_data)) {
        region.interior.insert(next); interior_positions.push_back(next); frontier.push(next);
      }
    }
  }
  if (region.allow_wall_boundary) {
    bool wb_init = false;
    for (const Domain::Position &pos : interior_positions) {
      for (int32_t dy = -1; dy <= 1; ++dy) {
        for (int32_t dx = -1; dx <= 1; ++dx) {
          if (dx == 0 && dy == 0) continue;
          const Domain::Position nb_pos{pos.x + dx, pos.y + dy, pos.z};
          if (!inBounds(bounds, nb_pos.x, nb_pos.y) || region.interior.contains(nb_pos) ||
              region.wall_boundary.contains(nb_pos)) continue;
          const Domain::Tile *nb = map.getTile(nb_pos);
          if (nb && MagicWandTargetResolver::tileHasWallOrDoor(*nb, registry, client_data)) {
            if (!wb_init) { region.wall_boundary.reset(bounds); wb_init = true; }
            region.wall_boundary.insert(nb_pos);
          }
        }
      }
    }
  }
  return region;
}

struct FloorMatchState {
  int16_t top_z = 7;
  int16_t bottom_z = 7;
  std::array<int32_t, 16> shifts{};
  std::array<Bounds, 16> bounds{};
  std::array<RoomRegion, 16> rooms{};
};

FloorMatchState buildFloorMatchState(const Domain::ChunkedMap &map, const MagicWandTarget &target,
                                     int16_t active_floor, int16_t top_z, int16_t bottom_z,
                                     Domain::SelectionFloorScope scope, bool compensated,
                                     const Bounds &raw_bounds, bool constrain_to_room,
                                     const Brushes::BrushRegistry *registry,
                                     const Services::ClientDataService *cd,
                                     const MagicWandVisualMatcher *vm) {
  FloorMatchState st;
  st.top_z = top_z; st.bottom_z = bottom_z;
  const int32_t origin_shift =
      getCompensatedFloorShift(active_floor, target.origin.z, scope, compensated);
  for (int16_t z = top_z; z <= bottom_z; ++z) {
    const int32_t shift = getCompensatedFloorShift(active_floor, z, scope, compensated);
    st.shifts[z] = shift;
    const Bounds shifted{raw_bounds.min_x + shift, raw_bounds.min_y + shift,
                         raw_bounds.max_x + shift, raw_bounds.max_y + shift};
    st.bounds[z] = MagicWandMatcher::clampBounds(map, shifted);
    const int32_t d = shift - origin_shift;
    const Domain::Position seed = (z == target.origin.z)
        ? target.origin
        : Domain::Position{target.origin.x + d, target.origin.y + d, z};
    st.rooms[z] = buildRoomRegion(map, target, seed, st.bounds[z], constrain_to_room, registry, cd, vm);
  }
  return st;
}

void collectViewportMatches(const Domain::ChunkedMap &map, const MagicWandTarget &target,
                            const FloorMatchState &st, const Brushes::BrushRegistry *registry,
                            const Services::ClientDataService *client_data,
                            const MagicWandVisualMatcher *vm, std::vector<SelectionEntry> &out) {
  std::vector<Domain::Chunk *> chunks;
  for (int16_t z = st.top_z; z <= st.bottom_z; ++z) {
    const Bounds &b = st.bounds[z]; const RoomRegion &region = st.rooms[z];
    if (region.blocked || b.min_x > b.max_x || b.min_y > b.max_y) continue;
    chunks.clear();
    map.getVisibleChunks(b.min_x, b.min_y, b.max_x, b.max_y, z, chunks);
    for (const Domain::Chunk *chunk : chunks) {
      if (!chunk) continue;
      chunk->forEachTile([&](const Domain::Tile *tile) {
        if (!tile) return;
        const Domain::Position &p = tile->getPosition();
        if (!inBounds(b, p.x, p.y) || !region.allows(p)) return;
        (void)MagicWandTargetResolver::collectTileMatches(*tile, target, true, registry, client_data, out, vm);
      });
    }
  }
}

void collectGroundNeighbourMatches(const Domain::ChunkedMap &map, const MagicWandTarget &target,
                                   const FloorMatchState &st, const Brushes::BrushRegistry *registry,
                                   const Services::ClientDataService *client_data,
                                   const MagicWandVisualMatcher *vm, std::vector<SelectionEntry> &out) {
  const int16_t oz = target.origin.z;
  if (!inBounds(st.bounds[oz], target.origin.x, target.origin.y) ||
      !st.rooms[oz].allows(target.origin)) {
    return;
  }
  const Domain::Tile *origin_tile = map.getTile(target.origin);
  if (!origin_tile) return;

  std::array<PlanarTileSet, 16> patch_sets;
  std::array<PlanarTileSet, 16> border_visited;
  std::array<std::vector<Domain::Position>, 16> patch_positions;
  std::array<size_t, 16> seeded_patch_offset{};
  for (int16_t z = st.top_z; z <= st.bottom_z; ++z) {
    patch_sets[z].reset(st.bounds[z]);
    border_visited[z].reset(st.bounds[z]);
  }
  std::queue<Domain::Position> ground_frontier;
  std::queue<Domain::Position> border_frontier;

  auto trySeedGround = [&](const Domain::Position &pos) {
    if (pos.z < st.top_z || pos.z > st.bottom_z) return;
    if (!inBounds(st.bounds[pos.z], pos.x, pos.y) ||
        !st.rooms[pos.z].allows(pos) || patch_sets[pos.z].contains(pos)) {
      return;
    }
    if (const Domain::Tile *nt = map.getTile(pos);
        nt && MagicWandTargetResolver::groundBelongsToPatch(*nt, target, registry, client_data, vm)) {
      patch_sets[pos.z].insert(pos);
      patch_positions[pos.z].push_back(pos);
      ground_frontier.push(pos);
    }
  };

  auto drainGroundFrontier = [&]() {
    while (!ground_frontier.empty()) {
      const Domain::Position cur = ground_frontier.front();
      ground_frontier.pop();
      const Domain::Tile *tile = map.getTile(cur);
      if (!tile) continue;
      (void)MagicWandTargetResolver::collectTileMatches(*tile, target, true, registry, client_data, out, vm);
      if (!st.rooms[cur.z].canExpandFrom(cur)) continue;
      for (int32_t dy = -1; dy <= 1; ++dy) {
        for (int32_t dx = -1; dx <= 1; ++dx) {
          if (dx == 0 && dy == 0) continue;
          trySeedGround({cur.x + dx, cur.y + dy, cur.z});
        }
      }
      if (st.bottom_z > st.top_z) {
        if (cur.z > st.top_z) {
          const int16_t nz = static_cast<int16_t>(cur.z - 1);
          const int32_t d = st.shifts[nz] - st.shifts[cur.z];
          trySeedGround({cur.x + d, cur.y + d, nz});
        }
        if (cur.z < st.bottom_z) {
          const int16_t nz = static_cast<int16_t>(cur.z + 1);
          const int32_t d = st.shifts[nz] - st.shifts[cur.z];
          trySeedGround({cur.x + d, cur.y + d, nz});
        }
      }
    }
  };

  auto seedBorderAroundPatch = [&]() {
    for (int16_t z = st.top_z; z <= st.bottom_z; ++z) {
      for (size_t i = seeded_patch_offset[z]; i < patch_positions[z].size(); ++i) {
        const Domain::Position &pos = patch_positions[z][i];
        if (!st.rooms[z].canExpandFrom(pos)) continue;
        for (int32_t dy = -1; dy <= 1; ++dy) {
          for (int32_t dx = -1; dx <= 1; ++dx) {
            if (dx == 0 && dy == 0) continue;
            const Domain::Position nb{pos.x + dx, pos.y + dy, z};
            if (!inBounds(st.bounds[z], nb.x, nb.y) ||
                !st.rooms[z].allows(nb) || patch_sets[z].contains(nb) ||
                !border_visited[z].insert(nb)) {
              continue;
            }
            border_frontier.push(nb);
          }
        }
      }
      seeded_patch_offset[z] = patch_positions[z].size();
    }
  };

  auto drainBorderFrontier = [&]() {
    while (!border_frontier.empty()) {
      const Domain::Position cur = border_frontier.front();
      border_frontier.pop();
      const int16_t z = cur.z;
      const Domain::Tile *tile = map.getTile(cur);
      if (!tile || !MagicWandTargetResolver::collectGroundBorderMatches(
                       *tile, target, registry, client_data, out, vm)) {
        continue;
      }
      if (!st.rooms[z].canExpandFrom(cur)) continue;
      for (int32_t dy = -1; dy <= 1; ++dy) {
        for (int32_t dx = -1; dx <= 1; ++dx) {
          if (dx == 0 && dy == 0) continue;
          const Domain::Position nb{cur.x + dx, cur.y + dy, z};
          if (!inBounds(st.bounds[z], nb.x, nb.y) || !st.rooms[z].allows(nb) ||
              patch_sets[z].contains(nb)) {
            continue;
          }
          if (const Domain::Tile *nt = map.getTile(nb);
              nt && MagicWandTargetResolver::groundBelongsToPatch(*nt, target, registry, client_data, vm)) {
            patch_sets[z].insert(nb);
            patch_positions[z].push_back(nb);
            ground_frontier.push(nb);
            continue;
          }
          if (border_visited[z].insert(nb)) border_frontier.push(nb);
        }
      }
    }
  };

  if (MagicWandTargetResolver::groundBelongsToPatch(*origin_tile, target, registry, client_data, vm)) {
    patch_sets[oz].insert(target.origin);
    patch_positions[oz].push_back(target.origin);
    ground_frontier.push(target.origin);
  } else {
    border_visited[oz].insert(target.origin);
    border_frontier.push(target.origin);
  }
  while (!ground_frontier.empty() || !border_frontier.empty()) {
    if (!ground_frontier.empty()) {
      drainGroundFrontier();
      seedBorderAroundPatch();
    }
    if (!border_frontier.empty()) {
      drainBorderFrontier();
    }
  }
}

void collectNeighbourMatches(const Domain::ChunkedMap &map, const MagicWandTarget &target,
                             const FloorMatchState &st, const Brushes::BrushRegistry *registry,
                             const Services::ClientDataService *client_data,
                             const MagicWandVisualMatcher *vm, std::vector<SelectionEntry> &out) {
  if (target.kind == MagicWandTargetKind::GroundBrush) {
    collectGroundNeighbourMatches(map, target, st, registry, client_data, vm, out);
    return;
  }
  const int16_t oz = target.origin.z;
  if (!inBounds(st.bounds[oz], target.origin.x, target.origin.y) ||
      !st.rooms[oz].allows(target.origin)) {
    return;
  }

  std::array<PlanarTileSet, 16> visited;
  for (int16_t z = st.top_z; z <= st.bottom_z; ++z) {
    visited[z].reset(st.bounds[z]);
  }
  std::queue<Domain::Position> frontier;
  frontier.push(target.origin);
  visited[oz].insert(target.origin);

  auto tryPush = [&](const Domain::Position &next) {
    if (next.z < st.top_z || next.z > st.bottom_z) return;
    if (inBounds(st.bounds[next.z], next.x, next.y) &&
        st.rooms[next.z].allows(next) && visited[next.z].insert(next)) {
      frontier.push(next);
    }
  };

  while (!frontier.empty()) {
    const Domain::Position cur = frontier.front();
    frontier.pop();
    const Domain::Tile *tile = map.getTile(cur);
    if (!tile || !MagicWandTargetResolver::collectTileMatches(*tile, target, true, registry, client_data, out, vm)) {
      continue;
    }
    if (!st.rooms[cur.z].canExpandFrom(cur)) continue;
    for (int32_t dy = -1; dy <= 1; ++dy) {
      for (int32_t dx = -1; dx <= 1; ++dx) {
        if (dx == 0 && dy == 0) continue;
        tryPush({cur.x + dx, cur.y + dy, cur.z});
      }
    }
    if (st.bottom_z > st.top_z) {
      if (cur.z > st.top_z) {
        const int16_t nz = static_cast<int16_t>(cur.z - 1);
        const int32_t d = st.shifts[nz] - st.shifts[cur.z];
        tryPush({cur.x + d, cur.y + d, nz});
      }
      if (cur.z < st.bottom_z) {
        const int16_t nz = static_cast<int16_t>(cur.z + 1);
        const int32_t d = st.shifts[nz] - st.shifts[cur.z];
        tryPush({cur.x + d, cur.y + d, nz});
      }
    }
  }
}

} // namespace

Bounds MagicWandMatcher::clampBounds(const Domain::ChunkedMap &map,
                                     const Bounds &raw) noexcept {
  if (raw.min_x == 0 && raw.max_x == -1 && raw.min_y == 0 && raw.max_y == -1) {
    return raw;
  }
  Bounds b{std::min(raw.min_x, raw.max_x), std::min(raw.min_y, raw.max_y),
           std::max(raw.min_x, raw.max_x), std::max(raw.min_y, raw.max_y)};
  const int32_t max_map_x =
      map.getWidth() > 0 ? static_cast<int32_t>(map.getWidth()) - 1 : -1;
  const int32_t max_map_y =
      map.getHeight() > 0 ? static_cast<int32_t>(map.getHeight()) - 1 : -1;
  if (b.max_x < 0 || b.max_y < 0 || (max_map_x >= 0 && b.min_x > max_map_x) ||
      (max_map_y >= 0 && b.min_y > max_map_y)) {
    return Bounds{0, 0, -1, -1};
  }
  b.min_x = max_map_x >= 0 ? std::clamp(b.min_x, 0, max_map_x) : std::max(b.min_x, 0);
  b.max_x = max_map_x >= 0 ? std::clamp(b.max_x, 0, max_map_x) : std::max(b.max_x, 0);
  b.min_y = max_map_y >= 0 ? std::clamp(b.min_y, 0, max_map_y) : std::max(b.min_y, 0);
  b.max_y = max_map_y >= 0 ? std::clamp(b.max_y, 0, max_map_y) : std::max(b.max_y, 0);
  return b;
}

MagicWandTarget MagicWandMatcher::collectMatches(
    const Domain::ChunkedMap &map, const SelectionEntry &hit,
    const Domain::Position &click_pos, const SelectionPickContext &pick_ctx,
    Domain::MagicWandMode mode, const Bounds &raw_bounds,
    bool constrain_to_room, const Brushes::BrushRegistry *registry,
    const Services::ClientDataService *client_data,
    std::vector<SelectionEntry> &matched) {
  const bool show_creatures =
      pick_ctx.view_settings ? pick_ctx.view_settings->show_creatures : true;
  const bool show_spawns =
      pick_ctx.view_settings ? pick_ctx.view_settings->show_spawns : true;
  const MagicWandTarget target = MagicWandTargetResolver::resolve(
      map, hit, click_pos, registry, client_data, show_creatures, show_spawns);
  if (!target.isValid()) return target;

  const int16_t active_floor = static_cast<int16_t>(std::clamp<int>(
      pick_ctx.current_floor, Config::Map::MIN_FLOOR, Config::Map::MAX_FLOOR));
  const Domain::SelectionFloorScope scope =
      pick_ctx.selection_settings ? pick_ctx.selection_settings->floor_scope
                                  : Domain::SelectionFloorScope::CurrentFloor;
  const bool compensated =
      pick_ctx.selection_settings ? pick_ctx.selection_settings->compensated
                                  : true;
  const bool show_all_floors =
      pick_ctx.view_settings ? pick_ctx.view_settings->show_all_floors : true;
  const Core::FloorVisibilityMode vis_mode =
      pick_ctx.view_settings ? pick_ctx.view_settings->floor_visibility_mode
                             : Core::FloorVisibilityMode::ClientVisible;

  MagicWandVisualMatcher visual_matcher;
  if (pick_ctx.selection_settings && pick_ctx.selection_settings->magic_wand_visual_similarity &&
      pick_ctx.sprite_manager) {
    const float threshold = static_cast<float>(std::clamp(
        pick_ctx.selection_settings->magic_wand_visual_similarity_threshold, 50, 95)) / 100.0f;
    visual_matcher.initialize(target, registry, client_data, pick_ctx.sprite_manager, threshold);
  }
  const MagicWandVisualMatcher *vm = visual_matcher.isActive() ? &visual_matcher : nullptr;

  const FloorRange range = getFloorRange(scope, active_floor, show_all_floors, vis_mode);
  const int16_t top_z = std::min<int16_t>(range.end_z, target.origin.z);
  const int16_t bottom_z = std::max<int16_t>(range.start_z, target.origin.z);
  const FloorMatchState st = buildFloorMatchState(map, target, active_floor, top_z, bottom_z,
                                                  scope, compensated, raw_bounds, constrain_to_room,
                                                  registry, client_data, vm);
  matched.reserve(64);
  if (mode == Domain::MagicWandMode::Neighbour) {
    collectNeighbourMatches(map, target, st, registry, client_data, vm, matched);
  } else {
    collectViewportMatches(map, target, st, registry, client_data, vm, matched);
  }
  return target;
}

} // namespace MapEditor::AppLogic
