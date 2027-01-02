#pragma once

#include "Brushes/Core/AutoborderExperimentalConfig.h"
#include "Brushes/Core/BrushFootprintTypes.h"
#include "Core/Config.h"
#include "Domain/Position.h"
#include <cstdint>
#include <functional>
#include <span>
#include <utility>
#include <vector>

namespace MapEditor::Brushes {

/**
 * Narrow brush-settings contract consumed by Brushes, Preview, Autoborder, and
 * Fill implementations, decoupling them from Services::BrushSettingsService
 * (and ConfigService persistence).
 */
class IBrushSettings {
public:
  static constexpr int MIN_SPAWN_RADIUS = Config::Spawn::MIN_RADIUS;
  static constexpr int MAX_SPAWN_RADIUS = Config::Spawn::MAX_RADIUS;

  using OnSettingsChangedCallback = std::function<void()>;
  using OnSettingsDestroyingCallback = std::function<void()>;
  using ListenerId = uint64_t;

  virtual ~IBrushSettings() = default;

  [[nodiscard]] virtual BrushShape getBrushShape() const noexcept = 0;
  [[nodiscard]] virtual int getBrushSizeX() const noexcept = 0;
  [[nodiscard]] virtual int getBrushSizeY() const noexcept = 0;
  [[nodiscard]] virtual bool isExactBrushSize() const noexcept = 0;

  virtual void adjustSize(int delta) = 0;
  virtual void increaseSize() = 0;
  virtual void decreaseSize() = 0;

  [[nodiscard]] virtual int getEffectiveWidth() const noexcept = 0;
  [[nodiscard]] virtual int getEffectiveHeight() const noexcept = 0;
  [[nodiscard]] virtual int getEffectiveAxisSpanX() const noexcept = 0;
  [[nodiscard]] virtual int getEffectiveAxisSpanY() const noexcept = 0;
  [[nodiscard]] virtual BrushFootprint
  getBrushFootprint(bool forceSquare = false) const = 0;
  [[nodiscard]] virtual std::span<const BrushRowSpan>
  getCachedRowSpans(bool forceSquare = false) const noexcept = 0;
  [[nodiscard]] virtual std::span<const std::pair<int, int>>
  getCachedOffsets(bool forceSquare = false) const noexcept = 0;
  [[nodiscard]] virtual std::vector<Domain::Position>
  getBrushPositions(const Domain::Position &center,
                    bool forceSquare = false) const = 0;

  [[nodiscard]] virtual bool getPreviewBorder() const noexcept = 0;
  [[nodiscard]] virtual bool getAutoBorder() const noexcept = 0;
  virtual void toggleAutoBorder() = 0;

  [[nodiscard]] virtual bool getAlwaysApplyOptionalBorder() const noexcept = 0;
  [[nodiscard]] virtual bool getProtectWalls() const noexcept = 0;
  [[nodiscard]] virtual bool getProtectMountains() const noexcept = 0;
  [[nodiscard]] virtual bool getLockDoors() const noexcept = 0;
  [[nodiscard]] virtual bool getAutoAssignDoorId() const noexcept = 0;
  [[nodiscard]] virtual bool getHouseBrushRemoveItems() const noexcept = 0;
  [[nodiscard]] virtual bool getRandomizeDoodads() const noexcept = 0;

  virtual void setUseCustomThickness(bool enabled) = 0;
  [[nodiscard]] virtual bool getUseCustomThickness() const noexcept = 0;
  virtual void setCustomThicknessMod(float value) = 0;
  [[nodiscard]] virtual float getCustomThicknessMod() const noexcept = 0;

  [[nodiscard]] virtual bool getDoodadBrushEraseLike() const noexcept = 0;
  [[nodiscard]] virtual bool getCarpetBrushEraseLike() const noexcept = 0;
  [[nodiscard]] virtual bool getCarpetStackMode() const noexcept = 0;
  [[nodiscard]] virtual bool getBorderBrushInvertEdges() const noexcept = 0;
  [[nodiscard]] virtual bool getBorderBrushMergeWithGround() const noexcept = 0;
  [[nodiscard]] virtual bool getEraserLeaveUniqueItems() const noexcept = 0;
  [[nodiscard]] virtual bool getRawLikeSimone() const noexcept = 0;
  [[nodiscard]] virtual bool getAutoCreateSpawn() const noexcept = 0;

  virtual void setDefaultSpawnRadius(int radius) = 0;
  [[nodiscard]] virtual int getDefaultSpawnRadius() const noexcept = 0;
  [[nodiscard]] virtual int getDefaultSpawnTime() const noexcept = 0;
  [[nodiscard]] virtual int getDefaultCreatureWeight() const noexcept = 0;

  [[nodiscard]] virtual bool isDrawOnFloorBelow() const noexcept = 0;
  [[nodiscard]] virtual int getFloorBelowOffsetX() const noexcept = 0;
  [[nodiscard]] virtual int getFloorBelowOffsetY() const noexcept = 0;

  [[nodiscard]] virtual const AutoborderExperimentalConfig &
  getExperimentalAutoborder() const noexcept = 0;

  [[nodiscard]] virtual uint64_t getRevision() const noexcept = 0;

  virtual ListenerId addSettingsChangedListener(
      OnSettingsChangedCallback callback,
      OnSettingsDestroyingCallback onDestroying = {}) = 0;
  virtual void removeSettingsChangedListener(ListenerId id) = 0;
};

} // namespace MapEditor::Brushes
