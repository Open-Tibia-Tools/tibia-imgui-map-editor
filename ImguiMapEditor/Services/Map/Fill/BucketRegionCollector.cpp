#include "Services/Map/Fill/BucketRegionCollector.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/Map/Fill/BucketRegionInternal.h"
#include "Services/Map/Fill/FillRegionUtils.h"
#include "Services/Map/GroundFloodFillTarget.h"
#include <algorithm>
#include <format>
#include <queue>

namespace MapEditor::Services::Map::Fill {

using namespace BucketInternal;

namespace {

void collectBorderOnlyRegion(const BucketRegionInput &in,
                             const Brushes::GroundBrush &gb,
                             const GroundFillSeed &seed,
                             const GroundPatchMatcher &matcher,
                             const Bounds &bounds, BucketRegionResult &out) {
  out.is_ground_like = false;
  out.border_only_swap = true;
  out.guard_match = BucketGuardMatch::BorderOnly;
  if (!inBounds(bounds, seed.seedPos.x, seed.seedPos.y)) {
    out.viewport_clipped = true;
    return;
  }

  std::queue<Domain::Position> q;
  bool anyClear = false;
  bool anySwap = false;
  out.target_bitset.insert(seed.seedPos.x, seed.seedPos.y);
  q.push(seed.seedPos);
  while (!q.empty()) {
    const auto pos = q.front();
    q.pop();
    const auto *tile = in.map->getTile(pos);
    if (tile) {
      out.tiles.push_back(pos);
      const bool sameGround =
          tile->hasGround() &&
          resolveGroundBrushForGroundItem(*in.map, *in.registry, in.client_data,
                                          *tile) == &gb;
      if (sameGround) {
        anyClear = true;
      } else {
        anySwap = true;
      }
      const auto &items = tile->getItems();
      for (uint32_t i = 0; i < static_cast<uint32_t>(items.size()); ++i) {
        if (items[i] && matcher.itemBelongsToTargetBorder(*items[i])) {
          out.target_entities.emplace_back(pos, EntityType::Item, i);
        }
      }
    }
    for (int32_t dy = -1; dy <= 1; ++dy) {
      for (int32_t dx = -1; dx <= 1; ++dx) {
        if (dx == 0 && dy == 0) {
          continue;
        }
        const int64_t nx64 = static_cast<int64_t>(pos.x) + dx;
        const int64_t ny64 = static_cast<int64_t>(pos.y) + dy;
        if (!fitsI32(nx64) || !fitsI32(ny64)) {
          continue;
        }
        const int32_t nx = static_cast<int32_t>(nx64);
        const int32_t ny = static_cast<int32_t>(ny64);
        if (!withinMapBounds(*in.map, nx, ny, pos.z)) {
          continue;
        }
        if (out.constrained_to_room && dx != 0 && dy != 0) {
          const auto *o1 = in.map->getTile(nx, pos.y, pos.z);
          const auto *o2 = in.map->getTile(pos.x, ny, pos.z);
          if ((o1 && isWallOrDoorTile(*o1, in.registry, in.client_data)) ||
              (o2 && isWallOrDoorTile(*o2, in.registry, in.client_data))) {
            continue;
          }
        }
        const auto *nt = in.map->getTile(nx, ny, pos.z);
        if (!nt || !matcher.tileHasTargetBorder(*nt)) {
          continue;
        }
        if (out.constrained_to_room &&
            isWallOrDoorTile(*nt, in.registry, in.client_data)) {
          continue;
        }
        if (!inBounds(bounds, nx, ny)) {
          out.viewport_clipped = true;
          continue;
        }
        if (out.target_bitset.insert(nx, ny)) {
          q.push({nx, ny, pos.z});
        }
      }
    }
  }

  const bool borderOnlyClear = anyClear && !anySwap;
  out.visual_kind = borderOnlyClear ? BucketVisualKind::EraseFill
                                    : BucketVisualKind::BorderSwap;
  out.badge_accent_argb = borderOnlyClear ? kEraseAccent : kSwapAccent;
  out.valid = !out.target_entities.empty();
  out.total_matched_count = out.tiles.size();
  if (out.valid) {
    out.badge_text = std::format(
        "{} -> {} ({}{} tiles)",
        borderOnlyClear ? "Clear Borders" : "Border Swap", gb.getName(),
        out.total_matched_count, out.viewport_clipped ? "+" : "");
  }
}

void collectGroundRegion(const BucketRegionInput &in,
                         const Brushes::GroundBrush &gb, const Bounds &bounds,
                         BucketRegionResult &out) {
  out.is_ground_like = true;
  out.constrained_to_room = !in.ignore_room_walls;
  out.badge_accent_argb = kGroundAccent;
  const Domain::Tile *st = in.map->getTile(in.cursor_pos);
  if (out.constrained_to_room && st &&
      isWallOrDoorTile(*st, in.registry, in.client_data)) {
    out.badge_text = std::format(
        "Fill ({}): hover room floor | Shift: Ignore walls, Esc: Cancel",
        gb.getName());
    out.badge_accent_argb = kInfoAccent;
    return;
  }

  GroundFloodFillOptions opts;
  opts.constrain_to_room = out.constrained_to_room;
  opts.client_data = in.client_data;
  opts.max_radius = kDefaultMaxFloodRadius;
  opts.hovered_item_id = in.hovered_item_id;
  const auto seed = resolveGroundFillSeed(
      *in.map, *in.registry, in.client_data, in.cursor_pos, gb, &opts);
  out.source_ground_brush = seed.sourceBrush;
  out.raw_ground_id = seed.rawGroundId;
  if (seed.kind == GroundFillSeed::Kind::None) {
    out.badge_text = std::format(
        "Fill ({}): hover another ground | Esc: Cancel", gb.getName());
    out.badge_accent_argb = kInfoAccent;
    return;
  }

  const GroundPatchMatcher matcher(*in.registry, in.client_data,
                                   seed.sourceBrush, seed.rawGroundId,
                                   seed.matchEmpty);
  if (seed.kind == GroundFillSeed::Kind::BorderOnly) {
    collectBorderOnlyRegion(in, gb, seed, matcher, bounds, out);
    return;
  }

  out.has_synthetic_void_tiles = seed.matchEmpty;
  if (!seed.matchEmpty) {
    out.guard_match = BucketGuardMatch::GroundPatch;
  }
  if (!inBounds(bounds, seed.seedPos.x, seed.seedPos.y)) {
    out.viewport_clipped = true;
    return;
  }

  auto matchesPatch = [&](const Domain::Tile *t) {
    return matcher.matchesGround(t) &&
           !(out.constrained_to_room && t &&
             isWallOrDoorTile(*t, in.registry, in.client_data));
  };

  std::queue<Domain::Position> q;
  out.target_bitset.insert(seed.seedPos.x, seed.seedPos.y);
  q.push(seed.seedPos);
  auto tryPush = [&](int64_t nx64, int64_t ny64, int16_t z) {
    if (!fitsI32(nx64) || !fitsI32(ny64)) {
      return;
    }
    const int32_t nx = static_cast<int32_t>(nx64);
    const int32_t ny = static_cast<int32_t>(ny64);
    if (!withinMapBounds(*in.map, nx, ny, z)) {
      return;
    }
    if (!inBounds(bounds, nx, ny)) {
      if (matchesPatch(in.map->getTile(nx, ny, z))) {
        out.viewport_clipped = true;
      }
      return;
    }
    if (out.target_bitset.contains(nx, ny)) {
      return;
    }
    if (!matchesPatch(in.map->getTile(nx, ny, z))) {
      return;
    }
    if (out.target_bitset.insert(nx, ny)) {
      q.push({nx, ny, z});
    }
  };

  while (!q.empty()) {
    const auto pos = q.front();
    q.pop();
    out.tiles.push_back(pos);
    if (seed.matchEmpty) {
      out.synthetic_solid_tiles.push_back(pos);
    }
    for (const auto &[dx, dy] : kFillCardinalDirs) {
      tryPush(static_cast<int64_t>(pos.x) + dx,
              static_cast<int64_t>(pos.y) + dy, pos.z);
    }
    if (seed.sourceBrush && !seed.matchEmpty) {
      for (const auto &[dx, dy] : kFillDiagonalDirs) {
        const int64_t nx64 = static_cast<int64_t>(pos.x) + dx;
        const int64_t ny64 = static_cast<int64_t>(pos.y) + dy;
        if (!fitsI32(nx64) || !fitsI32(ny64)) {
          continue;
        }
        const int32_t nx = static_cast<int32_t>(nx64);
        const int32_t ny = static_cast<int32_t>(ny64);
        if ((inBounds(bounds, nx, ny) && out.target_bitset.contains(nx, ny)) ||
            out.target_bitset.contains(nx, pos.y) ||
            out.target_bitset.contains(pos.x, ny)) {
          continue;
        }
        const auto *o1 = in.map->getTile(nx, pos.y, pos.z);
        const auto *o2 = in.map->getTile(pos.x, ny, pos.z);
        if (out.constrained_to_room &&
            ((o1 && isWallOrDoorTile(*o1, in.registry, in.client_data)) ||
             (o2 && isWallOrDoorTile(*o2, in.registry, in.client_data)))) {
          continue;
        }
        if ((o1 && matcher.tileHasTargetBorder(*o1)) ||
            (o2 && matcher.tileHasTargetBorder(*o2))) {
          tryPush(nx64, ny64, pos.z);
        }
      }
    }
  }

  if (out.constrained_to_room && !seed.matchEmpty) {
    const size_t interiorCount = out.tiles.size();
    for (size_t i = 0; i < interiorCount; ++i) {
      const Domain::Position pos = out.tiles[i];
      for (int32_t dy = -1; dy <= 1; ++dy) {
        for (int32_t dx = -1; dx <= 1; ++dx) {
          if (dx == 0 && dy == 0) {
            continue;
          }
          const int64_t nx64 = static_cast<int64_t>(pos.x) + dx;
          const int64_t ny64 = static_cast<int64_t>(pos.y) + dy;
          if (!fitsI32(nx64) || !fitsI32(ny64)) {
            continue;
          }
          const int32_t nx = static_cast<int32_t>(nx64);
          const int32_t ny = static_cast<int32_t>(ny64);
          if (!withinMapBounds(*in.map, nx, ny, pos.z)) {
            continue;
          }
          const bool inside = inBounds(bounds, nx, ny);
          if (inside && out.target_bitset.contains(nx, ny)) {
            continue;
          }
          const auto *nt = in.map->getTile(nx, ny, pos.z);
          if (!nt || !nt->hasGround() ||
              !isWallOrDoorTile(*nt, in.registry, in.client_data) ||
              !matcher.matchesGround(nt)) {
            continue;
          }
          if (!inside) {
            out.viewport_clipped = true;
            continue;
          }
          if (out.target_bitset.insert(nx, ny)) {
            out.tiles.push_back({nx, ny, pos.z});
          }
        }
      }
    }
  }

  out.valid = !out.tiles.empty();
  out.total_matched_count = out.tiles.size();
  if (out.valid) {
    const char *plus = out.viewport_clipped ? "+" : "";
    out.badge_text =
        in.ignore_room_walls
            ? std::format("Fill (All) -> {} ({}{} tiles)", gb.getName(),
                          out.total_matched_count, plus)
            : std::format("Fill -> {} ({}{} tiles) | Shift: Ignore walls",
                          gb.getName(), out.total_matched_count, plus);
  }
}

} // namespace

void BucketPlanarBitset::reset(const Bounds &bounds) {
  min_x_ = bounds.min_x;
  min_y_ = bounds.min_y;
  width_ = 0;
  height_ = 0;
  active_words_ = 0;
  count_ = 0;
  use_flat_ = false;
  sparse_.clear();
  if (isValidBounds(bounds)) {
    const uint64_t w =
        static_cast<uint64_t>(static_cast<int64_t>(bounds.max_x) -
                              bounds.min_x) +
        1u;
    const uint64_t h =
        static_cast<uint64_t>(static_cast<int64_t>(bounds.max_y) -
                              bounds.min_y) +
        1u;
    if (h != 0 && w <= kFlatAreaLimit / h) {
      width_ = static_cast<size_t>(w);
      height_ = static_cast<size_t>(h);
      active_words_ = (width_ * height_ + 63u) >> 6;
      if (flat_.size() < active_words_) {
        flat_.resize(active_words_, 0ull);
      }
      std::fill_n(flat_.data(), active_words_, 0ull);
      use_flat_ = true;
    }
  }
}

void BucketPlanarBitset::clear() noexcept {
  if (use_flat_ && active_words_ > 0 && !flat_.empty()) {
    std::fill_n(flat_.data(), active_words_, 0ull);
  }
  sparse_.clear();
  count_ = 0;
}

bool BucketPlanarBitset::contains(int32_t x, int32_t y) const noexcept {
  if (count_ == 0) {
    return false;
  }
  if (!use_flat_) {
    return sparse_.contains(packXY(x, y));
  }
  if (x < min_x_ || y < min_y_) {
    return false;
  }
  const uint64_t dx = static_cast<uint64_t>(static_cast<int64_t>(x) - min_x_);
  const uint64_t dy = static_cast<uint64_t>(static_cast<int64_t>(y) - min_y_);
  if (dx >= width_ || dy >= height_) {
    return false;
  }
  const size_t bit = static_cast<size_t>(dy * width_ + dx);
  return ((flat_[bit >> 6] >> (bit & 63u)) & 1ull) != 0ull;
}

bool BucketPlanarBitset::insert(int32_t x, int32_t y) {
  if (!use_flat_) {
    if (!sparse_.insert(packXY(x, y)).second) {
      return false;
    }
    ++count_;
    return true;
  }
  if (x < min_x_ || y < min_y_) {
    return false;
  }
  const uint64_t dx = static_cast<uint64_t>(static_cast<int64_t>(x) - min_x_);
  const uint64_t dy = static_cast<uint64_t>(static_cast<int64_t>(y) - min_y_);
  if (dx >= width_ || dy >= height_) {
    return false;
  }
  const size_t bit = static_cast<size_t>(dy * width_ + dx);
  const uint64_t mask = 1ull << (bit & 63u);
  if ((flat_[bit >> 6] & mask) != 0ull) {
    return false;
  }
  flat_[bit >> 6] |= mask;
  ++count_;
  return true;
}

bool BucketPlanarBitset::hasNeighbor8(int32_t x, int32_t y) const noexcept {
  if (count_ == 0) {
    return false;
  }
  for (int32_t dy = -1; dy <= 1; ++dy) {
    const int64_t ny64 = static_cast<int64_t>(y) + dy;
    if (!fitsI32(ny64)) {
      continue;
    }
    const int32_t ny = static_cast<int32_t>(ny64);
    for (int32_t dx = -1; dx <= 1; ++dx) {
      if (dx == 0 && dy == 0) {
        continue;
      }
      const int64_t nx64 = static_cast<int64_t>(x) + dx;
      if (!fitsI32(nx64)) {
        continue;
      }
      if (contains(static_cast<int32_t>(nx64), ny)) {
        return true;
      }
    }
  }
  return false;
}

void BucketRegionResult::reset() noexcept {
  valid = false;
  outside_selection_mask = false;
  selection_masked = false;
  viewport_clipped = false;
  is_ground_like = false;
  has_synthetic_void_tiles = false;
  erase_mode = false;
  super_erase = false;
  border_only_swap = false;
  constrained_to_room = false;
  guard_match = BucketGuardMatch::None;
  visual_kind = BucketVisualKind::NormalFill;
  badge_accent_argb = kGroundAccent;
  badge_text.clear();
  source_ground_brush = nullptr;
  source_surface_brush = nullptr;
  raw_ground_id = 0;
  source_match_item_id = 0;
  source_match_ground = false;
  clamped_bounds = {};
  target_bitset.clear();
  tiles.clear();
  synthetic_solid_tiles.clear();
  target_entities.clear();
  total_matched_count = 0;
}

bool BucketRegionCollector::collect(const BucketRegionInput &in,
                                    BucketRegionResult &out) {
  out.reset();
  if (!in.map || !in.registry || !in.brush) {
    return false;
  }
  const Bounds bounds = clampViewportBounds(*in.map, in.viewport_bounds);
  out.clamped_bounds = bounds;
  if (!isValidBounds(bounds) ||
      !withinMapBounds(*in.map, in.cursor_pos.x, in.cursor_pos.y,
                       in.cursor_pos.z)) {
    return false;
  }
  out.target_bitset.reset(bounds);
  if (!in.selection_mask.empty()) {
    collectSelectionMaskedRegion(in, bounds, out);
  } else if (in.brush->getType() == Brushes::BrushType::Ground) {
    collectGroundRegion(in, *static_cast<const Brushes::GroundBrush *>(in.brush),
                        bounds, out);
  } else {
    collectNonGroundRegion(in, bounds, out);
  }
  return out.valid;
}

} // namespace MapEditor::Services::Map::Fill
