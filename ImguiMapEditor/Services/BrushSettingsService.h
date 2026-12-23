#pragma once

#include "Core/Config.h"
#include "Domain/Position.h"
#include "Services/Autoborder/AutoborderExperimentalConfig.h"
#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <utility>
#include <vector>

namespace MapEditor::Services {

class ConfigService;

enum class BrushShape {
  Square,
  Circle,
};

struct BrushFootprint {
  BrushShape shape = BrushShape::Square;
  int size_x = 1;
  int size_y = 1;
  bool exact = true;
  bool aspect_locked = true;
  int span_x = 1;
  int span_y = 1;
  int min_offset_x = 0;
  int max_offset_x = 0;
  int min_offset_y = 0;
  int max_offset_y = 0;

  [[nodiscard]] bool containsOffset(int dx, int dy) const;
  [[nodiscard]] int legacySize() const;
};

class BrushSettingsService {
public:
  static constexpr int MIN_RADIUS_AXIS_SIZE = 0;
  static constexpr int MIN_EXACT_AXIS_SIZE = 1;
  static constexpr int MAX_EXACT_AXIS_SIZE = 100;
  static constexpr int MAX_RADIUS_AXIS_SIZE = 50;
  static constexpr int MAX_AXIS_SIZE = MAX_EXACT_AXIS_SIZE;
  [[nodiscard]] static constexpr int maxAxisSize(bool exact) noexcept {
    return exact ? MAX_EXACT_AXIS_SIZE : MAX_RADIUS_AXIS_SIZE;
  }
  static constexpr int MIN_SPAWN_RADIUS = Config::Spawn::MIN_RADIUS;
  static constexpr int MAX_SPAWN_RADIUS = Config::Spawn::MAX_RADIUS;
  static constexpr std::array<int, 7> LEGACY_SIZE_PROGRESSION{0, 1, 2, 4, 6,
                                                              8, 11};

  using OnSettingsChangedCallback = std::function<void()>;
  using ListenerId = uint64_t;

  BrushSettingsService() = default;
  ~BrushSettingsService() = default;
  BrushSettingsService(const BrushSettingsService &) = delete;
  BrushSettingsService &operator=(const BrushSettingsService &) = delete;

  void setBrushShape(BrushShape shape);
  [[nodiscard]] BrushShape getBrushShape() const { return shape_; }

  void setBrushSizeX(int size);
  void setBrushSizeY(int size);
  void setBrushSizeAxes(int sizeX, int sizeY);
  [[nodiscard]] int getBrushSizeX() const { return size_x_; }
  [[nodiscard]] int getBrushSizeY() const { return size_y_; }

  void setExactBrushSize(bool exact);
  [[nodiscard]] bool isExactBrushSize() const { return exact_; }

  void setBrushAspectRatioLocked(bool locked);
  [[nodiscard]] bool isBrushAspectRatioLocked() const {
    return aspect_locked_;
  }

  void setStandardSize(int size);
  void adjustSize(int delta);
  [[nodiscard]] int getStandardSize() const;
  void increaseSize();
  void decreaseSize();
  [[nodiscard]] static std::span<const int> getStandardSizeProgression() {
    return LEGACY_SIZE_PROGRESSION;
  }

  [[nodiscard]] int getEffectiveWidth() const;
  [[nodiscard]] int getEffectiveHeight() const;
  [[nodiscard]] int getEffectiveAxisSpanX() const;
  [[nodiscard]] int getEffectiveAxisSpanY() const;
  [[nodiscard]] BrushFootprint getBrushFootprint(bool forceSquare = false) const;
  [[nodiscard]] BrushFootprint getSquareBrushFootprint() const;
  [[nodiscard]] std::vector<std::pair<int, int>> getBrushOffsets(bool forceSquare = false) const;
  [[nodiscard]] std::vector<std::pair<int, int>> getSquareBrushOffsets() const;
  [[nodiscard]] std::vector<Domain::Position>
  getBrushPositions(const Domain::Position &center, bool forceSquare = false) const;

  void setPreviewBorder(bool enabled);
  [[nodiscard]] bool getPreviewBorder() const { return preview_border_; }

  void setAutoBorder(bool enabled);
  [[nodiscard]] bool getAutoBorder() const { return auto_border_; }
  void toggleAutoBorder();

  void setAlwaysApplyOptionalBorder(bool enabled);
  [[nodiscard]] bool getAlwaysApplyOptionalBorder() const {
    return always_apply_optional_border_;
  }
  void setProtectWalls(bool enabled);
  [[nodiscard]] bool getProtectWalls() const { return protect_walls_; }
  void setProtectMountains(bool enabled);
  [[nodiscard]] bool getProtectMountains() const { return protect_mountains_; }

  void setLockDoors(bool enabled);
  [[nodiscard]] bool getLockDoors() const { return lock_doors_; }

  void setAutoAssignDoorId(bool enabled);
  [[nodiscard]] bool getAutoAssignDoorId() const {
    return auto_assign_door_id_;
  }

  void setHouseBrushRemoveItems(bool enabled);
  [[nodiscard]] bool getHouseBrushRemoveItems() const {
    return house_brush_remove_items_;
  }

  void setRandomizeDoodads(bool enabled);
  [[nodiscard]] bool getRandomizeDoodads() const {
    return randomize_doodads_;
  }

  void setUseCustomThickness(bool enabled);
  [[nodiscard]] bool getUseCustomThickness() const {
    return use_custom_thickness_;
  }

  void setCustomThicknessMod(float value);
  [[nodiscard]] float getCustomThicknessMod() const {
    return custom_thickness_mod_;
  }

  void setDoodadBrushEraseLike(bool enabled);
  [[nodiscard]] bool getDoodadBrushEraseLike() const {
    return doodad_brush_erase_like_;
  }

  void setEraserLeaveUniqueItems(bool enabled);
  [[nodiscard]] bool getEraserLeaveUniqueItems() const {
    return eraser_leave_unique_items_;
  }

  void setRawLikeSimone(bool enabled);
  [[nodiscard]] bool getRawLikeSimone() const { return raw_like_simone_; }

  void setAutoCreateSpawn(bool enabled);
  [[nodiscard]] bool getAutoCreateSpawn() const { return auto_create_spawn_; }

  void setDefaultSpawnRadius(int radius);
  [[nodiscard]] int getDefaultSpawnRadius() const {
    return default_spawn_radius_;
  }

  void setDefaultSpawnTime(int seconds);
  [[nodiscard]] int getDefaultSpawnTime() const { return default_spawn_time_; }

  void setDefaultCreatureWeight(int weight);
  [[nodiscard]] int getDefaultCreatureWeight() const {
    return default_creature_weight_;
  }

  void setDrawOnFloorBelow(bool enabled);
  [[nodiscard]] bool isDrawOnFloorBelow() const {
    return draw_on_floor_below_;
  }
  void setFloorBelowOffsetX(int offset);
  [[nodiscard]] int getFloorBelowOffsetX() const {
    return floor_below_offset_x_;
  }
  void setFloorBelowOffsetY(int offset);
  [[nodiscard]] int getFloorBelowOffsetY() const {
    return floor_below_offset_y_;
  }

  [[nodiscard]] const Autoborder::AutoborderExperimentalConfig &
  getExperimentalAutoborder() const noexcept {
    return experimental_autoborder_;
  }
  [[nodiscard]] Autoborder::AutoborderExperimentalConfig &
  getMutableExperimentalAutoborder() noexcept {
    return experimental_autoborder_;
  }
  void notifyExperimentalAutoborderChanged();

  void loadFromConfig(const ConfigService &config);
  void saveToConfig(ConfigService &config) const;

  ListenerId addSettingsChangedListener(OnSettingsChangedCallback callback);
  void removeSettingsChangedListener(ListenerId id);

private:
  BrushShape shape_ = BrushShape::Square;
  int size_x_ = 1;
  int size_y_ = 1;
  bool exact_ = true;
  bool aspect_locked_ = true;

  bool preview_border_ = true;
  bool auto_border_ = true;
  bool always_apply_optional_border_ = false;
  bool protect_walls_ = false;
  bool protect_mountains_ = false;
  bool lock_doors_ = false;
  bool auto_assign_door_id_ = true;
  bool house_brush_remove_items_ = false;
  bool randomize_doodads_ = false;
  bool use_custom_thickness_ = false;
  float custom_thickness_mod_ = 1.0f;
  bool doodad_brush_erase_like_ = false;
  bool eraser_leave_unique_items_ = true;
  bool raw_like_simone_ = true;
  bool auto_create_spawn_ = false;
  int default_spawn_radius_ = 3;
  int default_spawn_time_ = 60;
  int default_creature_weight_ = Config::Spawn::DEFAULT_CREATURE_WEIGHT;
  bool draw_on_floor_below_ = false;
  int floor_below_offset_x_ = -1;
  int floor_below_offset_y_ = -1;

  // Session-only experimental autoborder flags (intentionally not persisted).
  Autoborder::AutoborderExperimentalConfig experimental_autoborder_;

  std::vector<std::pair<ListenerId, OnSettingsChangedCallback>> listeners_;
  ListenerId next_listener_id_ = 1;

  [[nodiscard]] int normalizeAxisValue(int value) const;
  [[nodiscard]] int nextLegacySize() const;
  [[nodiscard]] int previousLegacySize() const;
  void notifyChanged();
};

} // namespace MapEditor::Services
