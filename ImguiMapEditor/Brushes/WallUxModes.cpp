#include "BrushController.h"

#include "BrushRegistry.h"
#include "Services/BrushSettingsService.h"
#include "Services/Map/WallPushPull.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Preview/WallPushPullPreviewProvider.h"
#include "Types/WallBrush.h"
#include <cstdlib>
#include <format>

namespace MapEditor::Brushes {

struct BrushController::WallUxState {
  bool pushPullArmed = false;
  bool pushPullHasOrigin = false;
  bool pushPullMoved = false;
  bool pushPullAbortedEmpty = false;
  bool pushPullPreviewInstalled = false;
  uint32_t pushPullSeed = 0u;
  Domain::Position pushPullOrigin{0, 0, 0};
  Domain::Position pushPullCursor{0, 0, 0};
  Services::Map::WallPushPullPlan pushPullPlan;
};

void BrushController::WallUxDeleter::operator()(WallUxState *ptr) const noexcept {
  delete ptr;
}

BrushController::WallUxState &BrushController::ensureWallUxState() const {
  if (!wallUx_) {
    wallUx_.reset(new WallUxState());
  }
  return *wallUx_;
}

bool BrushController::isWallPushPullActive() const noexcept {
  return wallUx_ && wallUx_->pushPullArmed;
}

bool BrushController::beginWallPushPullCandidate(uint32_t modifiers,
                                                 bool eraseMode) {
  if (eraseMode || geometricDragActive_ || (modifiers & Modifiers::Alt) == 0 ||
      (modifiers & Modifiers::Shift) != 0 || !currentBrush_ ||
      currentBrush_->getType() != BrushType::Wall || !map_ || !registry_) {
    return false;
  }
  auto &state = ensureWallUxState();
  state.pushPullArmed = true;
  state.pushPullHasOrigin = false;
  state.pushPullMoved = false;
  state.pushPullAbortedEmpty = false;
  state.pushPullPreviewInstalled = false;
  state.pushPullSeed = 0u;
  state.pushPullPlan = {};
  return true;
}

void BrushController::continueWallPushPullStroke(const Domain::Position &pos) {
  if (!wallUx_ || !wallUx_->pushPullArmed || !map_ || !registry_) {
    return;
  }
  auto &state = *wallUx_;
  if (!state.pushPullHasOrigin) {
    state.pushPullHasOrigin = true;
    state.pushPullOrigin = pos;
    state.pushPullCursor = pos;
    if (!Services::Map::hasMovableWallAt(*map_, *registry_, pos)) {
      state.pushPullAbortedEmpty = true;
    }
    return;
  }
  if (state.pushPullAbortedEmpty) {
    if (pos != state.pushPullOrigin) {
      state.pushPullMoved = true;
    }
    return;
  }
  if (pos == state.pushPullOrigin && !state.pushPullMoved) {
    return;
  }

  if (!state.pushPullMoved) {
    state.pushPullSeed =
        (previewService_ && previewService_->getCurrentSeed().has_value())
            ? *previewService_->getCurrentSeed()
            : 0u;
  }
  state.pushPullMoved = true;
  state.pushPullCursor = pos;

  const bool autoBorder =
      !brushSettingsService_ || brushSettingsService_->getAutoBorder();
  const int32_t spanX = brushSettingsService_ ? brushSettingsService_->getEffectiveAxisSpanX() : 1;
  const int32_t spanY = brushSettingsService_ ? brushSettingsService_->getEffectiveAxisSpanY() : 1;
  // Pass Axis::None so the rubber-band wall follows the cursor freely in 2D.
  state.pushPullPlan = Services::Map::planWallPushPull(
      *map_, *registry_, state.pushPullOrigin, pos,
      Services::Map::WallPushAxis::None, autoBorder, state.pushPullSeed, spanX, spanY);

  if (previewService_) {
    auto *provider =
        dynamic_cast<Services::Preview::WallPushPullPreviewProvider *>(
            previewService_->getProvider());
    if (!provider) {
      auto newProvider =
          std::make_unique<Services::Preview::WallPushPullPreviewProvider>();
      provider = newProvider.get();
      previewService_->setProvider(std::move(newProvider));
      state.pushPullPreviewInstalled = true;
    }
    provider->setPlan(state.pushPullPlan);
  }
  lastStrokePos_ = pos;
}

bool BrushController::finishWallPushPullStroke() {
  if (!wallUx_ || !wallUx_->pushPullArmed) {
    return false;
  }
  auto &state = *wallUx_;
  const bool abortedEmpty = state.pushPullAbortedEmpty;
  const bool moved = state.pushPullMoved;
  const Domain::Position origin = state.pushPullOrigin;
  const bool restorePreview = state.pushPullPreviewInstalled;
  auto plan = std::move(state.pushPullPlan);

  state.pushPullArmed = false;
  state.pushPullHasOrigin = false;
  state.pushPullMoved = false;
  state.pushPullAbortedEmpty = false;
  state.pushPullPreviewInstalled = false;
  state.pushPullSeed = 0u;
  state.pushPullPlan = {};

  if (!moved) {
    if (restorePreview) {
      refreshPreviewProvider();
    }
    // Preserve exact Alt+Click behavior (door toggle, chance=0 variant cycle,
    // or placing a wall on an empty tile matching the Alt preview).
    return paintRecordedPosition(origin, strokeModifiers_, true);
  }

  if (abortedEmpty) {
    if (restorePreview) {
      refreshPreviewProvider();
    }
    return false;
  }

  bool applied = false;
  if (map_ && historyManager_ && plan.valid && plan.hasMutation) {
    const auto res =
        Services::Map::applyWallPushPull(*map_, *historyManager_, plan, false);
    if (res.applied) {
      for (const auto &p : res.changedPositions) {
        paintedPositions_.insert(std::make_tuple(p.x, p.y, p.z));
      }
      notifyTilesMutated(res.changedPositions);
      applied = true;
    }
  }
  if (restorePreview) {
    refreshPreviewProvider();
  }
  return applied;
}

void BrushController::refreshActiveWallPushPullPreview() {
  if (!wallUx_ || !wallUx_->pushPullArmed || !wallUx_->pushPullMoved ||
      wallUx_->pushPullAbortedEmpty || !map_ || !registry_) {
    return;
  }
  auto &state = *wallUx_;
  const bool autoBorder =
      !brushSettingsService_ || brushSettingsService_->getAutoBorder();
  const int32_t spanX =
      brushSettingsService_ ? brushSettingsService_->getEffectiveAxisSpanX() : 1;
  const int32_t spanY =
      brushSettingsService_ ? brushSettingsService_->getEffectiveAxisSpanY() : 1;
  state.pushPullPlan = Services::Map::planWallPushPull(
      *map_, *registry_, state.pushPullOrigin, state.pushPullCursor,
      Services::Map::WallPushAxis::None, autoBorder, state.pushPullSeed, spanX, spanY);
  if (previewService_) {
    if (auto *provider =
            dynamic_cast<Services::Preview::WallPushPullPreviewProvider *>(
                previewService_->getProvider())) {
      provider->setPlan(state.pushPullPlan);
    }
  }
}

void BrushController::cancelWallPushPullStroke() {
  if (!wallUx_ || !wallUx_->pushPullArmed) {
    return;
  }
  const bool restorePreview = wallUx_->pushPullPreviewInstalled;
  wallUx_->pushPullArmed = false;
  wallUx_->pushPullHasOrigin = false;
  wallUx_->pushPullMoved = false;
  wallUx_->pushPullAbortedEmpty = false;
  wallUx_->pushPullPreviewInstalled = false;
  wallUx_->pushPullSeed = 0u;
  wallUx_->pushPullPlan = {};
  if (restorePreview) {
    refreshPreviewProvider();
  }
}

std::optional<BrushCursorBadge> BrushController::getActiveCursorBadge() const {
  if (isBucketModeActive()) {
    if (const auto spec = getActiveCursorSpec();
        spec.has_value() && !spec->badgeText.empty()) {
      return BrushCursorBadge{.text = spec->badgeText,
                              .accentColorArgb = spec->badgeAccentArgb};
    }
    return std::nullopt;
  }

  if (wallUx_ && wallUx_->pushPullArmed && wallUx_->pushPullMoved) {
    const auto &plan = wallUx_->pushPullPlan;
    if (!plan.valid || (plan.deltaX == 0 && plan.deltaY == 0)) {
      return BrushCursorBadge{.text = "Wall Stretch: 0 (no change)",
                              .accentColorArgb = 0xFFCCCCCCu};
    }
    std::string dirText;
    if (plan.deltaX != 0) {
      dirText += std::format("{}{}", std::abs(plan.deltaX),
                             plan.deltaX < 0 ? 'W' : 'E');
    }
    if (plan.deltaY != 0) {
      if (!dirText.empty()) dirText += ' ';
      dirText += std::format("{}{}", std::abs(plan.deltaY),
                             plan.deltaY < 0 ? 'N' : 'S');
    }
    const char *clampSuffix = plan.clamped ? ", clamped" : "";
    if (plan.is2DCorner) {
      return BrushCursorBadge{
          .text = std::format("Wall Stretch: {} (corner{})", dirText,
                              clampSuffix),
          .accentColorArgb = 0xFF55E6B0u};
    }
    if (plan.innerWidth > 0) {
      return BrushCursorBadge{
          .text = std::format("Wall Stretch: {} ({}w bay{})", dirText,
                              plan.innerWidth, clampSuffix),
          .accentColorArgb = 0xFF55E6B0u};
    }
    return BrushCursorBadge{
        .text = std::format("Wall Stretch: {}{}", dirText, clampSuffix),
        .accentColorArgb = 0xFF55E6B0u};
  }

  if (geometricDragActive_ && geometricDragStart_.has_value() &&
      geometricDragCurrent_.has_value() && currentBrush_) {
    const auto shape = brushSettingsService_
                           ? brushSettingsService_->getBrushShape()
                           : Services::BrushShape::Square;
    const auto metrics = computeGeometricDragMetrics(
        *currentBrush_, shape, *geometricDragStart_, *geometricDragCurrent_);
    return BrushCursorBadge{
        .text = std::format("{}x{} ({}){}", metrics.width, metrics.height,
                            metrics.tileCount,
                            strokeEraseMode_ ? " [Erase]" : ""),
        .accentColorArgb = strokeEraseMode_ ? 0xFFFF6E6Eu : 0xFF82E1FFu};
  }

  return std::nullopt;
}

} // namespace MapEditor::Brushes
