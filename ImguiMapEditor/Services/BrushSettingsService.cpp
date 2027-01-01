#include "BrushSettingsService.h"

#include "Services/ConfigService.h"
#include <algorithm>
#include <cstdio>
#include <exception>
#include <string>

namespace MapEditor::Services {

namespace {

constexpr const char *kBrushShapeKey = "brush.shape";
constexpr const char *kBrushSizeXKey = "brush.size_x";
constexpr const char *kBrushSizeYKey = "brush.size_y";
constexpr const char *kBrushExactKey = "brush.exact_size";
constexpr const char *kBrushAspectLockedKey = "brush.aspect_locked";
constexpr const char *kPreviewBorderKey = "brush.preview_border";
constexpr const char *kAutoBorderKey = "brush.autoborder";
constexpr const char *kAlwaysApplyOptionalBorderKey =
    "brush.always_apply_optional_border";
constexpr const char *kProtectWallsKey = "brush.protect_walls";
constexpr const char *kProtectMountainsKey = "brush.protect_mountains";
constexpr const char *kLockDoorsKey = "brush.lock_doors";
constexpr const char *kAutoAssignDoorIdKey = "brush.auto_assign_door_id";
constexpr const char *kHouseBrushRemoveItemsKey =
    "brush.house_brush_remove_items";
constexpr const char *kRandomizeDoodadsKey = "brush.randomize_doodads";
constexpr const char *kDoodadEraseLikeKey = "brush.doodad_erase_like";
constexpr const char *kCarpetEraseLikeKey = "brush.carpet_erase_like";
constexpr const char *kCarpetStackModeKey = "brush.carpet_stack_mode";
constexpr const char *kBorderBrushInvertEdgesKey =
    "brush.border_brush_invert_edges";
constexpr const char *kBorderBrushMergeWithGroundKey =
    "brush.border_brush_merge_with_ground";
constexpr const char *kEraserLeaveUniqueItemsKey =
    "brush.eraser_leave_unique_items";
constexpr const char *kRawLikeSimoneKey = "brush.raw_like_simone";
constexpr const char *kAutoCreateSpawnKey = "brush.auto_create_spawn";
constexpr const char *kDefaultSpawnRadiusKey = "brush.default_spawn_radius";
constexpr const char *kDefaultSpawnTimeKey = "brush.default_spawn_time";
constexpr const char *kDefaultCreatureWeightKey =
    "brush.default_creature_weight";
constexpr const char *kDrawOnFloorBelowKey = "brush.draw_on_floor_below";
constexpr const char *kFloorBelowOffsetXKey = "brush.floor_below_offset_x";
constexpr const char *kFloorBelowOffsetYKey = "brush.floor_below_offset_y";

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

[[nodiscard]] bool experimentalConfigsEqual(
    const ::MapEditor::Brushes::AutoborderExperimentalConfig &a,
    const ::MapEditor::Brushes::AutoborderExperimentalConfig &b) noexcept {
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

BrushSettingsService::BrushSettingsService() {
  footprint_calculator_.rebuildIfNeeded(shape_, normalizeAxisValue(size_x_),
                                        normalizeAxisValue(size_y_), exact_);
}

BrushSettingsService::~BrushSettingsService() noexcept {
  auto destroying = std::move(listeners_);
  listeners_.clear();
  for (const auto &entry : destroying) {
    if (!entry.on_destroying) {
      continue;
    }
    try {
      entry.on_destroying();
    } catch (const std::exception &e) {
      std::fputs("[BrushSettingsService] Listener threw during destruction: ",
                 stderr);
      std::fputs(e.what(), stderr);
      std::fputc('\n', stderr);
    }
  }
}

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
  return BrushFootprintCalculator::computeSpan(size_x_, exact_);
}

int BrushSettingsService::getEffectiveAxisSpanY() const noexcept {
  return BrushFootprintCalculator::computeSpan(size_y_, exact_);
}

BrushFootprint BrushSettingsService::getBrushFootprint(bool forceSquare) const {
  return BrushFootprintCalculator::computeFootprint(
      shape_, normalizeAxisValue(size_x_), normalizeAxisValue(size_y_), exact_,
      forceSquare);
}

std::span<const BrushRowSpan>
BrushSettingsService::getCachedRowSpans(bool forceSquare) const noexcept {
  return footprint_calculator_.getCachedRowSpans(forceSquare);
}

std::span<const std::pair<int, int>>
BrushSettingsService::getCachedOffsets(bool forceSquare) const noexcept {
  return footprint_calculator_.getCachedOffsets(forceSquare);
}

std::vector<Domain::Position>
BrushSettingsService::getBrushPositions(const Domain::Position &center,
                                        bool forceSquare) const {
  return footprint_calculator_.getPositions(center, forceSquare);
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

void BrushSettingsService::setExperimentalAutoborder(
    const ::MapEditor::Brushes::AutoborderExperimentalConfig &config) {
  if (experimentalConfigsEqual(experimental_autoborder_, config)) {
    return;
  }
  experimental_autoborder_ = config;
  notifyChanged();
}

void BrushSettingsService::resetExperimentalAutoborder() {
  auto reset = experimental_autoborder_;
  reset.resetToStrictRmeParity();
  setExperimentalAutoborder(reset);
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
    OnSettingsChangedCallback callback,
    OnSettingsDestroyingCallback onDestroying) {
  if (!callback && !onDestroying) {
    return 0;
  }
  const ListenerId id = next_listener_id_++;
  listeners_.push_back(ListenerEntry{
      .id = id,
      .on_changed = std::move(callback),
      .on_destroying = std::move(onDestroying),
  });
  return id;
}

void BrushSettingsService::removeSettingsChangedListener(ListenerId id) {
  if (id == 0) {
    return;
  }
  std::erase_if(listeners_,
                [id](const ListenerEntry &entry) { return entry.id == id; });
}

void BrushSettingsService::loadFromConfig(const ConfigService &config) {
  const auto shapeName = config.get<std::string>(kBrushShapeKey, "square");
  shape_ = shapeName == "circle" ? BrushShape::Circle : BrushShape::Square;
  exact_ = config.get<bool>(kBrushExactKey, true);
  aspect_locked_ = config.get<bool>(kBrushAspectLockedKey, true);
  size_x_ = normalizeAxisValue(config.get<int>(kBrushSizeXKey, 1));
  size_y_ = aspect_locked_
                ? size_x_
                : normalizeAxisValue(config.get<int>(kBrushSizeYKey, 1));
  preview_border_ = config.get<bool>(kPreviewBorderKey, true);
  auto_border_ = config.get<bool>(kAutoBorderKey, true);
  always_apply_optional_border_ =
      config.get<bool>(kAlwaysApplyOptionalBorderKey, false);
  protect_walls_ = config.get<bool>(kProtectWallsKey, false);
  protect_mountains_ = config.get<bool>(kProtectMountainsKey, false);
  lock_doors_ = config.get<bool>(kLockDoorsKey, false);
  auto_assign_door_id_ = config.get<bool>(kAutoAssignDoorIdKey, true);
  house_brush_remove_items_ =
      config.get<bool>(kHouseBrushRemoveItemsKey, false);
  randomize_doodads_ = config.get<bool>(kRandomizeDoodadsKey, false);
  // Custom thickness override is intentionally session-only (not persisted).
  use_custom_thickness_ = false;
  custom_thickness_mod_ = 1.0f;
  doodad_brush_erase_like_ = config.get<bool>(kDoodadEraseLikeKey, true);
  carpet_brush_erase_like_ = config.get<bool>(kCarpetEraseLikeKey, true);
  carpet_stack_mode_ = config.get<bool>(kCarpetStackModeKey, true);
  border_brush_invert_edges_ =
      config.get<bool>(kBorderBrushInvertEdgesKey, false);
  border_brush_merge_with_ground_ =
      config.get<bool>(kBorderBrushMergeWithGroundKey, true);
  eraser_leave_unique_items_ =
      config.get<bool>(kEraserLeaveUniqueItemsKey, true);
  raw_like_simone_ = config.get<bool>(kRawLikeSimoneKey, true);
  auto_create_spawn_ = config.get<bool>(kAutoCreateSpawnKey, false);
  default_spawn_radius_ =
      std::clamp(config.get<int>(kDefaultSpawnRadiusKey,
                                 Config::Spawn::DEFAULT_RADIUS),
                 MIN_SPAWN_RADIUS, MAX_SPAWN_RADIUS);
  default_spawn_time_ =
      std::clamp(config.get<int>(kDefaultSpawnTimeKey,
                                 Config::Spawn::DEFAULT_SPAWN_TIME),
                 Config::Spawn::MIN_SPAWN_TIME, Config::Spawn::MAX_SPAWN_TIME);
  default_creature_weight_ =
      std::clamp(config.get<int>(kDefaultCreatureWeightKey,
                                 Config::Spawn::DEFAULT_CREATURE_WEIGHT),
                 Config::Spawn::MIN_CREATURE_WEIGHT,
                 Config::Spawn::MAX_CREATURE_WEIGHT);
  draw_on_floor_below_ = config.get<bool>(kDrawOnFloorBelowKey, false);
  floor_below_offset_x_ =
      std::clamp(config.get<int>(kFloorBelowOffsetXKey, -1), -1, 1);
  floor_below_offset_y_ =
      std::clamp(config.get<int>(kFloorBelowOffsetYKey, -1), -1, 1);
  notifyChanged();
}

void BrushSettingsService::saveToConfig(ConfigService &config) const {
  config.set(kBrushShapeKey, shape_ == BrushShape::Circle ? "circle" : "square");
  config.set(kBrushSizeXKey, size_x_);
  config.set(kBrushSizeYKey, size_y_);
  config.set(kBrushExactKey, exact_);
  config.set(kBrushAspectLockedKey, aspect_locked_);
  config.set(kPreviewBorderKey, preview_border_);
  config.set(kAutoBorderKey, auto_border_);
  config.set(kAlwaysApplyOptionalBorderKey, always_apply_optional_border_);
  config.set(kProtectWallsKey, protect_walls_);
  config.set(kProtectMountainsKey, protect_mountains_);
  config.set(kLockDoorsKey, lock_doors_);
  config.set(kAutoAssignDoorIdKey, auto_assign_door_id_);
  config.set(kHouseBrushRemoveItemsKey, house_brush_remove_items_);
  config.set(kRandomizeDoodadsKey, randomize_doodads_);
  config.set(kDoodadEraseLikeKey, doodad_brush_erase_like_);
  config.set(kCarpetEraseLikeKey, carpet_brush_erase_like_);
  config.set(kCarpetStackModeKey, carpet_stack_mode_);
  config.set(kBorderBrushInvertEdgesKey, border_brush_invert_edges_);
  config.set(kBorderBrushMergeWithGroundKey, border_brush_merge_with_ground_);
  config.set(kEraserLeaveUniqueItemsKey, eraser_leave_unique_items_);
  config.set(kRawLikeSimoneKey, raw_like_simone_);
  config.set(kAutoCreateSpawnKey, auto_create_spawn_);
  config.set(kDefaultSpawnRadiusKey, default_spawn_radius_);
  config.set(kDefaultSpawnTimeKey, default_spawn_time_);
  config.set(kDefaultCreatureWeightKey, default_creature_weight_);
  config.set(kDrawOnFloorBelowKey, draw_on_floor_below_);
  config.set(kFloorBelowOffsetXKey, floor_below_offset_x_);
  config.set(kFloorBelowOffsetYKey, floor_below_offset_y_);
}

void BrushSettingsService::notifyChanged() {
  footprint_calculator_.rebuildIfNeeded(shape_, normalizeAxisValue(size_x_),
                                        normalizeAxisValue(size_y_), exact_);
  if (++revision_ == 0) {
    revision_ = 1;
  }
  std::vector<OnSettingsChangedCallback> snapshot;
  snapshot.reserve(listeners_.size());
  for (const auto &entry : listeners_) {
    if (entry.on_changed) {
      snapshot.push_back(entry.on_changed);
    }
  }
  for (const auto &callback : snapshot) {
    callback();
  }
}

} // namespace MapEditor::Services
