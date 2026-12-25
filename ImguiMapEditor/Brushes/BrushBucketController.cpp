#include "BrushBucketController.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushSelectionState.h"
#include "Brushes/BuiltinBrushSet.h"
#include "Brushes/Core/IBrush.h"
#include "Services/BrushSettingsService.h"
#include "Services/Map/Fill/FillRegionUtils.h"
#include "Services/Map/Fill/FillStrategyRegistry.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Selection/SelectionService.h"
#include <format>
#include <utility>

namespace MapEditor::Brushes {

BrushBucketController::BrushBucketController()
    : fillRegistry_(
          std::make_unique<Services::Map::Fill::FillStrategyRegistry>()) {
  fillRegistry_->registerDefaultStrategies();
}

BrushBucketController::~BrushBucketController() = default;

uint32_t BrushBucketController::resolveEffectiveModifiers(
    uint32_t rawModifiers) noexcept {
  if ((rawModifiers & Modifiers::Ctrl) == 0) {
    bucketIgnoreCtrlUntilReleased_ = false;
  }
  if (bucketHoldActive_ || bucketIgnoreCtrlUntilReleased_) {
    return rawModifiers & ~Modifiers::Ctrl;
  }
  return rawModifiers;
}

void BrushBucketController::setCursorHint(
    const std::optional<Core::CanvasCursorSpec> &spec) {
  if (!spec.has_value()) {
    clearCursorHint();
    return;
  }
  if (bucketHintBadgeText_ != spec->badgeText) {
    bucketHintBadgeText_.assign(spec->badgeText);
  }
  bucketCursorSpec_ = *spec;
  bucketCursorSpec_->badgeText = bucketHintBadgeText_;
}

void BrushBucketController::clearCursorHint() noexcept {
  bucketCursorSpec_.reset();
  bucketHintBadgeText_.clear();
}

void BrushBucketController::resetHoldState() noexcept {
  bucketHoldActive_ = false;
  bucketIgnoreCtrlUntilReleased_ = false;
  clearCursorHint();
  cachedBadgeText_.clear();
}

void BrushBucketController::syncCursorBadge(
    const BrushSelectionState &selection) {
  if (!selection.isBucketMode()) {
    cachedBadgeText_.clear();
    return;
  }
  const IBrush *brush = selection.getActiveBucketBrush();
  const std::string &brushName = brush->getName();
  if (!canFillBrush(brush)) {
    cachedBadgeKind_ = Core::CanvasCursorKind::NotAllowed;
    cachedBadgeText_ = std::format(
        "Bucket unsupported for {}",
        brushName.empty() ? "this brush" : brushName);
    cachedBadgeAccent_ = 0xFFFF8866u;
    return;
  }
  cachedBadgeKind_ = Core::CanvasCursorKind::Bucket;
  cachedBadgeText_ =
      std::format("Bucket ({}): hover target | Esc: Cancel", brushName);
  cachedBadgeAccent_ = 0xFFFFC864u;
}

void BrushBucketController::onNonTownTempleBrushSelected(
    BrushSelectionState &selection) {
  if (bucketHoldActive_ &&
      selection.getBucketHoldReturnTool(
          BrushSelectionState::BucketAccessKey{}) ==
          Core::CanvasBaseTool::Select) {
    selection.setBucketHoldReturnTool(Core::CanvasBaseTool::Paint,
                                      BrushSelectionState::BucketAccessKey{});
    selection.setToolStateDirect(selection.getActiveTool(),
                                 BrushSelectionState::BucketAccessKey{},
                                 Core::CanvasBaseTool::Paint);
  }
  syncCursorBadge(selection);
}

std::string_view BrushBucketController::getBucketCursorBadge() const noexcept {
  if (cachedBadgeKind_ == Core::CanvasCursorKind::NotAllowed) {
    return cachedBadgeText_;
  }
  if (bucketCursorSpec_.has_value()) {
    return bucketCursorSpec_->badgeText;
  }
  return cachedBadgeText_;
}

bool BrushBucketController::canFillBrush(const IBrush *brush) const {
  return brush != nullptr && fillRegistry_->supportsBrush(*brush);
}

const IBrush *BrushBucketController::getEffectiveBrushForFill(
    const BrushSelectionState &selection, const BuiltinBrushSet &builtins,
    const BrushRegistry *registry) const {
  const auto *brush = selection.getSelectedBrush();
  if (!brush || brush == builtins.townTemple()) {
    return nullptr;
  }
  if (!builtins.owns(brush) && registry &&
      registry->getBrushId(brush) == InvalidBrushId) {
    return nullptr;
  }
  return brush;
}

bool BrushBucketController::toggleBucketMode(
    BrushSelectionState &selection, const BuiltinBrushSet &builtins,
    bool inStroke, const Domain::ChunkedMap *map, bool ignoreCtrlUntilReleased,
    const std::function<void()> &cancelWallPushPull) {
  if (inStroke || selection.getSelectedBrush() == builtins.townTemple()) {
    return false;
  }
  if (selection.getActiveTool() == Core::CanvasBaseTool::Bucket) {
    cancelBucketMode(selection);
    return false;
  }
  bucketHoldActive_ = false;
  if (!map || !selection.getSelectedBrush()) {
    return false;
  }
  if (cancelWallPushPull) {
    cancelWallPushPull();
  }
  selection.setToolStateDirect(Core::CanvasBaseTool::Bucket,
                               BrushSelectionState::BucketAccessKey{},
                               Core::CanvasBaseTool::Bucket);
  bucketIgnoreCtrlUntilReleased_ = ignoreCtrlUntilReleased;
  clearCursorHint();
  syncCursorBadge(selection);
  if (auto *ps = selection.getPreviewService()) {
    ps->clearPreview();
  }
  return true;
}

bool BrushBucketController::beginHold(
    BrushSelectionState &selection, const BuiltinBrushSet &builtins,
    bool inStroke, const Domain::ChunkedMap *map,
    const std::function<void()> &cancelWallPushPull) {
  if (bucketHoldActive_) {
    return true;
  }
  if (inStroke || selection.getSelectedBrush() == builtins.townTemple() ||
      !map || !selection.getSelectedBrush()) {
    return false;
  }
  if (selection.getActiveTool() == Core::CanvasBaseTool::Bucket) {
    return true;
  }
  const Core::CanvasBaseTool prevTool = selection.getActiveTool();
  if (cancelWallPushPull) {
    cancelWallPushPull();
  }
  bucketHoldActive_ = true;
  bucketIgnoreCtrlUntilReleased_ = true;
  selection.setBucketHoldReturnTool(prevTool,
                                    BrushSelectionState::BucketAccessKey{});
  selection.setToolStateDirect(Core::CanvasBaseTool::Bucket,
                               BrushSelectionState::BucketAccessKey{});
  clearCursorHint();
  syncCursorBadge(selection);
  if (auto *ps = selection.getPreviewService()) {
    ps->clearPreview();
  }
  return true;
}

void BrushBucketController::endHold(BrushSelectionState &selection) {
  if (!bucketHoldActive_) {
    return;
  }
  bucketHoldActive_ = false;
  bucketIgnoreCtrlUntilReleased_ = false;
  clearCursorHint();
  const auto returnTool =
      selection.getBucketHoldReturnTool(BrushSelectionState::BucketAccessKey{});
  selection.setBucketHoldReturnTool(Core::CanvasBaseTool::Paint,
                                    BrushSelectionState::BucketAccessKey{});
  if (selection.getActiveTool() != Core::CanvasBaseTool::Bucket) {
    syncCursorBadge(selection);
    return;
  }
  if (returnTool == Core::CanvasBaseTool::Select) {
    selection.switchToSelectTool();
    syncCursorBadge(selection);
    return;
  }
  if (selection.getSelectedBrush()) {
    selection.setToolStateDirect(Core::CanvasBaseTool::Paint,
                                 BrushSelectionState::BucketAccessKey{});
    syncCursorBadge(selection);
    selection.refreshPreviewProvider();
    return;
  }
  selection.setToolStateDirect(Core::CanvasBaseTool::Select,
                               BrushSelectionState::BucketAccessKey{});
  syncCursorBadge(selection);
  if (auto *ps = selection.getPreviewService()) {
    ps->clearPreview();
  }
}

void BrushBucketController::cancelBucketMode(BrushSelectionState &selection) {
  if (bucketHoldActive_) {
    endHold(selection);
    return;
  }
  bucketIgnoreCtrlUntilReleased_ = false;
  clearCursorHint();
  if (selection.getActiveTool() != Core::CanvasBaseTool::Bucket) {
    cachedBadgeText_.clear();
    return;
  }
  if (selection.getSelectedBrush()) {
    selection.setToolStateDirect(Core::CanvasBaseTool::Paint,
                                 BrushSelectionState::BucketAccessKey{},
                                 Core::CanvasBaseTool::Paint);
    syncCursorBadge(selection);
    selection.refreshPreviewProvider();
  } else {
    selection.setToolStateDirect(Core::CanvasBaseTool::Select,
                                 BrushSelectionState::BucketAccessKey{});
    syncCursorBadge(selection);
    if (auto *ps = selection.getPreviewService()) {
      ps->clearPreview();
    }
  }
}

bool BrushBucketController::confirmBucketAt(
    const ExecutionContext &exec, const BrushSelectionState &selection,
    const Domain::Position &pos, uint32_t modifiers, bool *outCapped,
    std::span<const Domain::Position> explicitMask, std::string *outCapWarning,
    uint16_t hoveredItemId) {
  if (outCapped) {
    *outCapped = false;
  }
  if (outCapWarning) {
    outCapWarning->clear();
  }
  const IBrush *brush = selection.getActiveBucketBrush();
  if (!exec.map || !exec.history || !brush || !canFillBrush(brush)) {
    return false;
  }

  const uint32_t effectiveMods = resolveEffectiveModifiers(modifiers);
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
  ctx.map = exec.map;
  ctx.registry = exec.registry;
  ctx.brushSettings = exec.settings;
  ctx.clientData = exec.clientData;
  ctx.autoborderEngine = exec.autoborderEngine;
  ctx.brush = brush;
  ctx.seed = (exec.previewService &&
              exec.previewService->getCurrentSeed().has_value())
                 ? *exec.previewService->getCurrentSeed()
                 : 1u;
  ctx.autoBorder = !exec.settings || exec.settings->getAutoBorder();
  ctx.eraseMode = effectiveEraseMode;
  ctx.ignoreRoomWalls = (effectiveMods & Modifiers::Shift) != 0;
  ctx.hoveredItemId = hoveredItemId;
  ctx.experimentalConfig =
      exec.settings ? &exec.settings->getExperimentalAutoborder() : nullptr;

  Services::Map::Fill::FillPlan plan =
      fillRegistry_->plan(ctx, pos, activeMask);
  if (!plan.valid) {
    return false;
  }
  const std::string capWarningText = plan.capWarning;
  const auto res =
      fillRegistry_->apply(*exec.map, *exec.history, ctx, std::move(plan));
  if (outCapped) {
    *outCapped = res.capped;
  }
  if (res.applied && res.capped && outCapWarning) {
    *outCapWarning = capWarningText.empty()
                         ? "Fill stopped at the safety limit."
                         : capWarningText;
  }
  if (res.applied && exec.onTilesMutated && *exec.onTilesMutated &&
      !res.changedPositions.empty()) {
    (*exec.onTilesMutated)(res.changedPositions);
  }
  return res.applied;
}

bool BrushBucketController::applyFillToSelection(
    const ExecutionContext &exec, const BrushSelectionState &selection,
    const BuiltinBrushSet &builtins,
    std::span<const Domain::Position> selectionPositions, bool *outCapped,
    std::string *outSummary) {
  if (outCapped) {
    *outCapped = false;
  }
  if (outSummary) {
    outSummary->clear();
  }
  if (!exec.map || !exec.history || selectionPositions.empty()) {
    return false;
  }
  const IBrush *brush =
      getEffectiveBrushForFill(selection, builtins, exec.registry);
  if (!brush || !canFillBrush(brush)) {
    return false;
  }

  const auto normalized =
      Services::Map::Fill::normalizeSelectionMask(selectionPositions);
  if (normalized.empty()) {
    return false;
  }

  Services::Map::Fill::FillContext ctx;
  ctx.map = exec.map;
  ctx.registry = exec.registry;
  ctx.brushSettings = exec.settings;
  ctx.clientData = exec.clientData;
  ctx.autoborderEngine = exec.autoborderEngine;
  ctx.brush = brush;
  ctx.seed = (exec.previewService &&
              exec.previewService->getCurrentSeed().has_value())
                 ? *exec.previewService->getCurrentSeed()
                 : 1u;
  ctx.autoBorder = !exec.settings || exec.settings->getAutoBorder();
  ctx.eraseMode = false;
  ctx.experimentalConfig =
      exec.settings ? &exec.settings->getExperimentalAutoborder() : nullptr;

  auto plan = fillRegistry_->plan(ctx, normalized.front(), normalized);
  if (!plan.valid) {
    return false;
  }
  const auto res =
      fillRegistry_->apply(*exec.map, *exec.history, ctx, std::move(plan));
  if (outCapped) {
    *outCapped = res.capped;
  }
  if (res.applied) {
    if (exec.onTilesMutated && *exec.onTilesMutated &&
        !res.changedPositions.empty()) {
      (*exec.onTilesMutated)(res.changedPositions);
    }
    if (outSummary) {
      *outSummary = std::format("Filled {} tiles with {}", res.affectedTiles,
                                brush->getName());
    }
  }
  return res.applied;
}

std::optional<Core::CanvasCursorSpec>
BrushBucketController::getActiveCursorSpec(
    const BrushSelectionState &selection) const noexcept {
  if (!selection.isBucketMode()) {
    return std::nullopt;
  }
  if (cachedBadgeKind_ == Core::CanvasCursorKind::NotAllowed) {
    return Core::CanvasCursorSpec{.kind = Core::CanvasCursorKind::NotAllowed,
                                  .badgeText = cachedBadgeText_,
                                  .badgeAccentArgb = cachedBadgeAccent_};
  }
  if (bucketCursorSpec_.has_value()) {
    return *bucketCursorSpec_;
  }
  return Core::CanvasCursorSpec{.kind = cachedBadgeKind_,
                                .badgeText = cachedBadgeText_,
                                .badgeAccentArgb = cachedBadgeAccent_};
}

} // namespace MapEditor::Brushes
