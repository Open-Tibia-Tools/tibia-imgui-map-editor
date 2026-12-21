#include "BrushController.h"
#include "BrushFloorBelowOps.h"
#include "BrushRegistry.h"
#include "Core/Config.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/PlannedMutation.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/PreviewService.h"
#include "Services/Preview/SpawnPreviewProvider.h"
#include "Types/BrushUtils.h"
#include "Types/DoodadBrush.h"
#include "Types/DoodadPlacementPlanner.h"
#include "Types/EraserBrush.h"
#include "Types/GroundBrush.h"
#include "Types/RawBrush.h"
#include "Types/WallBrush.h"
#include "Domain/ItemType.h"
#include <algorithm>
#include <cstdlib>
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
  case BrushType::Creature:
  case BrushType::Spawn:
    return true;
  default:
    return false;
  }
}

void BrushController::paintExpandedCenter(const Domain::Position &center,
                                          uint32_t modifiers) {
  if (map_ && historyManager_ &&
      shouldDrawOnFloorBelow(currentBrush_, brushSettingsService_, modifiers,
                              false)) {
    if (const auto *gb = dynamic_cast<const GroundBrush *>(currentBrush_)) {
      const auto expanded = getBrushPositionsForCenter(center);
      const auto ctx = createDrawContext(modifiers, false);
      std::vector<Domain::Position> mutated;
      if (applyGroundFloorBelow(
              *map_, *historyManager_, registry_, *gb, expanded, ctx,
              brushSettingsService_->getFloorBelowOffsetX(),
              brushSettingsService_->getFloorBelowOffsetY(),
              brushSettingsService_->getAutoBorder(), mutated)) {
        for (const auto &p : expanded) {
          paintedPositions_.insert(std::make_tuple(p.x, p.y, p.z));
        }
        notifyTilesMutated(mutated);
      }
      return;
    }
  }
  if (map_ && isAltGroundReplaceBrush(currentBrush_, clientData_) &&
      (modifiers & Modifiers::Alt) != 0 && !altReplaceState_.active) {
    altReplaceState_ =
        Types::captureAltGroundReplaceState(registry_, map_->getTile(center));
  }
  const auto expanded = getBrushPositionsForCenter(center);
  paintRecordedPositions(expanded, modifiers);
}

bool BrushController::eraseRecordedPositions(
    std::span<const Domain::Position> positions) {
  if (positions.empty() || !map_ || !historyManager_ || !currentBrush_) {
    return false;
  }

  std::vector<Domain::Position> deduped;
  deduped.reserve(positions.size());
  for (const auto &pos : positions) {
    if (paintedPositions_.insert(std::make_tuple(pos.x, pos.y, pos.z)).second) {
      deduped.push_back(pos);
    }
  }
  if (deduped.empty()) {
    return false;
  }

  Services::Autoborder::PlacementIntent intent;
  intent.brush = currentBrush_;
  intent.context = createDrawContext(strokeModifiers_);
  intent.mode = Services::Autoborder::PlacementMode::Erase;
  intent.positions = std::move(deduped);
  std::vector<Domain::Position> changedPositions;
  const auto plannedResult = Services::Autoborder::applyPlannedIntentWithHistory(
      autoborderEngine_, *map_, *historyManager_, intent, &changedPositions);
  if (plannedResult == Services::Autoborder::PlannedMutationResult::Applied) {
    notifyTilesMutated(changedPositions);
    return true;
  }

  if (plannedResult == Services::Autoborder::PlannedMutationResult::Unsupported) {
    const bool singleTile = isSingleTileHistoryBrush(currentBrush_);
    auto *eraserBrush = dynamic_cast<EraserBrush *>(currentBrush_);
    std::vector<Domain::Position> mutated;
    mutated.reserve(intent.positions.size());
    for (const auto &pos : intent.positions) {
      auto *tile = map_->getTile(pos);
      if (!tile) {
        continue;
      }
      if (singleTile) {
        historyManager_->recordTileBefore(pos, tile);
      } else {
        historyManager_->recordTileAndNeighborsBefore(map_, pos);
      }
      recordSpecialBrushBefore(pos, true);
      if (eraserBrush) {
        if (eraserBrush->applyErase(*tile, intent.context, true)) {
          map_->markChanged();
          mutated.push_back(pos);
        }
      } else {
        currentBrush_->undraw(*map_, tile, intent.context);
        mutated.push_back(pos);
      }
    }
    if (!mutated.empty()) {
      notifyTilesMutated(mutated);
      return true;
    }
  }

  return false;
}

void BrushController::eraseExpandedCenter(const Domain::Position &center) {
  const auto expanded = getBrushPositionsForCenter(center);
  eraseRecordedPositions(expanded);
}

void BrushController::continueGroundLikeStroke(const Domain::Position &pos) {
  if (!strokeEraseMode_ && map_ &&
      isAltGroundReplaceBrush(currentBrush_, clientData_) &&
      (strokeModifiers_ & Modifiers::Alt) != 0 && !altReplaceState_.active) {
    altReplaceState_ =
        Types::captureAltGroundReplaceState(registry_, map_->getTile(pos));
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
        std::vector<Domain::Position> mutated;
        if (applyGroundFloorBelow(
                *map_, *historyManager_, registry_, *gb, uniquePositions, ctx,
                brushSettingsService_->getFloorBelowOffsetX(),
                brushSettingsService_->getFloorBelowOffsetY(),
                brushSettingsService_->getAutoBorder(), mutated)) {
          for (const auto &p : uniquePositions) {
            paintedPositions_.insert(std::make_tuple(p.x, p.y, p.z));
          }
          notifyTilesMutated(mutated);
        }
      }
    } else {
      paintRecordedPositions(uniquePositions, strokeModifiers_);
    }
  }

  lastStrokePos_ = pos;
}

void BrushController::continueWallLikeStroke(const Domain::Position &pos) {
  const bool altPressed = (strokeModifiers_ & Modifiers::Alt) != 0;
  const bool wallVariantShift =
      !strokeEraseMode_ && altPressed && currentBrush_ &&
      currentBrush_->getType() == BrushType::Wall &&
      getBrushPositionsForCenter(pos).size() == 1;

  if (wallVariantShift) {
    paintRecordedPosition(pos, strokeModifiers_, true);
    lastStrokePos_ = pos;
    return;
  }

  auto linePositions = !lastStrokePos_.has_value()
                           ? std::vector<Domain::Position>{pos}
                           : getLinePositions(lastStrokePos_.value(), pos);

  const bool collapseWallFootprint =
      !strokeEraseMode_ && altPressed && currentBrush_ &&
      (currentBrush_->getType() == BrushType::Wall ||
       currentBrush_->getType() == BrushType::WallDecoration);
  std::vector<Domain::Position> newPositions;
  for (const auto &linePos : linePositions) {
    std::vector<Domain::Position> footprint = collapseWallFootprint
                                                  ? std::vector<Domain::Position>{linePos}
                                                  : getBrushPositionsForCenter(linePos);
    for (const auto &p : footprint) {
      auto key = std::make_tuple(p.x, p.y, p.z);
      if (!paintedPositions_.contains(key)) {
        newPositions.push_back(p);
      }
    }
  }

  std::vector<Domain::Position> uniqueNewPositions;
  std::unordered_set<std::tuple<int32_t, int32_t, int16_t>, PositionHash> localSeen;
  for (const auto &p : newPositions) {
    auto key = std::make_tuple(p.x, p.y, p.z);
    if (localSeen.insert(key).second) {
      uniqueNewPositions.push_back(p);
    }
  }

  if (uniqueNewPositions.empty()) {
    lastStrokePos_ = pos;
    return;
  }

  if (!map_ || !historyManager_ || !currentBrush_) {
    lastStrokePos_ = pos;
    return;
  }

  Services::Autoborder::PlacementIntent intent;
  intent.brush = currentBrush_;
  intent.context = createDrawContext(strokeModifiers_, false);
  intent.mode = strokeEraseMode_ ? Services::Autoborder::PlacementMode::Erase
                                 : Services::Autoborder::PlacementMode::Draw;
  intent.positions = std::move(uniqueNewPositions);

  std::vector<Domain::Position> changedPositions;
  const auto plannedResult = Services::Autoborder::applyPlannedIntentWithHistory(
      autoborderEngine_, *map_, *historyManager_, intent, &changedPositions);

  if (plannedResult == Services::Autoborder::PlannedMutationResult::Applied) {
    for (const auto &p : intent.positions) {
      paintedPositions_.insert(std::make_tuple(p.x, p.y, p.z));
    }
    notifyTilesMutated(changedPositions);
  } else if (plannedResult == Services::Autoborder::PlannedMutationResult::Unsupported) {
    for (const auto &p : intent.positions) {
      paintedPositions_.insert(std::make_tuple(p.x, p.y, p.z));
      historyManager_->recordTileAndNeighborsBefore(map_, p);
      if (strokeEraseMode_) {
        if (auto *tile = map_->getTile(p)) {
          currentBrush_->undraw(*map_, tile, intent.context);
        }
      } else {
        paintTileDirect(p, strokeModifiers_, false);
      }
    }
    if (!brushSettingsService_ || brushSettingsService_->getAutoBorder()) {
      if (currentBrush_->getType() == BrushType::Wall) {
        if (auto *wallBrush = dynamic_cast<const WallBrush *>(currentBrush_)) {
          for (const auto &p : intent.positions) {
            wallBrush->rebuildAround(*map_, p);
          }
        }
      }
    }
    notifyTilesMutated(intent.positions);
  }

  lastStrokePos_ = pos;
}

void BrushController::continueDoorLikeStroke(const Domain::Position &pos) {
  if (!currentBrush_->isDraggable() && lastStrokePos_.has_value()) {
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

void BrushController::continueDoodadLikeStroke(const Domain::Position &pos) {
  if (!lastStrokePos_.has_value()) {
    if (strokeEraseMode_) {
      eraseDoodadRecordedPosition(pos, strokeModifiers_);
    } else {
      paintDoodadRecordedPosition(pos, strokeModifiers_);
    }
    lastStrokePos_ = pos;
    return;
  }

  for (const auto &linePos : getLinePositions(lastStrokePos_.value(), pos)) {
    if (linePos == lastStrokePos_.value()) {
      continue;
    }
    if (paintedPositions_.contains(
            std::make_tuple(linePos.x, linePos.y, linePos.z))) {
      continue;
    }
    if (strokeEraseMode_) {
      eraseDoodadRecordedPosition(linePos, strokeModifiers_);
    } else {
      paintDoodadRecordedPosition(linePos, strokeModifiers_);
    }
  }

  lastStrokePos_ = pos;
}

void BrushController::continuePointLikeStroke(const Domain::Position &pos) {
  continueDoorLikeStroke(pos);
}

void BrushController::paintDoodadRecordedPosition(const Domain::Position &pos,
                                                  uint32_t modifiers) {
  if (!map_ || !historyManager_) return;
  auto *doodadBrush = dynamic_cast<DoodadBrush *>(currentBrush_);
  if (!doodadBrush) { paintRecordedPosition(pos, modifiers); return; }
  const bool forcePlace = Modifiers::isForcePlace(modifiers);
  auto seed = previewService_ ? previewService_->getCurrentSeed() : std::nullopt;
  if (!seed) {
    seed = DoodadPlacementPlanner::buildSeed(
        *doodadBrush, pos, brushSettingsService_, static_cast<size_t>(variation_), forcePlace);
  }
  const auto plan = doodadBrush->buildPlacementPlan(
      pos, brushSettingsService_, static_cast<size_t>(variation_), map_, forcePlace, *seed);
  if (plan.layout.empty()) return;
  for (const auto &ap : plan.affectedPositions) {
    historyManager_->recordTileBefore(ap, map_->getTile(ap));
  }
  paintedPositions_.insert(std::make_tuple(pos.x, pos.y, pos.z));
  for (const auto &lt : plan.layout) {
    paintedPositions_.insert(std::make_tuple(
        pos.x + lt.relativePosition.x, pos.y + lt.relativePosition.y,
        static_cast<int16_t>(pos.z + lt.relativePosition.z)));
  }
  auto ctx = createDrawContext(modifiers);
  ctx.isDragging = strokeActive_;
  doodadBrush->applyPlacementPlan(*map_, pos, plan, ctx);
  notifyTilesMutated(plan.affectedPositions);
  if (brushSettingsService_ && brushSettingsService_->getRandomizeDoodads()) {
    cycleBrushVariation(1);
  }
}

void BrushController::eraseDoodadRecordedPosition(const Domain::Position &pos,
                                                  uint32_t modifiers) {
  if (!map_ || !historyManager_) return;
  auto *doodadBrush = dynamic_cast<DoodadBrush *>(currentBrush_);
  if (!doodadBrush) { eraseRecordedPosition(pos); return; }
  const DoodadBrush::EraseOptions eraseOptions{
      .matchingBrushOnly = brushSettingsService_ && brushSettingsService_->getDoodadBrushEraseLike(),
      .preserveComplexItems = !brushSettingsService_ || brushSettingsService_->getEraserLeaveUniqueItems()};
  const bool forcePlace = Modifiers::isForcePlace(modifiers);
  auto seed = previewService_ ? previewService_->getCurrentSeed() : std::nullopt;
  if (!seed) {
    seed = DoodadPlacementPlanner::buildSeed(
        *doodadBrush, pos, brushSettingsService_, static_cast<size_t>(variation_), forcePlace);
  }
  const auto plan = doodadBrush->buildErasePlan(
      pos, brushSettingsService_, static_cast<size_t>(variation_), map_, forcePlace, *seed, eraseOptions);
  if (plan.positions.empty()) return;
  for (const auto &ap : plan.affectedPositions) {
    historyManager_->recordTileBefore(ap, map_->getTile(ap));
  }
  const bool autoBorder = !brushSettingsService_ || brushSettingsService_->getAutoBorder();
  if (doodadBrush->applyErasePlan(*map_, plan, eraseOptions, autoBorder)) {
    paintedPositions_.insert(std::make_tuple(pos.x, pos.y, pos.z));
    for (const auto &ap : plan.positions) {
      paintedPositions_.insert(std::make_tuple(ap.x, ap.y, ap.z));
    }
    notifyTilesMutated(plan.affectedPositions);
  }
}

void BrushController::resetStrokeState() {
  if (previewService_) {
    previewService_->clearCustomFootprintOverride();
    if (auto *spawnPreview =
            dynamic_cast<Services::Preview::SpawnPreviewProvider *>(
                previewService_->getProvider())) {
      spawnPreview->clearDragOverride();
    }
  }
  altReplaceState_ = {};
  strokeActive_ = false;
  strokeEraseMode_ = false;
  geometricDragActive_ = false;
  geometricDragStart_.reset();
  geometricDragCurrent_.reset();
  paintedPositions_.clear();
  lastStrokePos_.reset();
  spawnDragStart_.reset();
  spawnDragCurrent_.reset();
  strokeModifiers_ = 0;
}

void BrushController::cancelStroke() {
  if (!strokeActive_ || !historyManager_) { resetStrokeState(); return; }
  const bool deferredSpawn =
      currentBrush_ && currentBrush_->getType() == BrushType::Spawn && !strokeEraseMode_;
  if (geometricDragActive_ || deferredSpawn) {
    historyManager_->cancelOperation();
    resetStrokeState();
    return;
  }
  endStroke();
}

void BrushController::endStroke(std::optional<uint32_t> releaseModifiers,
                                std::optional<bool> releaseEraseMode) {
  if (!strokeActive_ || !historyManager_) {
    resetStrokeState();
    return;
  }

  if (geometricDragActive_) {
    finishGeometricDragStroke(releaseEraseMode.value_or(strokeEraseMode_),
                              releaseModifiers.value_or(strokeModifiers_));
  } else if (currentBrush_ && currentBrush_->getType() == BrushType::Spawn &&
             !strokeEraseMode_) {
    finishSpawnRectStroke();
  }

  if (!paintedPositions_.empty()) {
    spdlog::debug("[BrushController] Ended stroke with {} tiles",
                  paintedPositions_.size());

    historyManager_->endOperation(map_, nullptr);
  } else {
    historyManager_->cancelOperation();
  }

  resetStrokeState();
}

} // namespace MapEditor::Brushes
