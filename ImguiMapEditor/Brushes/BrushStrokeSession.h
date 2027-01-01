#pragma once

#include "Brushes/BrushDragShapes.h"
#include "Brushes/BrushTileExecutor.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/GeometricDragStroke.h"
#include "Brushes/OrganicBorderStroke.h"
#include "Brushes/StrokeFootprintRasterizer.h"
#include "Brushes/WallHollowStroke.h"
#include "Brushes/WallPushPullStroke.h"
#include "Domain/Position.h"
#include "Domain/Spatial/ChunkTileMask.h"
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
class IClientDataProvider;
namespace History {
class HistoryManager;
}
} // namespace MapEditor::Domain

namespace MapEditor::Services {
namespace Autoborder {
class AutoborderEngine;
}
} // namespace MapEditor::Services

namespace MapEditor::Brushes {

class BrushSelectionState;
class BuiltinBrushSet;

/**
 * Owns active brush stroke lifecycle (painted positions, stroke modifiers,
 * line interpolation, Alt-ground replace latch) and orchestrates
 * BrushTileExecutor, GeometricDragStroke, OrganicBorderStroke,
 * WallHollowUnionStroke, and WallPushPullStroke.
 */
class BrushStrokeSession {
public:
  using NotifyCallback = BrushTileExecutor::NotifyCallback;
  using StrokeCommittedCallback = std::function<void()>;

  BrushStrokeSession(BuiltinBrushSet &builtins, BrushSelectionState &selection,
                     std::function<void()> cancelBucketMode) noexcept;

  BrushStrokeSession(const BrushStrokeSession &) = delete;
  BrushStrokeSession &operator=(const BrushStrokeSession &) = delete;

  void bindContext(Domain::ChunkedMap *map,
                   Domain::History::HistoryManager *historyManager,
                   const Domain::IClientDataProvider *clientData,
                   uint64_t sessionId = 0) noexcept;
  [[nodiscard]] uint64_t boundSessionId() const noexcept { return sessionId_; }
  void setTilesMutatedCallback(NotifyCallback callback) {
    onTilesMutated_ = std::move(callback);
  }
  [[nodiscard]] const NotifyCallback &getTilesMutatedCallback() const noexcept {
    return onTilesMutated_;
  }
  void setTilesVisualRollbackCallback(NotifyCallback callback) {
    onTilesVisualRollback_ = std::move(callback);
  }
  void setStrokeCommittedCallback(StrokeCommittedCallback callback) {
    onStrokeCommitted_ = std::move(callback);
  }
  [[nodiscard]] Services::Autoborder::AutoborderEngine &
  getAutoborderEngine() noexcept {
    return executor_.getAutoborderEngine();
  }

  bool applyBrush(const Domain::Position &pos, uint32_t modifiers = 0);
  bool eraseBrush(const Domain::Position &pos, uint32_t modifiers = 0);

  void beginStroke(uint32_t modifiers = 0, bool eraseMode = false);
  void continueStroke(const Domain::Position &pos);
  void updateStrokeModifiers(uint32_t modifiers);
  bool endStroke(std::optional<bool> releaseEraseMode = std::nullopt);
  void cancelStroke();

  void resetTransientModes();
  void cancelWallPushPull();
  void refreshActiveWallPushPullPreview();

  [[nodiscard]] bool isSeedSteppingActive() const noexcept;
  [[nodiscard]] bool canStepPreviewSeedBack() const noexcept;
  bool stepPreviewSeed(int delta);

  [[nodiscard]] bool isInStroke() const noexcept { return strokeFlags_.active; }
  [[nodiscard]] bool isStrokeEraseMode() const noexcept {
    return strokeFlags_.eraseMode;
  }
  [[nodiscard]] bool isGeometricDragActive() const noexcept {
    return geometricDrag_.isGeometricActive();
  }
  [[nodiscard]] bool isWallPushPullActive() const noexcept {
    return wallPushPull_.isActive();
  }
  [[nodiscard]] uint32_t getLatchedStrokeModifiers() const noexcept {
    uint32_t mods = strokeFlags_.modifiers;
    if (strokeFlags_.eraseMode) {
      mods |= Modifiers::Ctrl;
    }
    return mods;
  }
  [[nodiscard]] std::optional<BrushCursorBadge> getActiveCursorBadge() const;

private:
  enum class StrokeDispatchMode : uint8_t {
    GroundLike,
    WallLike,
    DoorLike,
    DoodadLike,
    PointLike,
    SpawnRect,
    GeometricDrag,
  };

  [[nodiscard]] StrokeDispatchMode getDispatchMode() const noexcept;
  [[nodiscard]] WallPushPullStroke::Context makeWallPushPullContext();
  [[nodiscard]] std::vector<Domain::Position>
  getBrushPositionsForCenter(const Domain::Position &center) const;
  void collectFreshLineFootprint(
      std::span<const Domain::Position> linePositions,
      std::vector<Domain::Position> &outFresh,
      bool collapseToSingleTile = false);
  bool finishSingleClick(const IBrush *brush, bool eraseMode,
                         uint32_t modifiers);

  void notifyTilesMutated(const std::vector<Domain::Position> &positions) const;
  void notifyTilesVisualRollback(
      const std::vector<Domain::Position> &positions) const;
  void clearStrokeScratch() noexcept;
  void latchAltGroundReplaceIfNeeded(const Domain::Position &anchor,
                                     uint32_t modifiers);
  bool tryContinueOrganicStroke(const Domain::Position &pos,
                                std::vector<Domain::Position> &outLine);
  void paintExpandedCenter(const Domain::Position &center, uint32_t modifiers);
  void continueGroundLikeStroke(const Domain::Position &pos);
  void continueWallLikeStroke(const Domain::Position &pos);
  void continueDoorOrPointStroke(const Domain::Position &pos);
  void continueDoodadLikeStroke(const Domain::Position &pos);
  void resetStrokeState();

  BuiltinBrushSet &builtins_;
  BrushSelectionState &selection_;
  std::function<void()> cancelBucketMode_;

  Domain::ChunkedMap *map_ = nullptr;
  Domain::History::HistoryManager *historyManager_ = nullptr;
  const Domain::IClientDataProvider *clientData_ = nullptr;
  uint64_t sessionId_ = 0;
  NotifyCallback onTilesMutated_;
  NotifyCallback onTilesVisualRollback_;
  StrokeCommittedCallback onStrokeCommitted_;

  BrushTileExecutor::StrokeFlags strokeFlags_{};
  Domain::ChunkTileMask paintedMask_;
  Domain::ChunkTileMask visitedStrokeCenters_;
  StrokeFootprintRasterizer footprintRasterizer_;
  std::vector<Domain::Position> freshFootprintScratch_;
  std::optional<Domain::Position> lastStrokePos_;
  DrawContext::AltGroundReplaceState altReplaceState_{};

  BrushTileExecutor executor_;
  GeometricDragStroke geometricDrag_;
  OrganicBorderStroke organicBorder_;
  WallHollowUnionStroke wallHollow_;
  WallPushPullStroke wallPushPull_;
};

} // namespace MapEditor::Brushes
