#include "WallPushPullStroke.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Core/IBrushSettings.h"
#include "Brushes/Core/IPreviewSession.h"
#include <cstdlib>
#include <format>
#include <utility>
#include <vector>

namespace MapEditor::Brushes {

namespace {

bool pushWallPushPullPreview(IPreviewSession &previewService,
                             const Services::Map::WallPushPullPlan &plan,
                             bool installIfAbsent) {
  std::vector<WallPushPullPreviewTile> tiles;
  tiles.reserve(plan.diffs.size());
  for (const auto &diff : plan.diffs) {
    tiles.push_back({.position = diff.position, .after = diff.after.get()});
  }
  return previewService.updateWallPushPullPreview(
      {
          .valid = plan.valid,
          .origin = plan.origin,
          .placedPositions = plan.placedPositions,
          .removedPositions = plan.removedPositions,
          .tiles = tiles,
      },
      installIfAbsent);
}

} // namespace

void WallPushPullStroke::clearState() noexcept {
  armed_ = false;
  hasOrigin_ = false;
  moved_ = false;
  abortedEmpty_ = false;
  previewInstalled_ = false;
  seed_ = 0u;
  plan_ = {};
  cachedBadgeText_.clear();
  cachedBadgeAccent_ = 0xFFCCCCCCu;
}

bool WallPushPullStroke::beginCandidate(const IBrush *activeBrush,
                                        uint32_t modifiers, bool eraseMode,
                                        bool geometricDragActive,
                                        const Domain::ChunkedMap *map,
                                        const BrushRegistry *registry) noexcept {
  if (eraseMode || geometricDragActive || (modifiers & Modifiers::Alt) == 0 ||
      (modifiers & Modifiers::Shift) != 0 || !activeBrush ||
      activeBrush->getType() != BrushType::Wall || !map || !registry) {
    return false;
  }
  clearState();
  armed_ = true;
  return true;
}

bool WallPushPullStroke::continueAt(const Context &ctx,
                                    const Domain::Position &pos) {
  if (!armed_ || !ctx.map || !ctx.registry) {
    return false;
  }
  if (!hasOrigin_) {
    hasOrigin_ = true;
    origin_ = pos;
    cursor_ = pos;
    if (!Services::Map::hasMovableWallAt(*ctx.map, *ctx.registry, pos)) {
      abortedEmpty_ = true;
    }
    return false;
  }
  if (abortedEmpty_) {
    if (pos != origin_) {
      moved_ = true;
      updateCachedBadge();
    }
    return false;
  }
  if (pos == origin_ && !moved_) {
    return false;
  }

  if (!moved_) {
    seed_ = (ctx.previewService &&
             ctx.previewService->getCurrentSeed().has_value())
                ? *ctx.previewService->getCurrentSeed()
                : 0u;
  }
  moved_ = true;
  cursor_ = pos;

  const bool autoBorder = !ctx.settings || ctx.settings->getAutoBorder();
  const int32_t spanX =
      ctx.settings ? ctx.settings->getEffectiveAxisSpanX() : 1;
  const int32_t spanY =
      ctx.settings ? ctx.settings->getEffectiveAxisSpanY() : 1;
  plan_ = Services::Map::planWallPushPull(
      *ctx.map, *ctx.registry, origin_, pos, Services::Map::WallPushAxis::None,
      autoBorder, seed_, spanX, spanY);
  updateCachedBadge();

  if (ctx.previewService &&
      pushWallPushPullPreview(*ctx.previewService, plan_, true)) {
    previewInstalled_ = true;
  }
  return true;
}

WallPushPullStroke::FinishResult
WallPushPullStroke::finish(const Context &ctx) {
  FinishResult result;
  if (!armed_) {
    return result;
  }

  const bool abortedEmpty = abortedEmpty_;
  const bool moved = moved_;
  const Domain::Position origin = origin_;
  const bool restorePreview = previewInstalled_;
  auto plan = std::move(plan_);
  clearState();

  if (!moved) {
    if (restorePreview && ctx.onRestorePreview) {
      ctx.onRestorePreview();
    }
    result.fallbackToAltClick = true;
    result.origin = origin;
    return result;
  }

  if (abortedEmpty) {
    if (restorePreview && ctx.onRestorePreview) {
      ctx.onRestorePreview();
    }
    return result;
  }

  if (ctx.map && ctx.history && plan.valid && plan.hasMutation) {
    const auto res =
        Services::Map::applyWallPushPull(*ctx.map, *ctx.history, plan, false);
    if (res.applied) {
      result.applied = true;
      result.changedPositions = res.changedPositions;
    }
  }
  if (restorePreview && ctx.onRestorePreview) {
    ctx.onRestorePreview();
  }
  return result;
}

void WallPushPullStroke::refreshPreview(const Context &ctx) {
  if (!armed_ || !moved_ || abortedEmpty_ || !ctx.map || !ctx.registry) {
    return;
  }
  const bool autoBorder = !ctx.settings || ctx.settings->getAutoBorder();
  const int32_t spanX =
      ctx.settings ? ctx.settings->getEffectiveAxisSpanX() : 1;
  const int32_t spanY =
      ctx.settings ? ctx.settings->getEffectiveAxisSpanY() : 1;
  plan_ = Services::Map::planWallPushPull(
      *ctx.map, *ctx.registry, origin_, cursor_,
      Services::Map::WallPushAxis::None, autoBorder, seed_, spanX, spanY);
  updateCachedBadge();
  if (ctx.previewService) {
    (void)pushWallPushPullPreview(*ctx.previewService, plan_, false);
  }
}

void WallPushPullStroke::cancel(const std::function<void()> &onRestorePreview) {
  if (!armed_) {
    return;
  }
  const bool restorePreview = previewInstalled_;
  clearState();
  if (restorePreview && onRestorePreview) {
    onRestorePreview();
  }
}

void WallPushPullStroke::updateCachedBadge() {
  if (!armed_ || !moved_) {
    cachedBadgeText_.clear();
    return;
  }
  if (!plan_.valid || (plan_.deltaX == 0 && plan_.deltaY == 0)) {
    cachedBadgeText_ = "Wall Stretch: 0 (no change)";
    cachedBadgeAccent_ = 0xFFCCCCCCu;
    return;
  }
  std::string dirText;
  if (plan_.deltaX != 0) {
    dirText += std::format("{}{}", std::abs(plan_.deltaX),
                           plan_.deltaX < 0 ? 'W' : 'E');
  }
  if (plan_.deltaY != 0) {
    if (!dirText.empty()) {
      dirText += ' ';
    }
    dirText += std::format("{}{}", std::abs(plan_.deltaY),
                           plan_.deltaY < 0 ? 'N' : 'S');
  }
  const char *clampSuffix = plan_.clamped ? ", clamped" : "";
  cachedBadgeAccent_ = 0xFF55E6B0u;
  if (plan_.is2DCorner) {
    cachedBadgeText_ =
        std::format("Wall Stretch: {} (corner{})", dirText, clampSuffix);
  } else if (plan_.innerWidth > 0) {
    cachedBadgeText_ = std::format("Wall Stretch: {} ({}w bay{})", dirText,
                                   plan_.innerWidth, clampSuffix);
  } else {
    cachedBadgeText_ = std::format("Wall Stretch: {}{}", dirText, clampSuffix);
  }
}

std::optional<BrushCursorBadge>
WallPushPullStroke::getCursorBadge() const noexcept {
  if (!armed_ || !moved_ || cachedBadgeText_.empty()) {
    return std::nullopt;
  }
  return BrushCursorBadge{.text = cachedBadgeText_,
                          .accentColorArgb = cachedBadgeAccent_};
}

} // namespace MapEditor::Brushes
