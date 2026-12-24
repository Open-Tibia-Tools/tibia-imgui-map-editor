#include "BrushController.h"
#include "BrushFloorBelowOps.h"
#include "BrushRegistry.h"
#include "Core/Config.h"
#include "Domain/ItemType.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/PlannedMutation.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Preview/SpawnPreviewProvider.h"
#include "Types/BrushUtils.h"
#include "Types/CarpetBrush.h"
#include "Types/GroundBrush.h"
#include "Types/RawBrush.h"
#include <algorithm>
#include <random>
#include <spdlog/spdlog.h>

namespace MapEditor::Brushes {

namespace {

bool isAltGroundReplaceBrush(const IBrush *brush,
                             const Services::ClientDataService *clientData) {
  if (!brush) {
    return false;
  }
  if (brush->getType() == BrushType::Ground) {
    return true;
  }
  if (brush->getType() == BrushType::Raw) {
    const auto *rawBrush = dynamic_cast<const RawBrush *>(brush);
    if (!rawBrush) {
      return false;
    }
    const Domain::ItemType *type = rawBrush->getCachedType();
    if (!type && clientData) {
      type = clientData->getItemTypeByServerId(rawBrush->getItemId());
    }
    return type && type->isGround();
  }
  return false;
}

} // namespace

bool BrushController::isSingleTileHistoryBrush(const IBrush *brush) noexcept {
  if (!brush) {
    return false;
  }
  switch (brush->getType()) {
  case BrushType::Raw:
  case BrushType::Flag:
  case BrushType::Zone:
  case BrushType::House:
  case BrushType::Waypoint:
  case BrushType::Creature:
  case BrushType::Spawn:
  case BrushType::WallDecoration:
    return true;
  default:
    return false;
  }
}

void BrushController::populateStrokeScope(
    Services::Autoborder::PlacementIntent &intent) const {
  if (!intent.brush ||
      intent.mode != Services::Autoborder::PlacementMode::Draw) {
    return;
  }
  const BrushType type = intent.brush->getType();
  const bool needsCarpetScope =
      type == BrushType::Carpet &&
      CarpetBrush::isEffectiveStackMode(intent.context);
  const bool needsBorderScope =
      type == BrushType::Border &&
      (!intent.context.brushSettings ||
       intent.context.brushSettings->getAutoBorder());
  if (!needsCarpetScope && !needsBorderScope) {
    return;
  }
  intent.stackScope = getPaintedStrokePositions();
  intent.stackScope.insert(intent.stackScope.end(), intent.positions.begin(),
                           intent.positions.end());
  std::sort(intent.stackScope.begin(), intent.stackScope.end());
  intent.stackScope.erase(
      std::unique(intent.stackScope.begin(), intent.stackScope.end()),
      intent.stackScope.end());
}

void BrushController::paintExpandedCenter(const Domain::Position &center,
                                          uint32_t modifiers) {
  if (map_ && historyManager_ &&
      shouldDrawOnFloorBelow(currentBrush_, brushSettingsService_, modifiers,
                             false)) {
    if (const auto *gb = dynamic_cast<const GroundBrush *>(currentBrush_)) {
      const auto expanded = getBrushPositionsForCenter(center);
      const auto ctx = createDrawContext(modifiers, false);
      const uint32_t seedNonce =
          (previewService_ && previewService_->getCurrentSeed().has_value())
              ? *previewService_->getCurrentSeed()
              : 0u;
      std::vector<Domain::Position> mutated;
      if (applyGroundFloorBelow(
              *map_, *historyManager_, registry_, *gb, expanded, ctx,
              brushSettingsService_->getFloorBelowOffsetX(),
              brushSettingsService_->getFloorBelowOffsetY(),
              brushSettingsService_->getAutoBorder(), mutated, seedNonce)) {
        for (const auto &p : expanded) {
          paintedPositions_.insert(std::make_tuple(p.x, p.y, p.z));
        }
        notifyTilesMutated(mutated);
      }
      return;
    }
  }
  if (map_ && isBorderArtActive(modifiers, false)) {
    paintBorderArtClick(center, modifiers);
    return;
  }
  if (map_ && isAltGroundReplaceBrush(currentBrush_, clientData_) &&
      (modifiers & Modifiers::Alt) != 0 && !altReplaceState_.active) {
    altReplaceState_ =
        Types::captureAltGroundReplaceState(registry_, map_->getTile(center));
    if (previewService_) {
      previewService_->setLatchedAltReplace(altReplaceState_);
    }
  }
  const auto expanded = getBrushPositionsForCenter(center);
  paintRecordedPositions(expanded, modifiers, false, center);
}

void BrushController::continueGroundLikeStroke(const Domain::Position &pos) {
  if (map_ && isBorderArtActive(strokeModifiers_, strokeEraseMode_)) {
    continueBorderArtStroke(pos);
    return;
  }
  if (borderArtStroke_) {
    resetBorderArtStrokeState();
  }
  if (isSmartAutoFeatherActive(strokeModifiers_, strokeEraseMode_)) {
    continueSmartAutoFeatherStroke(pos);
    return;
  }
  if (!strokeEraseMode_ && map_ &&
      isAltGroundReplaceBrush(currentBrush_, clientData_) &&
      (strokeModifiers_ & Modifiers::Alt) != 0 && !altReplaceState_.active) {
    altReplaceState_ =
        Types::captureAltGroundReplaceState(registry_, map_->getTile(pos));
    if (previewService_) {
      previewService_->setLatchedAltReplace(altReplaceState_);
    }
  }

  auto linePositions = !lastStrokePos_.has_value()
                           ? std::vector<Domain::Position>{pos}
                           : getLinePositions(lastStrokePos_.value(), pos);

  std::vector<Domain::Position> uniquePositions;
  std::unordered_set<std::tuple<int32_t, int32_t, int16_t>, PositionHash>
      localSeen;
  for (const auto &linePos : linePositions) {
    for (const auto &p : getBrushPositionsForCenter(linePos)) {
      const auto key = std::make_tuple(p.x, p.y, p.z);
      if (!paintedPositions_.contains(key) && localSeen.insert(key).second) {
        uniquePositions.push_back(p);
      }
    }
  }

  if (!uniquePositions.empty()) {
    if (strokeEraseMode_) {
      eraseRecordedPositions(uniquePositions);
    } else if (map_ && historyManager_ &&
               shouldDrawOnFloorBelow(currentBrush_, brushSettingsService_,
                                      strokeModifiers_, false)) {
      if (const auto *gb = dynamic_cast<const GroundBrush *>(currentBrush_)) {
        const auto ctx = createDrawContext(strokeModifiers_, false);
        const uint32_t seedNonce =
            (previewService_ && previewService_->getCurrentSeed().has_value())
                ? *previewService_->getCurrentSeed()
                : 0u;
        std::vector<Domain::Position> mutated;
        if (applyGroundFloorBelow(
                *map_, *historyManager_, registry_, *gb, uniquePositions, ctx,
                brushSettingsService_->getFloorBelowOffsetX(),
                brushSettingsService_->getFloorBelowOffsetY(),
                brushSettingsService_->getAutoBorder(), mutated, seedNonce)) {
          for (const auto &p : uniquePositions) {
            paintedPositions_.insert(std::make_tuple(p.x, p.y, p.z));
          }
          notifyTilesMutated(mutated);
        }
      }
    } else if (!strokeEraseMode_ && brushSettingsService_ &&
               brushSettingsService_->getProtectWalls() &&
               linePositions.size() > 1 && currentBrush_ &&
               (currentBrush_->getType() == BrushType::Ground ||
                currentBrush_->getType() == BrushType::Carpet)) {
      for (const auto &linePos : linePositions) {
        std::vector<Domain::Position> fresh;
        for (const auto &p : getBrushPositionsForCenter(linePos)) {
          if (!paintedPositions_.contains(std::make_tuple(p.x, p.y, p.z))) {
            fresh.push_back(p);
          }
        }
        if (!fresh.empty()) {
          paintRecordedPositions(fresh, strokeModifiers_, false, linePos);
        }
      }
    } else {
      paintRecordedPositions(uniquePositions, strokeModifiers_, false, pos);
    }
  }

  lastStrokePos_ = pos;
}

void BrushController::applyWallLikeBatch(std::vector<Domain::Position> batch,
                                         const Domain::Position &anchor,
                                         bool protectWalls,
                                         bool protectMountains,
                                         uint32_t previewSeed) {
  if (batch.empty() || !map_ || !historyManager_ || !currentBrush_) {
    return;
  }

  Services::Autoborder::PlacementIntent intent;
  intent.brush = currentBrush_;
  intent.context = createDrawContext(strokeModifiers_, false);
  intent.context.protectWalls = protectWalls;
  intent.context.protectMountains = protectMountains;
  intent.mode = strokeEraseMode_ ? Services::Autoborder::PlacementMode::Erase
                                 : Services::Autoborder::PlacementMode::Draw;
  intent.positions = std::move(batch);
  intent.experimentalConfig = intent.context.experimentalConfig;
  intent.seed = previewSeed;
  intent.anchorPos = anchor;
  if (!applyStructureProtectionFilter(intent)) {
    return;
  }
  populateStrokeScope(intent);

  std::vector<Domain::Position> changedPositions;
  const auto plannedResult =
      Services::Autoborder::applyPlannedIntentWithHistory(
          autoborderEngine_, *map_, *historyManager_, intent,
          &changedPositions);
  if (plannedResult == Services::Autoborder::PlannedMutationResult::Applied) {
    for (const auto &p : intent.positions) {
      paintedPositions_.insert(std::make_tuple(p.x, p.y, p.z));
    }
    notifyTilesMutated(changedPositions);
    return;
  }
  if (plannedResult !=
      Services::Autoborder::PlannedMutationResult::Unsupported) {
    return;
  }

  if (strokeEraseMode_) {
    std::mt19937 localRng(buildDirectDrawSeed(intent));
    intent.context.rng = &localRng;
    std::vector<Domain::Position> mutatedPositions;
    mutatedPositions.reserve(intent.positions.size());
    for (const auto &p : intent.positions) {
      applyDirectEraseTile(p, intent.context, mutatedPositions);
    }
    intent.context.rng = nullptr;
    notifyTilesMutated(mutatedPositions);
  } else {
    applyDirectDrawBatch(intent);
  }
}

void BrushController::continueWallLikeStroke(const Domain::Position &pos) {
  if (map_ && isBorderArtActive(strokeModifiers_, strokeEraseMode_)) {
    continueBorderArtStroke(pos);
    return;
  }
  if (borderArtStroke_) {
    resetBorderArtStrokeState();
  }
  if (isSmartAutoFeatherActive(strokeModifiers_, strokeEraseMode_)) {
    continueSmartAutoFeatherStroke(pos);
    return;
  }

  const bool altPressed = (strokeModifiers_ & Modifiers::Alt) != 0;
  auto linePositions = !lastStrokePos_.has_value()
                           ? std::vector<Domain::Position>{pos}
                           : getLinePositions(lastStrokePos_.value(), pos);

  // Size > 1 WallBrush uses hollow union drag (carves interior walls on the fly).
  if (!strokeEraseMode_ && !altPressed && currentBrush_ &&
      currentBrush_->getType() == BrushType::Wall && brushSettingsService_ &&
      brushSettingsService_->getBrushPositions(pos, false).size() > 1) {
    if (continueWallHollowUnionStroke(linePositions, pos)) {
      return;
    }
  }

  if (!map_ || !historyManager_ || !currentBrush_) {
    lastStrokePos_ = pos;
    return;
  }

  const bool collapseWallFootprint =
      !strokeEraseMode_ && altPressed &&
      currentBrush_->getType() == BrushType::WallDecoration;
  std::vector<Domain::Position> uniqueNewPositions;
  std::unordered_set<std::tuple<int32_t, int32_t, int16_t>, PositionHash>
      localSeen;
  for (const auto &linePos : linePositions) {
    const auto footprint = collapseWallFootprint
                               ? std::vector<Domain::Position>{linePos}
                               : getBrushPositionsForCenter(linePos);
    for (const auto &p : footprint) {
      const auto key = std::make_tuple(p.x, p.y, p.z);
      if (!paintedPositions_.contains(key) && localSeen.insert(key).second) {
        uniqueNewPositions.push_back(p);
      }
    }
  }
  if (uniqueNewPositions.empty()) {
    lastStrokePos_ = pos;
    return;
  }

  const bool supportsStructureProtection =
      !strokeEraseMode_ && (currentBrush_->getType() == BrushType::Carpet ||
                            currentBrush_->getType() == BrushType::Border);
  const bool protectWalls = supportsStructureProtection &&
                            brushSettingsService_ &&
                            brushSettingsService_->getProtectWalls();
  const bool protectMountains = supportsStructureProtection &&
                                brushSettingsService_ &&
                                brushSettingsService_->getProtectMountains();
  const uint32_t previewSeed =
      (previewService_ && previewService_->getCurrentSeed().has_value())
          ? *previewService_->getCurrentSeed()
          : 0u;

  if (protectWalls && linePositions.size() > 1) {
    for (const auto &linePos : linePositions) {
      std::vector<Domain::Position> fresh;
      for (const auto &p : getBrushPositionsForCenter(linePos)) {
        if (!paintedPositions_.contains(std::make_tuple(p.x, p.y, p.z))) {
          fresh.push_back(p);
        }
      }
      applyWallLikeBatch(std::move(fresh), linePos, protectWalls,
                         protectMountains, previewSeed);
    }
  } else {
    applyWallLikeBatch(std::move(uniqueNewPositions), pos, protectWalls,
                       protectMountains, previewSeed);
  }

  lastStrokePos_ = pos;
}

void BrushController::continueDoorLikeStroke(const Domain::Position &pos) {
  const bool blockDragSmear =
      !currentBrush_->isDraggable() ||
      (currentBrush_->getType() == BrushType::Spawn && !strokeEraseMode_);
  if (blockDragSmear && lastStrokePos_.has_value()) {
    return;
  }
  if (!lastStrokePos_.has_value()) {
    if (strokeEraseMode_) {
      eraseRecordedPosition(pos);
    } else {
      paintRecordedPosition(pos, strokeModifiers_);
    }
    lastStrokePos_ = pos;
    return;
  }

  for (const auto &linePos : getLinePositions(lastStrokePos_.value(), pos)) {
    if (strokeEraseMode_) {
      eraseRecordedPosition(linePos);
    } else {
      paintRecordedPosition(linePos, strokeModifiers_);
    }
  }

  lastStrokePos_ = pos;
}

void BrushController::continuePointLikeStroke(const Domain::Position &pos) {
  continueDoorLikeStroke(pos);
}

void BrushController::resetStrokeState() {
  if (previewService_) {
    previewService_->clearCustomFootprintOverride();
    previewService_->setLatchedAltReplace(std::nullopt);
    if (auto *spawnPreview =
            dynamic_cast<Services::Preview::SpawnPreviewProvider *>(
                previewService_->getProvider())) {
      spawnPreview->clearDragOverride();
    }
  }
  altReplaceState_ = {};
  resetBorderArtStrokeState();
  resetWallHollowStrokeState();
  cancelWallPushPullStroke();
  strokeActive_ = false;
  strokeEraseMode_ = false;
  geometricDragActive_ = false;
  geometricDragStart_.reset();
  geometricDragCurrent_.reset();
  paintedPositions_.clear();
  visitedStrokeCenters_.clear();
  lastStrokePos_.reset();
  spawnDragStart_.reset();
  spawnDragCurrent_.reset();
  strokeModifiers_ = 0;
}

void BrushController::cancelStroke() {
  if (!strokeActive_ || !historyManager_) {
    resetStrokeState();
    return;
  }
  const bool deferredSpawn =
      currentBrush_ && currentBrush_->getType() == BrushType::Spawn &&
      !strokeEraseMode_ && ((strokeModifiers_ & Modifiers::Shift) != 0);
  if (geometricDragActive_ || deferredSpawn || isWallPushPullActive()) {
    historyManager_->cancelOperation();
    resetStrokeState();
    return;
  }
  endStroke();
}

bool BrushController::endStroke(std::optional<uint32_t> releaseModifiers,
                                std::optional<bool> releaseEraseMode) {
  if (!strokeActive_ || !historyManager_) {
    resetStrokeState();
    return false;
  }

  if (isWallPushPullActive()) {
    finishWallPushPullStroke();
  } else if (geometricDragActive_) {
    finishGeometricDragStroke();
  } else if (currentBrush_ && currentBrush_->getType() == BrushType::Spawn &&
             !strokeEraseMode_ && ((strokeModifiers_ & Modifiers::Shift) != 0)) {
    if (!releaseEraseMode.value_or(strokeEraseMode_)) {
      finishSpawnRectStroke();
    } else if (previewService_) {
      if (auto *spawnPreview =
              dynamic_cast<Services::Preview::SpawnPreviewProvider *>(
                  previewService_->getProvider())) {
        spawnPreview->clearDragOverride();
      }
    }
  }

  const bool committed = !paintedPositions_.empty();
  if (committed) {
    spdlog::debug("[BrushController] Ended stroke with {} tiles",
                  paintedPositions_.size());

    historyManager_->endOperation(map_, nullptr);
    maybeRerollFeatheringSeed(strokeEraseMode_, strokeModifiers_);
  } else {
    historyManager_->cancelOperation();
  }

  resetStrokeState();
  return committed;
}

} // namespace MapEditor::Brushes
