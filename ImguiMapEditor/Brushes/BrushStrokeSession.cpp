#include "BrushStrokeSession.h"

#include "Brushes/BrushFloorBelowOps.h"
#include "Brushes/BrushSelectionState.h"
#include "Brushes/BuiltinBrushSet.h"
#include "Brushes/Types/BrushUtils.h"
#include "Brushes/Core/IBrushSettings.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/IClientDataProvider.h"
#include "Brushes/Core/IPreviewSession.h"
#include "Services/Autoborder/DualGridBorderPlanner.h"
#include <array>
#include <spdlog/spdlog.h>

namespace MapEditor::Brushes {

namespace {

std::vector<Domain::Position>
strokeLineFrom(const std::optional<Domain::Position> &prev,
               const Domain::Position &curr) {
  return prev ? computeBresenhamLine(*prev, curr)
              : std::vector<Domain::Position>{curr};
}

} // namespace

BrushStrokeSession::BrushStrokeSession(
    BuiltinBrushSet &builtins, BrushSelectionState &selection,
    std::function<void()> cancelBucketMode) noexcept
    : builtins_(builtins), selection_(selection),
      cancelBucketMode_(std::move(cancelBucketMode)),
      executor_(builtins_, selection_, paintedMask_, altReplaceState_,
                onTilesMutated_, strokeFlags_) {}

void BrushStrokeSession::bindContext(
    Domain::ChunkedMap *map, Domain::History::HistoryManager *historyManager,
    const Domain::IClientDataProvider *clientData, uint64_t sessionId) noexcept {
  map_ = map;
  historyManager_ = historyManager;
  clientData_ = clientData;
  sessionId_ = sessionId;
  executor_.bindContext(map, historyManager, clientData);
}

void BrushStrokeSession::notifyTilesMutated(
    const std::vector<Domain::Position> &positions) const {
  if (onTilesMutated_ && !positions.empty()) onTilesMutated_(positions);
}

void BrushStrokeSession::notifyTilesVisualRollback(
    const std::vector<Domain::Position> &positions) const {
  if (positions.empty()) return;
  if (onTilesVisualRollback_) {
    onTilesVisualRollback_(positions);
  } else {
    notifyTilesMutated(positions);
  }
}

void BrushStrokeSession::clearStrokeScratch() noexcept {
  altReplaceState_ = {};
  paintedMask_.clear();
  visitedStrokeCenters_.clear();
  freshFootprintScratch_.clear();
  lastStrokePos_.reset();
}

WallPushPullStroke::Context BrushStrokeSession::makeWallPushPullContext() {
  return {.map = map_,
          .history = historyManager_,
          .registry = selection_.getRegistry(),
          .settings = selection_.getBrushSettingsService(),
          .previewService = selection_.getPreviewService(),
          .onRestorePreview = [this]() { selection_.refreshPreviewProvider(); }};
}

void BrushStrokeSession::resetTransientModes() {
  organicBorder_.reset();
  footprintRasterizer_.reset();
  cancelWallPushPull();
}
void BrushStrokeSession::cancelWallPushPull() { wallPushPull_.cancel([this]() { selection_.refreshPreviewProvider(); }); }
void BrushStrokeSession::refreshActiveWallPushPullPreview() { wallPushPull_.refreshPreview(makeWallPushPullContext()); }
bool BrushStrokeSession::isSeedSteppingActive() const noexcept {
  return OrganicBorderStroke::isSeedSteppingActive(selection_.activeBrush(), selection_.getPreviewService(), selection_.getBrushSettingsService());
}
bool BrushStrokeSession::canStepPreviewSeedBack() const noexcept {
  return OrganicBorderStroke::canStepPreviewSeedBack(selection_.activeBrush(), selection_.getPreviewService(), selection_.getBrushSettingsService());
}
bool BrushStrokeSession::stepPreviewSeed(int delta) {
  return OrganicBorderStroke::stepPreviewSeed(selection_.activeBrush(), selection_.getPreviewService(), selection_.getBrushSettingsService(), delta);
}

BrushStrokeSession::StrokeDispatchMode
BrushStrokeSession::getDispatchMode() const noexcept {
  const IBrush *brush = selection_.activeBrush();
  if (!brush) return StrokeDispatchMode::PointLike;
  if (geometricDrag_.isGeometricActive()) return StrokeDispatchMode::GeometricDrag;
  if (brush->getType() == BrushType::Spawn && strokeFlags_.active &&
      (strokeFlags_.eraseMode ||
       ((strokeFlags_.modifiers & Modifiers::Shift) != 0))) {
    return StrokeDispatchMode::SpawnRect;
  }
  switch (brush->getTraits().actionFamily) {
  case BrushActionFamily::GroundLike: return StrokeDispatchMode::GroundLike;
  case BrushActionFamily::WallLike: return StrokeDispatchMode::WallLike;
  case BrushActionFamily::DoorLike: return StrokeDispatchMode::DoorLike;
  case BrushActionFamily::DoodadLike: return StrokeDispatchMode::DoodadLike;
  case BrushActionFamily::PointLike: return StrokeDispatchMode::PointLike;
  }
  return StrokeDispatchMode::PointLike;
}

std::vector<Domain::Position> BrushStrokeSession::getBrushPositionsForCenter(
    const Domain::Position &center) const {
  return computeBrushFootprint(
      selection_.activeBrush(), selection_.getBrushSettingsService(), center,
      geometricDrag_.isGeometricActive(),
      getDispatchMode() == StrokeDispatchMode::SpawnRect);
}

void BrushStrokeSession::collectFreshLineFootprint(
    std::span<const Domain::Position> linePositions,
    std::vector<Domain::Position> &outFresh, bool collapseToSingleTile) {
  footprintRasterizer_.collectFreshLineFootprint(
      selection_.activeBrush(), selection_.getBrushSettingsService(),
      linePositions, paintedMask_, outFresh,
      {.geometricDragActive = geometricDrag_.isGeometricActive(),
       .spawnRectActive = getDispatchMode() == StrokeDispatchMode::SpawnRect,
       .collapseToSingleTile = collapseToSingleTile});
}

bool BrushStrokeSession::finishSingleClick(const IBrush *brush, bool eraseMode,
                                           uint32_t modifiers) {
  const bool changed = !paintedMask_.empty();
  if (changed) {
    historyManager_->endOperation(map_, nullptr);
    if (!eraseMode) {
      OrganicBorderStroke::maybeRerollFeatheringSeed(
          brush, selection_.getPreviewService(),
          selection_.getBrushSettingsService(), false, modifiers);
    }
  } else {
    historyManager_->cancelOperation();
  }
  if (auto *ps = selection_.getPreviewService()) {
    ps->setLatchedAltReplace(std::nullopt);
  }
  clearStrokeScratch();
  selection_.finishTownTempleIfCompleted();
  return changed;
}

void BrushStrokeSession::latchAltGroundReplaceIfNeeded(
    const Domain::Position &anchor, uint32_t modifiers) {
  if (!map_ || (modifiers & Modifiers::Alt) == 0 || altReplaceState_.active ||
      !Types::isGroundOrRawGroundBrush(selection_.activeBrush(), clientData_)) {
    return;
  }
  altReplaceState_ = Types::captureAltGroundReplaceState(
      selection_.getRegistry(), map_->getTile(anchor));
  if (auto *ps = selection_.getPreviewService()) {
    ps->setLatchedAltReplace(altReplaceState_);
  }
}

void BrushStrokeSession::paintExpandedCenter(const Domain::Position &center,
                                             uint32_t modifiers) {
  IBrush *brush = selection_.activeBrush();
  auto *settings = selection_.getBrushSettingsService();
  if (map_ && historyManager_ &&
      shouldDrawOnFloorBelow(brush, settings, modifiers, false)) {
    (void)executor_.applyFloorBelowBatch(getBrushPositionsForCenter(center),
                                         modifiers);
    return;
  }
  if (map_ && OrganicBorderStroke::isBorderArtActive(
                  brush, settings, modifiers,
                  {.eraseMode = false,
                   .geometricDragActive = geometricDrag_.isGeometricActive()})) {
    organicBorder_.paintBorderArtClick(
        center, modifiers, settings, selection_.getPreviewService(),
        [this](const Domain::Position &c, uint32_t mods) {
          return executor_.paintRecordedPositions(getBrushPositionsForCenter(c),
                                                  mods, false, c);
        });
    return;
  }
  latchAltGroundReplaceIfNeeded(center, modifiers);
  executor_.paintRecordedPositions(getBrushPositionsForCenter(center),
                                   modifiers, false, center);
}

bool BrushStrokeSession::applyBrush(const Domain::Position &pos,
                                    uint32_t modifiers) {
  IBrush *brush = selection_.activeBrush();
  if (!map_ || !historyManager_ || !brush) return false;
  if (strokeFlags_.active) {
    continueStroke(pos);
    return true;
  }

  strokeFlags_.modifiers = modifiers;
  historyManager_->beginOperation("Brush: " + brush->getName(),
                                  Domain::History::ActionType::Draw, nullptr);
  clearStrokeScratch();

  switch (getDispatchMode()) {
  case StrokeDispatchMode::GroundLike:
  case StrokeDispatchMode::GeometricDrag:
    paintExpandedCenter(pos, modifiers);
    break;
  case StrokeDispatchMode::WallLike:
    if (brush->getType() == BrushType::Wall &&
        (modifiers & Modifiers::Alt) != 0 &&
        (modifiers & (Modifiers::Shift | Modifiers::Ctrl)) == 0) {
      executor_.paintRecordedPosition(pos, modifiers, true);
    } else {
      paintExpandedCenter(pos, modifiers);
    }
    break;
  case StrokeDispatchMode::DoorLike:
  case StrokeDispatchMode::PointLike:
  case StrokeDispatchMode::SpawnRect:
    executor_.paintRecordedPosition(pos, modifiers);
    break;
  case StrokeDispatchMode::DoodadLike:
    executor_.paintDoodadRecordedPosition(pos, modifiers);
    break;
  }
  return finishSingleClick(brush, false, modifiers);
}

bool BrushStrokeSession::eraseBrush(const Domain::Position &pos,
                                    uint32_t modifiers) {
  IBrush *brush = selection_.activeBrush();
  if (!map_ || !historyManager_ || !brush) return false;
  const auto mode = getDispatchMode();
  auto *settings = selection_.getBrushSettingsService();
  const bool isMultiTile =
      settings && (mode == StrokeDispatchMode::GroundLike || mode == StrokeDispatchMode::WallLike) &&
      getBrushPositionsForCenter(pos).size() > 1;
  const bool borderArtErase =
      settings && settings->getExperimentalAutoborder().enable_border_art &&
      Services::Autoborder::supportsDualGridBrush(brush);
  const bool allowVoidUndraw =
      brush->getTraits().allowsVoidUndraw || mode == StrokeDispatchMode::DoodadLike || borderArtErase;
  if (!isMultiTile && !allowVoidUndraw && !map_->getTile(pos)) return false;

  historyManager_->beginOperation("Erase: " + brush->getName(), Domain::History::ActionType::Delete, nullptr);
  strokeFlags_.modifiers = modifiers;
  clearStrokeScratch();

  switch (mode) {
  case StrokeDispatchMode::GroundLike:
  case StrokeDispatchMode::WallLike:
  case StrokeDispatchMode::GeometricDrag: executor_.eraseRecordedPositions(getBrushPositionsForCenter(pos)); break;
  case StrokeDispatchMode::DoorLike:
  case StrokeDispatchMode::PointLike:
  case StrokeDispatchMode::SpawnRect: executor_.eraseRecordedPosition(pos); break;
  case StrokeDispatchMode::DoodadLike: executor_.eraseDoodadRecordedPosition(pos, modifiers); break;
  }
  return finishSingleClick(brush, true, modifiers);
}

void BrushStrokeSession::beginStroke(uint32_t modifiers, bool eraseMode) {
  IBrush *brush = selection_.activeBrush();
  if (!historyManager_ || !brush) return;
  if (cancelBucketMode_) cancelBucketMode_();
  organicBorder_.reset();
  wallHollow_.reset();
  clearStrokeScratch();

  historyManager_->beginOperation(
      (eraseMode ? "Erase: " : "Brush: ") + brush->getName(),
      eraseMode ? Domain::History::ActionType::Delete
                : Domain::History::ActionType::Draw,
      nullptr);

  auto *settings = selection_.getBrushSettingsService();
  const bool enableGeometric =
      ((modifiers & Modifiers::Shift) != 0) && supportsGeometricDrag(brush) &&
      !OrganicBorderStroke::isBorderArtActive(
          brush, settings, modifiers,
          {.eraseMode = eraseMode,
           .geometricDragActive = false,
           .ignoreGeometricDrag = true}) &&
      !shouldDrawOnFloorBelow(brush, settings, modifiers, eraseMode);
  strokeFlags_ = {.active = true,
                  .eraseMode = eraseMode,
                  .geometricDragActive = enableGeometric,
                  .modifiers = modifiers};
  geometricDrag_.begin(enableGeometric);
  wallPushPull_.beginCandidate(brush, modifiers, eraseMode, enableGeometric,
                               map_, selection_.getRegistry());
  if (auto *ps = selection_.getPreviewService()) {
    const bool isSpawnRect =
        (brush->getType() == BrushType::Spawn) &&
        (eraseMode || ((modifiers & Modifiers::Shift) != 0));
    if (!enableGeometric && !wallPushPull_.isActive() && !isSpawnRect) {
      ps->beginActiveStroke(brush->getType(), eraseMode, map_, historyManager_,
                            clientData_);
    } else {
      ps->endActiveStroke();
    }
  }
  spdlog::debug("[BrushStrokeSession] Started {} stroke",
                eraseMode ? "erase" : "draw");
}

void BrushStrokeSession::updateStrokeModifiers(uint32_t modifiers) {
  if (strokeFlags_.active &&
      getDispatchMode() == StrokeDispatchMode::DoodadLike) {
    strokeFlags_.modifiers = modifiers;
  }
}

void BrushStrokeSession::continueStroke(const Domain::Position &pos) {
  if (!strokeFlags_.active || !historyManager_ || !selection_.activeBrush()) {
    return;
  }
  if (wallPushPull_.isActive()) {
    if (wallPushPull_.continueAt(makeWallPushPullContext(), pos)) {
      lastStrokePos_ = pos;
    }
    return;
  }
  switch (getDispatchMode()) {
  case StrokeDispatchMode::GroundLike: continueGroundLikeStroke(pos); break;
  case StrokeDispatchMode::WallLike: continueWallLikeStroke(pos); break;
  case StrokeDispatchMode::DoorLike:
  case StrokeDispatchMode::PointLike: continueDoorOrPointStroke(pos); break;
  case StrokeDispatchMode::DoodadLike: continueDoodadLikeStroke(pos); break;
  case StrokeDispatchMode::SpawnRect:
    geometricDrag_.continueSpawnRect(
        pos, strokeFlags_.modifiers, strokeFlags_.eraseMode, lastStrokePos_,
        selection_.getBrushSettingsService(), selection_.getPreviewService(),
        [this](const auto &p) { executor_.paintRecordedPosition(p, strokeFlags_.modifiers, false); },
        [this](const auto &p) { executor_.eraseRecordedPosition(p); });
    lastStrokePos_ = pos;
    break;
  case StrokeDispatchMode::GeometricDrag:
    geometricDrag_.continueGeometric(
        selection_.activeBrush(), pos, strokeFlags_.eraseMode,
        selection_.getBrushSettingsService(), selection_.getPreviewService(),
        [this](const auto &anchor) {
          if (!strokeFlags_.eraseMode) latchAltGroundReplaceIfNeeded(anchor, strokeFlags_.modifiers);
        });
    lastStrokePos_ = pos;
    break;
  }
}

bool BrushStrokeSession::tryContinueOrganicStroke(
    const Domain::Position &pos, std::vector<Domain::Position> &outLine) {
  IBrush *brush = selection_.activeBrush();
  auto *settings = selection_.getBrushSettingsService();
  auto *ps = selection_.getPreviewService();
  if (map_ && OrganicBorderStroke::isBorderArtActive(
                  brush, settings, strokeFlags_.modifiers,
                  {.eraseMode = strokeFlags_.eraseMode,
                   .geometricDragActive = geometricDrag_.isGeometricActive()})) {
    organicBorder_.continueBorderArtStroke(
        pos, strokeFlags_.modifiers, settings, ps,
        [this](const auto &c, uint32_t mods) {
          return executor_.paintRecordedPositions(getBrushPositionsForCenter(c), mods, false, c);
        });
    lastStrokePos_ = pos;
    return true;
  }
  if (organicBorder_.hasCommittedStamp()) organicBorder_.reset();
  outLine = strokeLineFrom(lastStrokePos_, pos);
  if (!OrganicBorderStroke::isSmartAutoFeatherActive(
          map_, brush, settings, strokeFlags_.modifiers, strokeFlags_.eraseMode,
          geometricDrag_.isGeometricActive())) {
    return false;
  }
  OrganicBorderStroke::FeatherContext ctx{
      .map = map_, .history = historyManager_,
      .registry = selection_.getRegistry(), .settings = settings,
      .previewService = ps, .autoborderEngine = &executor_.getAutoborderEngine(),
      .autoborderScratch = &executor_.getAutoborderScratch(),
      .rasterizer = &footprintRasterizer_, .paintedMask = &paintedMask_,
      .activeBrush = brush, .strokeModifiers = strokeFlags_.modifiers,
      .baseDrawContext = executor_.createDrawContext(strokeFlags_.modifiers, false),
      .altReplaceState = &altReplaceState_,
      .markPainted = [this, ps](const auto &p) {
        (void)paintedMask_.set(p);
        if (ps) ps->markActiveStrokePaintedPosition(p);
      },
      .populateStrokeScope = [this](auto &i) { executor_.populateStrokeScope(i); },
      .onTilesMutated = [this, ps](const auto &tiles) {
        if (ps) ps->notifyActiveStrokeTilesMutated(tiles);
        notifyTilesMutated(tiles);
      }};
  organicBorder_.continueSmartAutoFeatherStroke(ctx, outLine, pos);
  lastStrokePos_ = pos;
  return true;
}

void BrushStrokeSession::continueGroundLikeStroke(const Domain::Position &pos) {
  std::vector<Domain::Position> linePositions;
  if (tryContinueOrganicStroke(pos, linePositions)) return;
  if (!strokeFlags_.eraseMode) latchAltGroundReplaceIfNeeded(pos, strokeFlags_.modifiers);

  collectFreshLineFootprint(linePositions, freshFootprintScratch_);
  IBrush *brush = selection_.activeBrush();
  auto *settings = selection_.getBrushSettingsService();
  if (!freshFootprintScratch_.empty()) {
    if (strokeFlags_.eraseMode) {
      executor_.eraseRecordedPositions(freshFootprintScratch_, true);
    } else if (map_ && historyManager_ &&
               shouldDrawOnFloorBelow(brush, settings, strokeFlags_.modifiers, false)) {
      (void)executor_.applyFloorBelowBatch(freshFootprintScratch_, strokeFlags_.modifiers);
    } else if (settings && settings->getProtectWalls() &&
               linePositions.size() > 1 &&
               brush->getTraits().supportsStructureProtection) {
      std::vector<Domain::Position> singleFresh;
      for (const auto &linePos : linePositions) {
        const std::array single{linePos};
        collectFreshLineFootprint(single, singleFresh);
        if (!singleFresh.empty()) {
          executor_.paintRecordedPositions(singleFresh, strokeFlags_.modifiers,
                                           false, linePos, true);
        }
      }
    } else {
      executor_.paintRecordedPositions(freshFootprintScratch_,
                                       strokeFlags_.modifiers, false, pos, true);
    }
  }
  lastStrokePos_ = pos;
}

void BrushStrokeSession::continueWallLikeStroke(const Domain::Position &pos) {
  std::vector<Domain::Position> linePositions;
  if (tryContinueOrganicStroke(pos, linePositions)) return;

  IBrush *brush = selection_.activeBrush();
  auto *settings = selection_.getBrushSettingsService();
  auto *ps = selection_.getPreviewService();
  const bool altPressed = (strokeFlags_.modifiers & Modifiers::Alt) != 0;

  if (!strokeFlags_.eraseMode && !altPressed && brush &&
      brush->getType() == BrushType::Wall && settings &&
      settings->getCachedOffsets(false).size() > 1u) {
    std::vector<Domain::Position> placedBoundary;
    WallHollowUnionStroke::Context hollowCtx{
        .map = map_, .history = historyManager_, .settings = settings,
        .previewService = ps, .activeBrush = brush,
        .strokeModifiers = strokeFlags_.modifiers,
        .drawContext = executor_.createDrawContext(strokeFlags_.modifiers, false),
        .onTilesMutated = [this, ps, &placedBoundary](const auto &tiles) {
          if (ps) {
            ps->setActiveStrokePaintedPositions(placedBoundary);
            ps->notifyActiveStrokeTilesMutated(tiles);
          }
          notifyTilesMutated(tiles);
        },
        .onTilesReverted = [this, ps, &placedBoundary](const auto &reverted) {
          if (ps) {
            ps->setActiveStrokePaintedPositions(placedBoundary);
            ps->clearActiveStrokeTouchedPositions(reverted);
          }
          notifyTilesMutated(reverted);
        }};
    if (wallHollow_.continueStroke(hollowCtx, linePositions, placedBoundary)) {
      if (!placedBoundary.empty()) {
        paintedMask_.clear();
        for (const auto &p : placedBoundary) (void)paintedMask_.set(p);
      }
      lastStrokePos_ = pos;
      return;
    }
  }
  if (!map_ || !historyManager_ || !brush) {
    lastStrokePos_ = pos;
    return;
  }

  const bool collapseWallFootprint =
      !strokeFlags_.eraseMode && altPressed &&
      brush->getType() == BrushType::WallDecoration;
  collectFreshLineFootprint(linePositions, freshFootprintScratch_,
                            collapseWallFootprint);
  if (freshFootprintScratch_.empty()) {
    lastStrokePos_ = pos;
    return;
  }

  const bool supportsProtection =
      !strokeFlags_.eraseMode && brush->getTraits().supportsStructureProtection;
  const bool protectWalls =
      supportsProtection && settings && settings->getProtectWalls();
  const bool protectMountains =
      supportsProtection && settings && settings->getProtectMountains();
  const uint32_t previewSeed =
      (ps && ps->getCurrentSeed().has_value()) ? *ps->getCurrentSeed() : 0u;
  if (protectWalls && linePositions.size() > 1) {
    std::vector<Domain::Position> singleFresh;
    for (const auto &linePos : linePositions) {
      const std::array single{linePos};
      collectFreshLineFootprint(single, singleFresh, collapseWallFootprint);
      if (!singleFresh.empty()) {
        executor_.applyWallLikeBatch(singleFresh, linePos, protectWalls,
                                     protectMountains, previewSeed);
      }
    }
  } else {
    std::vector<Domain::Position> batch(freshFootprintScratch_.begin(),
                                        freshFootprintScratch_.end());
    executor_.applyWallLikeBatch(std::move(batch), pos, protectWalls,
                                 protectMountains, previewSeed);
  }
  lastStrokePos_ = pos;
}

void BrushStrokeSession::continueDoorOrPointStroke(const Domain::Position &pos) {
  IBrush *brush = selection_.activeBrush();
  if (!strokeFlags_.eraseMode && (!brush->isDraggable() || !brush->canSmear()) &&
      lastStrokePos_.has_value()) {
    return;
  }
  for (const auto &linePos : strokeLineFrom(lastStrokePos_, pos)) {
    if (strokeFlags_.eraseMode) executor_.eraseRecordedPosition(linePos);
    else executor_.paintRecordedPosition(linePos, strokeFlags_.modifiers);
  }
  lastStrokePos_ = pos;
}

void BrushStrokeSession::continueDoodadLikeStroke(const Domain::Position &pos) {
  if (!selection_.activeBrush()->isDraggable() && !strokeFlags_.eraseMode &&
      lastStrokePos_.has_value()) {
    return;
  }
  for (const auto &linePos : strokeLineFrom(lastStrokePos_, pos)) {
    if (lastStrokePos_ && linePos == *lastStrokePos_) continue;
    if (!visitedStrokeCenters_.set(linePos)) continue;
    if (strokeFlags_.eraseMode) {
      executor_.eraseDoodadRecordedPosition(linePos, strokeFlags_.modifiers);
    } else {
      executor_.paintDoodadRecordedPosition(linePos, strokeFlags_.modifiers);
    }
  }
  lastStrokePos_ = pos;
}

void BrushStrokeSession::resetStrokeState() {
  if (auto *ps = selection_.getPreviewService()) {
    ps->setLatchedAltReplace(std::nullopt);
    ps->endActiveStroke();
  }
  geometricDrag_.reset(selection_.getPreviewService());
  organicBorder_.reset();
  wallHollow_.reset();
  cancelWallPushPull();
  strokeFlags_ = {};
  clearStrokeScratch();
}

void BrushStrokeSession::cancelStroke() {
  if (strokeFlags_.active && historyManager_) {
    std::vector<Domain::Position> restored;
    const Domain::ItemDefinitionStore *store =
        clientData_ ? &clientData_->getItemDefinitionStore() : nullptr;
    historyManager_->rollbackOperation(map_, store, &restored);
    notifyTilesVisualRollback(restored);
  }
  resetStrokeState();
}

bool BrushStrokeSession::endStroke(std::optional<bool> releaseEraseMode) {
  if (!strokeFlags_.active || !historyManager_) {
    resetStrokeState();
    return false;
  }

  if (wallPushPull_.isActive()) {
    const auto res = wallPushPull_.finish(makeWallPushPullContext());
    if (res.fallbackToAltClick) {
      executor_.paintRecordedPosition(res.origin, strokeFlags_.modifiers, true);
    } else if (res.applied) {
      for (const auto &p : res.changedPositions) (void)paintedMask_.set(p);
      notifyTilesMutated(res.changedPositions);
    }
  } else if (geometricDrag_.isGeometricActive()) {
    (void)geometricDrag_.finishGeometric(
        selection_.activeBrush(), strokeFlags_.eraseMode,
        selection_.getBrushSettingsService(), selection_.getPreviewService(),
        [this](const auto &anchor) {
          if (!strokeFlags_.eraseMode) latchAltGroundReplaceIfNeeded(anchor, strokeFlags_.modifiers);
        },
        [this](std::span<const Domain::Position> tiles, const auto &endPos) {
          return strokeFlags_.eraseMode
                     ? executor_.eraseRecordedPositions(tiles)
                     : executor_.paintRecordedPositions(tiles, strokeFlags_.modifiers, false, endPos);
        });
  } else if (IBrush *brush = selection_.activeBrush();
             brush && brush->getType() == BrushType::Spawn &&
             !strokeFlags_.eraseMode &&
             ((strokeFlags_.modifiers & Modifiers::Shift) != 0)) {
    if (!releaseEraseMode.value_or(strokeFlags_.eraseMode)) {
      (void)geometricDrag_.finishSpawnRect(
          strokeFlags_.modifiers, map_, historyManager_,
          static_cast<SpawnBrush *>(brush),
          selection_.getBrushSettingsService(), selection_.getPreviewService(),
          executor_.createDrawContext(strokeFlags_.modifiers, false),
          [this](const auto &center) {
            (void)paintedMask_.set(center);
            notifyTilesMutated({center});
          },
          !paintedMask_.empty());
    }
  }

  const bool committed = !paintedMask_.empty();
  bool historyPushed = false;
  if (committed) {
    const uint64_t revBefore = historyManager_->currentRevisionId();
    historyManager_->endOperation(map_, nullptr);
    historyPushed = (historyManager_->currentRevisionId() != revBefore);
    OrganicBorderStroke::maybeRerollFeatheringSeed(
        selection_.activeBrush(), selection_.getPreviewService(),
        selection_.getBrushSettingsService(), strokeFlags_.eraseMode,
        strokeFlags_.modifiers);
  } else {
    historyManager_->cancelOperation();
  }
  resetStrokeState();
  if (historyPushed && onStrokeCommitted_) {
    onStrokeCommitted_();
  }
  return committed;
}

std::optional<BrushCursorBadge>
BrushStrokeSession::getActiveCursorBadge() const {
  if (auto wallBadge = wallPushPull_.getCursorBadge()) return wallBadge;
  return geometricDrag_.getCursorBadge();
}

} // namespace MapEditor::Brushes
