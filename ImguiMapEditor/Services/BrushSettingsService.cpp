#include "BrushSettingsService.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace MapEditor::Services {

namespace {

constexpr double kEllipseEpsilon = 0.005;

[[nodiscard]] int computeSpan(int value, bool exact) noexcept {
  return exact ? std::max(1, value) : std::max(0, value) * 2 + 1;
}

[[nodiscard]] int normalizeAxisValue(int value, bool exact) {
  const int minValue = exact ? BrushSettingsService::MIN_EXACT_AXIS_SIZE
                             : BrushSettingsService::MIN_RADIUS_AXIS_SIZE;
  return std::clamp(value, minValue, BrushSettingsService::maxAxisSize(exact));
}

[[nodiscard]] int nextSizeFrom(int current) {
  for (const auto candidate : BrushSettingsService::LEGACY_SIZE_PROGRESSION) {
    if (candidate > current) {
      return candidate;
    }
  }
  return BrushSettingsService::LEGACY_SIZE_PROGRESSION.back();
}

[[nodiscard]] int previousSizeFrom(int current) {
  for (auto it = BrushSettingsService::LEGACY_SIZE_PROGRESSION.rbegin();
       it != BrushSettingsService::LEGACY_SIZE_PROGRESSION.rend(); ++it) {
    if (*it < current) {
      return *it;
    }
  }
  return BrushSettingsService::LEGACY_SIZE_PROGRESSION.front();
}

[[nodiscard]] double safeNormalize(double delta, double radius) {
  if (radius <= 0.0) {
    return delta == 0.0 ? 0.0 : std::numeric_limits<double>::infinity();
  }
  return delta / radius;
}

[[nodiscard]] bool experimentalConfigsEqual(
    const Autoborder::AutoborderExperimentalConfig &a,
    const Autoborder::AutoborderExperimentalConfig &b) noexcept {
  return a.z_order_mode == b.z_order_mode &&
         a.enable_edge_feathering == b.enable_edge_feathering &&
         a.edge_feathering_strength == b.edge_feathering_strength &&
         a.edge_feathering_scale == b.edge_feathering_scale &&
         a.edge_feathering_auto_reroll == b.edge_feathering_auto_reroll &&
         a.enable_border_art == b.enable_border_art &&
         a.border_art_edge_style == b.border_art_edge_style &&
         a.border_art_stamp_pattern == b.border_art_stamp_pattern &&
         a.border_art_allow_ground_core == b.border_art_allow_ground_core &&
         a.border_art_auto_reroll == b.border_art_auto_reroll &&
         a.border_art_no_stacked_diagonals ==
             b.border_art_no_stacked_diagonals &&
         a.border_art_invert_inner_outer == b.border_art_invert_inner_outer;
}

} // namespace

bool BrushFootprint::containsOffset(int dx, int dy) const {
  if (dx < min_offset_x || dx > max_offset_x || dy < min_offset_y ||
      dy > max_offset_y) {
    return false;
  }

  if (shape == BrushShape::Square) {
    return true;
  }

  if (!exact) {
    const double nx =
        safeNormalize(static_cast<double>(dx), static_cast<double>(size_x));
    const double ny =
        safeNormalize(static_cast<double>(dy), static_cast<double>(size_y));
    return nx * nx + ny * ny < 1.0 + kEllipseEpsilon;
  }

  const double centerX =
      (static_cast<double>(min_offset_x) + static_cast<double>(max_offset_x)) /
      2.0;
  const double centerY =
      (static_cast<double>(min_offset_y) + static_cast<double>(max_offset_y)) /
      2.0;
  const double radiusX = static_cast<double>(span_x) / 2.0;
  const double radiusY = static_cast<double>(span_y) / 2.0;
  const double nx = safeNormalize(static_cast<double>(dx) - centerX, radiusX);
  const double ny = safeNormalize(static_cast<double>(dy) - centerY, radiusY);
  return nx * nx + ny * ny <= 1.0 + kEllipseEpsilon;
}

int BrushFootprint::legacySize() const {
  if (exact && size_x == 1 && size_y == 1) {
    return 0;
  }
  return std::max(size_x, size_y);
}

BrushSettingsService::BrushSettingsService() { rebuildShapeCacheIfNeeded(); }

void BrushSettingsService::setBrushShape(BrushShape shape) {
  if (shape_ == shape) {
    return;
  }
  shape_ = shape;
  notifyChanged();
}

void BrushSettingsService::setBrushSizeX(int size) {
  const int normalized = normalizeAxisValue(size);
  setBrushSizeAxes(normalized, aspect_locked_ ? normalized : size_y_);
}

void BrushSettingsService::setBrushSizeY(int size) {
  const int normalized = normalizeAxisValue(size);
  setBrushSizeAxes(aspect_locked_ ? normalized : size_x_, normalized);
}

void BrushSettingsService::setBrushSizeAxes(int sizeX, int sizeY) {
  const int normalizedX = normalizeAxisValue(sizeX);
  const int normalizedY = normalizeAxisValue(sizeY);
  if (size_x_ == normalizedX && size_y_ == normalizedY) {
    return;
  }

  size_x_ = normalizedX;
  size_y_ = normalizedY;
  notifyChanged();
}

void BrushSettingsService::setExactBrushSize(bool exact) {
  if (exact_ == exact) {
    return;
  }

  exact_ = exact;
  size_x_ = normalizeAxisValue(size_x_);
  size_y_ = normalizeAxisValue(size_y_);
  notifyChanged();
}

void BrushSettingsService::setBrushAspectRatioLocked(bool locked) {
  if (aspect_locked_ == locked) {
    return;
  }

  aspect_locked_ = locked;
  if (aspect_locked_ && size_x_ != size_y_) {
    size_y_ = size_x_;
  }
  notifyChanged();
}

void BrushSettingsService::setStandardSize(int size) {
  const int normalized = MapEditor::Services::normalizeAxisValue(size, false);
  const bool changed =
      size_x_ != normalized || size_y_ != normalized || exact_ ||
      !aspect_locked_;

  size_x_ = normalized;
  size_y_ = normalized;
  exact_ = false;
  aspect_locked_ = true;

  if (changed) {
    notifyChanged();
  }
}

void BrushSettingsService::adjustSize(int delta) {
  if (delta == 0) {
    return;
  }

  const int minValue = exact_ ? MIN_EXACT_AXIS_SIZE : MIN_RADIUS_AXIS_SIZE;
  const int maxValue = maxAxisSize(exact_);

  int actualDelta = delta;
  if (delta < 0) {
    int limitDecrease = std::min(size_x_ - minValue, size_y_ - minValue);
    actualDelta = -std::min(-delta, limitDecrease);
  } else {
    int limitIncrease = std::min(maxValue - size_x_, maxValue - size_y_);
    actualDelta = std::min(delta, limitIncrease);
  }

  if (actualDelta != 0) {
    size_x_ += actualDelta;
    size_y_ += actualDelta;
    notifyChanged();
  }
}

int BrushSettingsService::getStandardSize() const {
  return getBrushFootprint().legacySize();
}

void BrushSettingsService::increaseSize() {
  setStandardSize(nextLegacySize());
}

void BrushSettingsService::decreaseSize() {
  setStandardSize(previousLegacySize());
}

int BrushSettingsService::getEffectiveWidth() const noexcept {
  return getEffectiveAxisSpanX();
}

int BrushSettingsService::getEffectiveHeight() const noexcept {
  return getEffectiveAxisSpanY();
}

int BrushSettingsService::getEffectiveAxisSpanX() const noexcept {
  return computeSpan(size_x_, exact_);
}

int BrushSettingsService::getEffectiveAxisSpanY() const noexcept {
  return computeSpan(size_y_, exact_);
}

BrushFootprint BrushSettingsService::getBrushFootprint(bool forceSquare) const {
  BrushFootprint footprint;
  footprint.shape = forceSquare ? BrushShape::Square : shape_;
  footprint.size_x = normalizeAxisValue(size_x_);
  footprint.size_y = normalizeAxisValue(size_y_);
  footprint.exact = exact_;
  footprint.aspect_locked = aspect_locked_;
  footprint.span_x = computeSpan(footprint.size_x, exact_);
  footprint.span_y = computeSpan(footprint.size_y, exact_);

  if (!exact_) {
    footprint.min_offset_x = -footprint.size_x;
    footprint.max_offset_x = footprint.size_x;
    footprint.min_offset_y = -footprint.size_y;
    footprint.max_offset_y = footprint.size_y;
    return footprint;
  }

  const auto assignAxis = [](int span, int &minOffset, int &maxOffset) {
    if (span % 2 == 1) {
      minOffset = -(span / 2);
      maxOffset = span / 2;
      return;
    }

    minOffset = -(span / 2);
    maxOffset = (span / 2) - 1;
  };

  assignAxis(footprint.span_x, footprint.min_offset_x,
             footprint.max_offset_x);
  assignAxis(footprint.span_y, footprint.min_offset_y,
             footprint.max_offset_y);
  return footprint;
}

BrushFootprint BrushSettingsService::getSquareBrushFootprint() const {
  return getBrushFootprint(true);
}

std::span<const BrushRowSpan>
BrushSettingsService::getCachedRowSpans(bool forceSquare) const noexcept {
  return forceSquare ? std::span<const BrushRowSpan>(cached_square_row_spans_)
                     : std::span<const BrushRowSpan>(cached_row_spans_);
}

std::span<const std::pair<int, int>>
BrushSettingsService::getCachedOffsets(bool forceSquare) const noexcept {
  return forceSquare
             ? std::span<const std::pair<int, int>>(cached_square_offsets_)
             : std::span<const std::pair<int, int>>(cached_offsets_);
}

std::vector<Domain::Position>
BrushSettingsService::getBrushPositions(const Domain::Position &center,
                                        bool forceSquare) const {
  std::vector<Domain::Position> positions;
  const auto offsets = getCachedOffsets(forceSquare);
  positions.reserve(offsets.size());
  for (const auto &[dx, dy] : offsets) {
    positions.emplace_back(center.x + dx, center.y + dy, center.z);
  }
  return positions;
}

void BrushSettingsService::setPreviewBorder(bool enabled) {
  if (preview_border_ == enabled) {
    return;
  }
  preview_border_ = enabled;
  notifyChanged();
}

void BrushSettingsService::setAutoBorder(bool enabled) {
  if (auto_border_ == enabled) {
    return;
  }
  auto_border_ = enabled;
  notifyChanged();
}

void BrushSettingsService::toggleAutoBorder() {
  setAutoBorder(!auto_border_);
}

void BrushSettingsService::setAlwaysApplyOptionalBorder(bool enabled) {
  if (always_apply_optional_border_ == enabled) return;
  always_apply_optional_border_ = enabled;
  notifyChanged();
}

void BrushSettingsService::setProtectWalls(bool enabled) {
  if (protect_walls_ == enabled) return;
  protect_walls_ = enabled;
  notifyChanged();
}

void BrushSettingsService::setProtectMountains(bool enabled) {
  if (protect_mountains_ == enabled) return;
  protect_mountains_ = enabled;
  notifyChanged();
}

void BrushSettingsService::setLockDoors(bool enabled) {
  if (lock_doors_ == enabled) return;
  lock_doors_ = enabled;
  notifyChanged();
}

void BrushSettingsService::setAutoAssignDoorId(bool enabled) {
  if (auto_assign_door_id_ == enabled) return;
  auto_assign_door_id_ = enabled;
  notifyChanged();
}

void BrushSettingsService::setHouseBrushRemoveItems(bool enabled) {
  if (house_brush_remove_items_ == enabled) return;
  house_brush_remove_items_ = enabled;
  notifyChanged();
}

void BrushSettingsService::setRandomizeDoodads(bool enabled) {
  if (randomize_doodads_ == enabled) return;
  randomize_doodads_ = enabled;
  notifyChanged();
}

void BrushSettingsService::setUseCustomThickness(bool enabled) {
  if (use_custom_thickness_ == enabled) return;
  use_custom_thickness_ = enabled;
  notifyChanged();
}

void BrushSettingsService::setCustomThicknessMod(float value) {
  const float clamped = std::clamp(value, 0.0f, 1.0f);
  if (custom_thickness_mod_ == clamped) return;
  custom_thickness_mod_ = clamped;
  notifyChanged();
}

void BrushSettingsService::setDoodadBrushEraseLike(bool enabled) {
  if (doodad_brush_erase_like_ == enabled) return;
  doodad_brush_erase_like_ = enabled;
  notifyChanged();
}

void BrushSettingsService::setCarpetBrushEraseLike(bool enabled) {
  if (carpet_brush_erase_like_ == enabled) return;
  carpet_brush_erase_like_ = enabled;
  notifyChanged();
}

void BrushSettingsService::setCarpetStackMode(bool enabled) {
  if (carpet_stack_mode_ == enabled) return;
  carpet_stack_mode_ = enabled;
  notifyChanged();
}

void BrushSettingsService::setBorderBrushInvertEdges(bool enabled) {
  if (border_brush_invert_edges_ == enabled) return;
  border_brush_invert_edges_ = enabled;
  notifyChanged();
}

void BrushSettingsService::setBorderBrushMergeWithGround(bool enabled) {
  if (border_brush_merge_with_ground_ == enabled) return;
  border_brush_merge_with_ground_ = enabled;
  notifyChanged();
}

void BrushSettingsService::setEraserLeaveUniqueItems(bool enabled) {
  if (eraser_leave_unique_items_ == enabled) return;
  eraser_leave_unique_items_ = enabled;
  notifyChanged();
}

void BrushSettingsService::setRawLikeSimone(bool enabled) {
  if (raw_like_simone_ == enabled) return;
  raw_like_simone_ = enabled;
  notifyChanged();
}

void BrushSettingsService::setAutoCreateSpawn(bool enabled) {
  if (auto_create_spawn_ == enabled) return;
  auto_create_spawn_ = enabled;
  notifyChanged();
}

void BrushSettingsService::setDefaultSpawnRadius(int radius) {
  radius = std::clamp(radius, MIN_SPAWN_RADIUS, MAX_SPAWN_RADIUS);
  if (default_spawn_radius_ == radius) {
    return;
  }
  default_spawn_radius_ = radius;
  notifyChanged();
}

void BrushSettingsService::setDefaultSpawnTime(int seconds) {
  seconds = std::clamp(seconds, Config::Spawn::MIN_SPAWN_TIME,
                       Config::Spawn::MAX_SPAWN_TIME);
  if (default_spawn_time_ == seconds) {
    return;
  }
  default_spawn_time_ = seconds;
  notifyChanged();
}

void BrushSettingsService::setDefaultCreatureWeight(int weight) {
  weight = std::clamp(weight, Config::Spawn::MIN_CREATURE_WEIGHT,
                      Config::Spawn::MAX_CREATURE_WEIGHT);
  if (default_creature_weight_ == weight) {
    return;
  }
  default_creature_weight_ = weight;
  notifyChanged();
}

void BrushSettingsService::setDrawOnFloorBelow(bool enabled) {
  if (draw_on_floor_below_ == enabled) return;
  draw_on_floor_below_ = enabled;
  notifyChanged();
}

void BrushSettingsService::setFloorBelowOffsetX(int offset) {
  offset = std::clamp(offset, -1, 1);
  if (floor_below_offset_x_ == offset) return;
  floor_below_offset_x_ = offset;
  notifyChanged();
}

void BrushSettingsService::setFloorBelowOffsetY(int offset) {
  offset = std::clamp(offset, -1, 1);
  if (floor_below_offset_y_ == offset) return;
  floor_below_offset_y_ = offset;
  notifyChanged();
}

void BrushSettingsService::notifyExperimentalAutoborderChanged() {
  notifyChanged();
}

int BrushSettingsService::normalizeAxisValue(int value) const {
  return MapEditor::Services::normalizeAxisValue(value, exact_);
}

int BrushSettingsService::nextLegacySize() const {
  return nextSizeFrom(getStandardSize());
}

int BrushSettingsService::previousLegacySize() const {
  return previousSizeFrom(getStandardSize());
}

BrushSettingsService::ListenerId
BrushSettingsService::addSettingsChangedListener(
    OnSettingsChangedCallback callback) {
  if (!callback) {
    return 0;
  }
  const ListenerId id = next_listener_id_++;
  listeners_.emplace_back(id, std::move(callback));
  return id;
}

void BrushSettingsService::removeSettingsChangedListener(ListenerId id) {
  if (id == 0) {
    return;
  }
  std::erase_if(listeners_,
                [id](const auto &entry) { return entry.first == id; });
}

void BrushSettingsService::syncExperimentalRevision() const noexcept {
  if (!experimentalConfigsEqual(experimental_autoborder_,
                                last_synced_experimental_)) {
    if (++revision_ == 0) {
      revision_ = 1;
    }
    last_synced_experimental_ = experimental_autoborder_;
  }
}

void BrushSettingsService::rebuildShapeCacheIfNeeded() {
  if (cached_shape_ == shape_ && cached_size_x_ == size_x_ &&
      cached_size_y_ == size_y_ && cached_exact_ == exact_ &&
      !cached_row_spans_.empty()) {
    return;
  }

  auto buildFor = [](const BrushFootprint &fp,
                     std::vector<BrushRowSpan> &outSpans,
                     std::vector<std::pair<int, int>> &outOffsets) {
    outSpans.clear();
    outOffsets.clear();
    outSpans.reserve(static_cast<size_t>(fp.span_y));
    outOffsets.reserve(static_cast<size_t>(fp.span_x * fp.span_y));
    for (int dy = fp.min_offset_y; dy <= fp.max_offset_y; ++dy) {
      if (fp.shape == BrushShape::Square) {
        outSpans.push_back(
            BrushRowSpan{dy, fp.min_offset_x, fp.max_offset_x});
        for (int dx = fp.min_offset_x; dx <= fp.max_offset_x; ++dx) {
          outOffsets.emplace_back(dx, dy);
        }
        continue;
      }
      int min_dx = fp.max_offset_x + 1;
      int max_dx = fp.min_offset_x - 1;
      for (int dx = fp.min_offset_x; dx <= fp.max_offset_x; ++dx) {
        if (fp.containsOffset(dx, dy)) {
          if (min_dx > fp.max_offset_x) min_dx = dx;
          max_dx = dx;
          outOffsets.emplace_back(dx, dy);
        }
      }
      if (min_dx <= max_dx) {
        outSpans.push_back(BrushRowSpan{dy, min_dx, max_dx});
      }
    }
    if (outSpans.empty()) {
      outSpans.push_back(BrushRowSpan{0, 0, 0});
      outOffsets.emplace_back(0, 0);
    }
  };

  const auto sqFp = getBrushFootprint(true);
  buildFor(sqFp, cached_square_row_spans_, cached_square_offsets_);
  if (shape_ == BrushShape::Square) {
    cached_row_spans_ = cached_square_row_spans_;
    cached_offsets_ = cached_square_offsets_;
  } else {
    buildFor(getBrushFootprint(false), cached_row_spans_, cached_offsets_);
  }

  cached_shape_ = shape_;
  cached_size_x_ = size_x_;
  cached_size_y_ = size_y_;
  cached_exact_ = exact_;
}

void BrushSettingsService::notifyChanged() {
  rebuildShapeCacheIfNeeded();
  if (++revision_ == 0) {
    revision_ = 1;
  }
  last_synced_experimental_ = experimental_autoborder_;
  experimental_dirty_check_ = false;
  std::vector<OnSettingsChangedCallback> snapshot;
  snapshot.reserve(listeners_.size());
  for (const auto &[id, callback] : listeners_) {
    if (callback) {
      snapshot.push_back(callback);
    }
  }
  for (const auto &callback : snapshot) {
    callback();
  }
}

} // namespace MapEditor::Services
