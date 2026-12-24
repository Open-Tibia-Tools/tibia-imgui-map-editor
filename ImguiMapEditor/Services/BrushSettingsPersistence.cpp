#include "BrushSettingsService.h"

#include "Services/ConfigService.h"
#include <algorithm>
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

} // namespace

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

} // namespace MapEditor::Services
