#pragma once

#include "Brushes/Core/AutoborderExperimentalConfig.h"
#include "Brushes/Core/IBrushSettings.h"
#include "Core/Config.h"
#include "Domain/Position.h"
#include "Services/BrushFootprintCalculator.h"
#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <utility>
#include <vector>

namespace MapEditor::Services {

class ConfigService;

class BrushSettingsService : public ::MapEditor::Brushes::IBrushSettings {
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

  using OnSettingsChangedCallback =
      ::MapEditor::Brushes::IBrushSettings::OnSettingsChangedCallback;
  using ListenerId = ::MapEditor::Brushes::IBrushSettings::ListenerId;

  BrushSettingsService();
  ~BrushSettingsService() noexcept override;
  BrushSettingsService(const BrushSettingsService &) = delete;
  BrushSettingsService &operator=(const BrushSettingsService &) = delete;

  void setBrushShape(BrushShape shape);
  [[nodiscard]] BrushShape getBrushShape() const noexcept override {
    return shape_;
  }

  void setBrushSizeX(int size);
  void setBrushSizeY(int size);
  void setBrushSizeAxes(int sizeX, int sizeY);
  [[nodiscard]] int getBrushSizeX() const noexcept override { return size_x_; }
  [[nodiscard]] int getBrushSizeY() const noexcept override { return size_y_; }

  void setExactBrushSize(bool exact);
  [[nodiscard]] bool isExactBrushSize() const noexcept override {
    return exact_;
  }

  void setBrushAspectRatioLocked(bool locked);
  [[nodiscard]] bool isBrushAspectRatioLocked() const noexcept {
    return aspect_locked_;
  }

  void setStandardSize(int size);
  void adjustSize(int delta) override;
  [[nodiscard]] int getStandardSize() const;
  void increaseSize() override;
  void decreaseSize() override;
  [[nodiscard]] static std::span<const int>
  getStandardSizeProgression() noexcept {
    return LEGACY_SIZE_PROGRESSION;
  }

  [[nodiscard]] int getEffectiveWidth() const noexcept override;
  [[nodiscard]] int getEffectiveHeight() const noexcept override;
  [[nodiscard]] int getEffectiveAxisSpanX() const noexcept override;
  [[nodiscard]] int getEffectiveAxisSpanY() const noexcept override;
  [[nodiscard]] BrushFootprint
  getBrushFootprint(bool forceSquare = false) const override;
  [[nodiscard]] std::span<const BrushRowSpan>
  getCachedRowSpans(bool forceSquare = false) const noexcept override;
  [[nodiscard]] std::span<const std::pair<int, int>>
  getCachedOffsets(bool forceSquare = false) const noexcept override;
  [[nodiscard]] std::vector<Domain::Position>
  getBrushPositions(const Domain::Position &center,
                    bool forceSquare = false) const override;

  void setPreviewBorder(bool enabled);
  [[nodiscard]] bool getPreviewBorder() const noexcept override {
    return preview_border_;
  }

  void setAutoBorder(bool enabled);
  [[nodiscard]] bool getAutoBorder() const noexcept override {
    return auto_border_;
  }
  void toggleAutoBorder() override;

  void setAlwaysApplyOptionalBorder(bool enabled);
  [[nodiscard]] bool getAlwaysApplyOptionalBorder() const noexcept override {
    return always_apply_optional_border_;
  }
  void setProtectWalls(bool enabled);
  [[nodiscard]] bool getProtectWalls() const noexcept override {
    return protect_walls_;
  }
  void setProtectMountains(bool enabled);
  [[nodiscard]] bool getProtectMountains() const noexcept override {
    return protect_mountains_;
  }

  void setLockDoors(bool enabled);
  [[nodiscard]] bool getLockDoors() const noexcept override {
    return lock_doors_;
  }

  void setAutoAssignDoorId(bool enabled);
  [[nodiscard]] bool getAutoAssignDoorId() const noexcept override {
    return auto_assign_door_id_;
  }

  void setHouseBrushRemoveItems(bool enabled);
  [[nodiscard]] bool getHouseBrushRemoveItems() const noexcept override {
    return house_brush_remove_items_;
  }

  void setRandomizeDoodads(bool enabled);
  [[nodiscard]] bool getRandomizeDoodads() const noexcept override {
    return randomize_doodads_;
  }

  void setUseCustomThickness(bool enabled) override;
  [[nodiscard]] bool getUseCustomThickness() const noexcept override {
    return use_custom_thickness_;
  }

  void setCustomThicknessMod(float value) override;
  [[nodiscard]] float getCustomThicknessMod() const noexcept override {
    return custom_thickness_mod_;
  }

  void setDoodadBrushEraseLike(bool enabled);
  [[nodiscard]] bool getDoodadBrushEraseLike() const noexcept override {
    return doodad_brush_erase_like_;
  }

  void setCarpetBrushEraseLike(bool enabled);
  [[nodiscard]] bool getCarpetBrushEraseLike() const noexcept override {
    return carpet_brush_erase_like_;
  }

  void setCarpetStackMode(bool enabled);
  [[nodiscard]] bool getCarpetStackMode() const noexcept override {
    return carpet_stack_mode_;
  }

  void setBorderBrushInvertEdges(bool enabled);
  [[nodiscard]] bool getBorderBrushInvertEdges() const noexcept override {
    return border_brush_invert_edges_;
  }

  void setBorderBrushMergeWithGround(bool enabled);
  [[nodiscard]] bool getBorderBrushMergeWithGround() const noexcept override {
    return border_brush_merge_with_ground_;
  }

  void setEraserLeaveUniqueItems(bool enabled);
  [[nodiscard]] bool getEraserLeaveUniqueItems() const noexcept override {
    return eraser_leave_unique_items_;
  }

  void setRawLikeSimone(bool enabled);
  [[nodiscard]] bool getRawLikeSimone() const noexcept override {
    return raw_like_simone_;
  }

  void setAutoCreateSpawn(bool enabled);
  [[nodiscard]] bool getAutoCreateSpawn() const noexcept override {
    return auto_create_spawn_;
  }

  void setDefaultSpawnRadius(int radius) override;
  [[nodiscard]] int getDefaultSpawnRadius() const noexcept override {
    return default_spawn_radius_;
  }

  void setDefaultSpawnTime(int seconds);
  [[nodiscard]] int getDefaultSpawnTime() const noexcept override {
    return default_spawn_time_;
  }

  void setDefaultCreatureWeight(int weight);
  [[nodiscard]] int getDefaultCreatureWeight() const noexcept override {
    return default_creature_weight_;
  }

  void setDrawOnFloorBelow(bool enabled);
  [[nodiscard]] bool isDrawOnFloorBelow() const noexcept override {
    return draw_on_floor_below_;
  }
  void setFloorBelowOffsetX(int offset);
  [[nodiscard]] int getFloorBelowOffsetX() const noexcept override {
    return floor_below_offset_x_;
  }
  void setFloorBelowOffsetY(int offset);
  [[nodiscard]] int getFloorBelowOffsetY() const noexcept override {
    return floor_below_offset_y_;
  }

  [[nodiscard]] const ::MapEditor::Brushes::AutoborderExperimentalConfig &
  getExperimentalAutoborder() const noexcept override {
    return experimental_autoborder_;
  }
  void setExperimentalAutoborder(
      const ::MapEditor::Brushes::AutoborderExperimentalConfig &config);
  template <typename Mutator>
  void updateExperimentalAutoborder(Mutator &&mutator) {
    auto updated = experimental_autoborder_;
    std::forward<Mutator>(mutator)(updated);
    setExperimentalAutoborder(updated);
  }
  void resetExperimentalAutoborder();

  [[nodiscard]] uint64_t getRevision() const noexcept override {
    return revision_;
  }

  void loadFromConfig(const ConfigService &config);
  void saveToConfig(ConfigService &config) const;

  ListenerId addSettingsChangedListener(
      OnSettingsChangedCallback callback,
      OnSettingsDestroyingCallback onDestroying = {}) override;
  void removeSettingsChangedListener(ListenerId id) override;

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
  bool doodad_brush_erase_like_ = true;
  bool carpet_brush_erase_like_ = true;
  bool carpet_stack_mode_ = true;
  bool border_brush_invert_edges_ = false;
  bool border_brush_merge_with_ground_ = true;
  bool eraser_leave_unique_items_ = true;
  bool raw_like_simone_ = true;
  bool auto_create_spawn_ = false;
  int default_spawn_radius_ = Config::Spawn::DEFAULT_RADIUS;
  int default_spawn_time_ = Config::Spawn::DEFAULT_SPAWN_TIME;
  int default_creature_weight_ = Config::Spawn::DEFAULT_CREATURE_WEIGHT;
  bool draw_on_floor_below_ = false;
  int floor_below_offset_x_ = -1;
  int floor_below_offset_y_ = -1;

  // Session-only experimental autoborder flags (intentionally not persisted).
  ::MapEditor::Brushes::AutoborderExperimentalConfig experimental_autoborder_;
  uint64_t revision_ = 1;

  BrushFootprintCalculator footprint_calculator_;

  struct ListenerEntry {
    ListenerId id = 0;
    OnSettingsChangedCallback on_changed;
    OnSettingsDestroyingCallback on_destroying;
  };
  std::vector<ListenerEntry> listeners_;
  ListenerId next_listener_id_ = 1;

  [[nodiscard]] int normalizeAxisValue(int value) const;
  [[nodiscard]] int nextLegacySize() const;
  [[nodiscard]] int previousLegacySize() const;
  void notifyChanged();
};

} // namespace MapEditor::Services
