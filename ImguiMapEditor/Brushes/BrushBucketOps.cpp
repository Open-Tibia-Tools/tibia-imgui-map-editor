#include "BrushController.h"

#include "BrushRegistry.h"
#include "Services/BrushSettingsService.h"
#include "Services/Map/Fill/FillRegionUtils.h"
#include "Services/Map/Fill/FillStrategyRegistry.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Selection/SelectionService.h"
#include <format>

namespace MapEditor::Brushes {

void BrushController::setFillStrategyRegistry(
    const Services::Map::Fill::FillStrategyRegistry *registry) {
  fillRegistry_ = registry;
}

void BrushController::setSelectionService(
    const Services::Selection::SelectionService *selection) {
  selectionService_ = selection;
}

void BrushController::FillRegistryDeleter::operator()(
    Services::Map::Fill::FillStrategyRegistry *ptr) const noexcept {
  delete ptr;
}

const Services::Map::Fill::FillStrategyRegistry &
BrushController::ensureFillRegistry() const {
  if (fillRegistry_) {
    return *fillRegistry_;
  }
  if (!ownedFillRegistry_) {
    ownedFillRegistry_.reset(new Services::Map::Fill::FillStrategyRegistry());
    ownedFillRegistry_->registerDefaultStrategies();
  }
  return *ownedFillRegistry_;
}

uint32_t BrushController::resolveEffectiveBucketModifiers(
    uint32_t rawModifiers) noexcept {
  if ((rawModifiers & Modifiers::Ctrl) == 0) {
    bucketIgnoreCtrlUntilReleased_ = false;
  }
  if (bucketHoldActive_ || bucketIgnoreCtrlUntilReleased_) {
    return rawModifiers & ~Modifiers::Ctrl;
  }
  return rawModifiers;
}

void BrushController::setBucketCursorHint(
    const std::optional<Core::CanvasCursorSpec> &spec) {
  bucketCursorSpec_ = spec;
}

void BrushController::clearBucketCursorHint() noexcept {
  bucketCursorSpec_.reset();
}

bool BrushController::canFillBrush(const IBrush *brush) const {
  return brush != nullptr && ensureFillRegistry().supportsBrush(*brush);
}

bool BrushController::canUseBucketForCurrentBrush() const {
  return canFillBrush(currentBrush_);
}

bool BrushController::canRestoreLastBrush() const noexcept {
  return lastBrushSelection_.has_value() && lastBrushSelection_->isValid() &&
         (!registry_ ||
          registry_->getClearEpoch() == lastBrushRegistryClearEpoch_);
}

const IBrush *BrushController::getEffectiveBrushForFill() const {
  if (currentBrush_) {
    return currentBrush_;
  }
  if (!lastBrushSelection_.has_value() || !registry_) {
    return nullptr;
  }
  if (registry_->getClearEpoch() != lastBrushRegistryClearEpoch_) {
    return nullptr;
  }
  if (const auto *b = lastBrushSelection_->brush;
      b != nullptr && b != &townTempleBrush_ &&
      registry_->getBrushId(b) != InvalidBrushId) {
    return b;
  }
  if (!lastBrushSelection_->displayName.empty()) {
    if (const auto *b = registry_->getBrush(lastBrushSelection_->displayName);
        b != nullptr && b != &townTempleBrush_) {
      return b;
    }
  }
  return nullptr;
}

bool BrushController::setActiveTool(Core::CanvasBaseTool tool) {
  if (strokeActive_) {
    return false;
  }
  bucketHoldActive_ = false;
  bucketIgnoreCtrlUntilReleased_ = false;
  bucketCursorSpec_.reset();
  if (tool == Core::CanvasBaseTool::Select) {
    if (hasBrush() || activeTool_ != Core::CanvasBaseTool::Select) {
      clearBrush();
    }
    return true;
  }

  if (tool == Core::CanvasBaseTool::Paint) {
    if (!currentBrush_ && !restoreLastBrush()) {
      return false;
    }
    cancelWallPushPullStroke();
    activeTool_ = Core::CanvasBaseTool::Paint;
    lastPaintOrBucketTool_ = Core::CanvasBaseTool::Paint;
    refreshPreviewProvider();
    return true;
  }

  // Bucket mode (never enter Bucket while TownTemple pick is active).
  if (currentBrush_ == &townTempleBrush_) {
    return false;
  }
  if (!currentBrush_ &&
      !restoreLastBrushForTool(Core::CanvasBaseTool::Bucket)) {
    return false;
  }
  if (currentBrush_ == &townTempleBrush_) {
    return false;
  }
  cancelWallPushPullStroke();
  activeTool_ = Core::CanvasBaseTool::Bucket;
  lastPaintOrBucketTool_ = Core::CanvasBaseTool::Bucket;
  if (previewService_) {
    previewService_->clearPreview();
  }
  return true;
}

bool BrushController::toggleBucketMode(bool ignoreCtrlUntilReleased) {
  if (strokeActive_ || currentBrush_ == &townTempleBrush_) {
    return false;
  }
  if (activeTool_ == Core::CanvasBaseTool::Bucket) {
    cancelBucketMode();
    return false;
  }
  bucketHoldActive_ = false;
  if (!map_) {
    return false;
  }
  if (!currentBrush_ &&
      !restoreLastBrushForTool(Core::CanvasBaseTool::Bucket)) {
    return false;
  }
  if (currentBrush_ == &townTempleBrush_) {
    return false;
  }
  cancelWallPushPullStroke();
  activeTool_ = Core::CanvasBaseTool::Bucket;
  lastPaintOrBucketTool_ = Core::CanvasBaseTool::Bucket;
  bucketIgnoreCtrlUntilReleased_ = ignoreCtrlUntilReleased;
  bucketCursorSpec_.reset();
  if (previewService_) {
    previewService_->clearPreview();
  }
  return true;
}

bool BrushController::beginBucketHold() {
  if (bucketHoldActive_) {
    return true;
  }
  if (strokeActive_ || currentBrush_ == &townTempleBrush_ || !map_) {
    return false;
  }
  if (activeTool_ == Core::CanvasBaseTool::Bucket) {
    return true;
  }
  const Core::CanvasBaseTool prevTool = activeTool_;
  const Core::CanvasBaseTool prevLastTool = lastPaintOrBucketTool_;
  if (!currentBrush_ &&
      !restoreLastBrushForTool(Core::CanvasBaseTool::Bucket)) {
    return false;
  }
  lastPaintOrBucketTool_ = prevLastTool;
  if (currentBrush_ == &townTempleBrush_) {
    activeTool_ = prevTool;
    return false;
  }
  cancelWallPushPullStroke();
  bucketHoldActive_ = true;
  bucketIgnoreCtrlUntilReleased_ = true;
  bucketHoldReturnTool_ = prevTool;
  activeTool_ = Core::CanvasBaseTool::Bucket;
  bucketCursorSpec_.reset();
  if (previewService_) {
    previewService_->clearPreview();
  }
  return true;
}

void BrushController::endBucketHold() {
  if (!bucketHoldActive_) return;
  bucketHoldActive_ = false;
  bucketIgnoreCtrlUntilReleased_ = false;
  bucketCursorSpec_.reset();
  const auto returnTool = bucketHoldReturnTool_;
  bucketHoldReturnTool_ = Core::CanvasBaseTool::Paint;
  if (activeTool_ != Core::CanvasBaseTool::Bucket) return;
  if (returnTool == Core::CanvasBaseTool::Select) {
    clearBrush();
    return;
  }
  if (currentBrush_) {
    activeTool_ = Core::CanvasBaseTool::Paint;
    refreshPreviewProvider();
    return;
  }
  activeTool_ = Core::CanvasBaseTool::Select;
  if (previewService_) previewService_->clearPreview();
}

void BrushController::cancelBucketMode() {
  if (bucketHoldActive_) {
    endBucketHold();
    return;
  }
  bucketIgnoreCtrlUntilReleased_ = false;
  bucketCursorSpec_.reset();
  if (activeTool_ != Core::CanvasBaseTool::Bucket) return;
  if (currentBrush_) {
    activeTool_ = Core::CanvasBaseTool::Paint;
    lastPaintOrBucketTool_ = Core::CanvasBaseTool::Paint;
    refreshPreviewProvider();
  } else {
    activeTool_ = Core::CanvasBaseTool::Select;
    if (previewService_) previewService_->clearPreview();
  }
}

bool BrushController::confirmBucketAt(
    const Domain::Position &pos, uint32_t modifiers, bool *outCapped,
    std::span<const Domain::Position> explicitMask,
    std::string *outCapWarning, uint16_t hoveredItemId) {
  if (outCapped) *outCapped = false;
  if (outCapWarning) outCapWarning->clear();
  if (activeTool_ != Core::CanvasBaseTool::Bucket || !map_ ||
      !historyManager_ || !currentBrush_ || !canFillBrush(currentBrush_)) {
    return false;
  }

  const uint32_t effectiveMods = resolveEffectiveBucketModifiers(modifiers);
  const bool effectiveEraseMode = (effectiveMods & Modifiers::Ctrl) != 0;

  std::vector<Domain::Position> activeMask;
  if (!explicitMask.empty()) {
    activeMask = Services::Map::Fill::normalizeSelectionMask(explicitMask);
    if (!Services::Map::Fill::isCursorInsideSelectionMask(pos, activeMask)) {
      return false;
    }
  } else if (selectionService_ && !selectionService_->isEmpty()) {
    auto liveMask = Services::Map::Fill::normalizeSelectionMask(
        selectionService_->getPositions());
    if (Services::Map::Fill::isCursorInsideSelectionMask(pos, liveMask)) {
      activeMask = std::move(liveMask);
    }
  }

  Services::Map::Fill::FillContext ctx;
  ctx.map = map_;
  ctx.registry = registry_;
  ctx.brushSettings = brushSettingsService_;
  ctx.clientData = clientData_;
  ctx.autoborderEngine = &autoborderEngine_;
  ctx.brush = currentBrush_;
  ctx.seed = (previewService_ && previewService_->getCurrentSeed().has_value())
                 ? *previewService_->getCurrentSeed()
                 : 1u;
  ctx.autoBorder = !brushSettingsService_ || brushSettingsService_->getAutoBorder();
  ctx.eraseMode = effectiveEraseMode;
  ctx.ignoreRoomWalls = (effectiveMods & Modifiers::Shift) != 0;
  ctx.hoveredItemId = hoveredItemId;
  ctx.experimentalConfig = brushSettingsService_
                               ? &brushSettingsService_->getExperimentalAutoborder()
                               : nullptr;

  Services::Map::Fill::FillPlan plan =
      ensureFillRegistry().plan(ctx, pos, activeMask);
  if (!plan.valid) {
    return false;
  }
  const std::string capWarningText = plan.capWarning;
  const auto res =
      ensureFillRegistry().apply(*map_, *historyManager_, ctx, std::move(plan));
  if (outCapped) *outCapped = res.capped;
  if (res.applied && res.capped && outCapWarning) {
    *outCapWarning = capWarningText.empty()
                         ? "Fill stopped at the safety limit."
                         : capWarningText;
  }
  if (res.applied) {
    notifyTilesMutated(res.changedPositions);
  }
  // Persistent Bucket UX: stay in Bucket mode for consecutive pours.
  return res.applied;
}

bool BrushController::applyFillToSelection(
    std::span<const Domain::Position> selectionPositions, bool *outCapped,
    std::string *outSummary) {
  if (outCapped) *outCapped = false;
  if (outSummary) outSummary->clear();
  if (!map_ || !historyManager_ || selectionPositions.empty()) return false;
  const IBrush *brush = getEffectiveBrushForFill();
  if (!brush || !canFillBrush(brush)) return false;

  const auto normalized =
      Services::Map::Fill::normalizeSelectionMask(selectionPositions);
  if (normalized.empty()) return false;

  Services::Map::Fill::FillContext ctx;
  ctx.map = map_;
  ctx.registry = registry_;
  ctx.brushSettings = brushSettingsService_;
  ctx.clientData = clientData_;
  ctx.autoborderEngine = &autoborderEngine_;
  ctx.brush = brush;
  ctx.seed = (previewService_ && previewService_->getCurrentSeed().has_value())
                 ? *previewService_->getCurrentSeed()
                 : 1u;
  ctx.autoBorder = !brushSettingsService_ || brushSettingsService_->getAutoBorder();
  ctx.eraseMode = false;
  ctx.experimentalConfig = brushSettingsService_
                               ? &brushSettingsService_->getExperimentalAutoborder()
                               : nullptr;

  auto plan = ensureFillRegistry().plan(ctx, normalized.front(), normalized);
  if (!plan.valid) return false;
  const auto res =
      ensureFillRegistry().apply(*map_, *historyManager_, ctx, std::move(plan));
  if (outCapped) *outCapped = res.capped;
  if (res.applied) {
    notifyTilesMutated(res.changedPositions);
    if (outSummary) {
      *outSummary = std::format("Filled {} tiles with {}", res.affectedTiles,
                                brush->getName());
    }
  }
  return res.applied;
}

std::optional<Core::CanvasCursorSpec>
BrushController::getActiveCursorSpec() const {
  if (activeTool_ == Core::CanvasBaseTool::Bucket) {
    if (!currentBrush_ || !canFillBrush(currentBrush_)) {
      return Core::CanvasCursorSpec{
          .kind = Core::CanvasCursorKind::NotAllowed,
          .badgeText = std::format("Bucket unsupported for {}",
                                   currentBrushName_.empty()
                                       ? "this brush"
                                       : currentBrushName_),
          .badgeAccentArgb = 0xFFFF8866u};
    }
    if (bucketCursorSpec_.has_value()) {
      return *bucketCursorSpec_;
    }
    return Core::CanvasCursorSpec{
        .kind = Core::CanvasCursorKind::Bucket,
        .badgeText = std::format("Bucket ({}): hover target | Esc: Cancel",
                                 currentBrushName_),
        .badgeAccentArgb = 0xFFFFC864u};
  }

  if (isWallPushPullActive()) {
    if (const auto badge = getActiveCursorBadge()) {
      return Core::CanvasCursorSpec{.kind = Core::CanvasCursorKind::Move,
                                    .badgeText = badge->text,
                                    .badgeAccentArgb = badge->accentColorArgb};
    }
  }

  if (geometricDragActive_) {
    if (const auto badge = getActiveCursorBadge()) {
      return Core::CanvasCursorSpec{.kind = Core::CanvasCursorKind::Crosshair,
                                    .badgeText = badge->text,
                                    .badgeAccentArgb = badge->accentColorArgb};
    }
  }

  if (currentBrush_) {
    return Core::CanvasCursorSpec{.kind = Core::CanvasCursorKind::Crosshair};
  }
  return std::nullopt;
}

} // namespace MapEditor::Brushes
