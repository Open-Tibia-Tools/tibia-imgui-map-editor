#include "BrushController.h"
#include "BrushRegistry.h"
#include "Services/Autoborder/AutoborderExperimentalConfig.h"
#include "Services/Autoborder/DualGridBorderPlanner.h"
#include "Services/BrushSettingsService.h"
#include "Services/Map/GroundFloodFill.h"
#include "Services/Preview/DoodadBrushPreviewProvider.h"
#include "Services/Preview/PreviewService.h"
#include "Types/CarpetBrush.h"
#include "Types/DoodadBrush.h"
#include "Types/GroundBrush.h"
#include "Types/RawBrush.h"

namespace MapEditor::Brushes {

bool BrushController::applyBrush(const Domain::Position &pos) {
  return applyBrush(pos, 0);
}

bool BrushController::applyBrush(const Domain::Position &pos,
                                uint32_t modifiers) {
  if (!map_ || !historyManager_ || !currentBrush_) {
    return false;
  }

  if (strokeActive_) {
    continueStroke(pos);
    return true;
  }

  strokeModifiers_ = modifiers;

  historyManager_->beginOperation("Brush: " + currentBrushName_,
                                  Domain::History::ActionType::Draw, nullptr);
  altReplaceState_ = {};
  paintedPositions_.clear();
  visitedStrokeCenters_.clear();
  lastStrokePos_.reset();

  switch (getActionFamily()) {
  case BrushActionFamily::GroundLike:
    paintExpandedCenter(pos, modifiers);
    break;
  case BrushActionFamily::WallLike:
    if (currentBrush_->getType() == BrushType::Wall &&
        (modifiers & Modifiers::Alt) != 0 &&
        (modifiers & (Modifiers::Shift | Modifiers::Ctrl)) == 0) {
      paintRecordedPosition(pos, modifiers, true);
    } else {
      paintExpandedCenter(pos, modifiers);
    }
    break;
  case BrushActionFamily::DoorLike:
  case BrushActionFamily::PointLike:
  case BrushActionFamily::SpawnRect:
    paintRecordedPosition(pos, modifiers);
    break;
  case BrushActionFamily::DoodadLike:
    paintDoodadRecordedPosition(pos, modifiers);
    break;
  case BrushActionFamily::GeometricDrag:
    paintExpandedCenter(pos, modifiers);
    break;
  }

  const bool changed = !paintedPositions_.empty();
  if (changed) {
    historyManager_->endOperation(map_, nullptr);
    maybeRerollFeatheringSeed(false, modifiers);
  } else {
    historyManager_->cancelOperation();
  }
  if (previewService_) {
    previewService_->setLatchedAltReplace(std::nullopt);
  }
  altReplaceState_ = {};
  paintedPositions_.clear();
  visitedStrokeCenters_.clear();
  lastStrokePos_.reset();
  finishSpecialBrushAfter(changed);

  return changed;
}

bool BrushController::eraseBrush(const Domain::Position &pos) {
  return eraseBrush(pos, 0);
}

bool BrushController::eraseBrush(const Domain::Position &pos,
                                 uint32_t modifiers) {
  if (!map_ || !historyManager_ || !currentBrush_) {
    return false;
  }

  const bool isMultiTile =
      brushSettingsService_ &&
      (getActionFamily() == BrushActionFamily::GroundLike ||
       getActionFamily() == BrushActionFamily::WallLike) &&
      getBrushPositionsForCenter(pos).size() > 1;
  bool borderArtErase = false;
  if (brushSettingsService_ &&
      brushSettingsService_->getExperimentalAutoborder().enable_border_art) {
    if (currentBrush_->getType() == BrushType::Ground) {
      borderArtErase = true;
    } else if (currentBrush_->getType() == BrushType::Carpet) {
      const auto *cb = dynamic_cast<const CarpetBrush *>(currentBrush_);
      borderArtErase =
          cb != nullptr && Services::Autoborder::supportsDualGridCarpet(*cb);
    }
  }
  const bool allowVoidUndraw =
      currentBrush_->getType() == BrushType::Zone ||
      currentBrush_->getType() == BrushType::Waypoint ||
      getActionFamily() == BrushActionFamily::DoodadLike || borderArtErase;
  if (!isMultiTile && !allowVoidUndraw && !map_->getTile(pos)) {
    return false;
  }

  historyManager_->beginOperation("Erase: " + currentBrushName_,
                                  Domain::History::ActionType::Delete, nullptr);
  strokeModifiers_ = modifiers;
  paintedPositions_.clear();
  visitedStrokeCenters_.clear();
  lastStrokePos_.reset();

  switch (getActionFamily()) {
  case BrushActionFamily::GroundLike:
  case BrushActionFamily::WallLike:
  case BrushActionFamily::GeometricDrag:
    eraseExpandedCenter(pos);
    break;
  case BrushActionFamily::DoorLike:
  case BrushActionFamily::PointLike:
  case BrushActionFamily::SpawnRect:
    eraseRecordedPosition(pos);
    break;
  case BrushActionFamily::DoodadLike:
    eraseDoodadRecordedPosition(pos, modifiers);
    break;
  }

  const bool changed = !paintedPositions_.empty();
  if (changed) {
    historyManager_->endOperation(map_, nullptr);
  } else {
    historyManager_->cancelOperation();
  }

  if (previewService_) {
    previewService_->setLatchedAltReplace(std::nullopt);
  }
  altReplaceState_ = {};
  paintedPositions_.clear();
  lastStrokePos_.reset();
  finishSpecialBrushAfter(changed);

  return changed;
}

bool BrushController::refreshCurrentBrush() {
  if (!currentBrush_) {
    return false;
  }

  return applyResolvedSelection(captureCurrentSelection());
}

void BrushController::cycleBrushVariation(int delta) {
  if (!currentBrush_ || delta == 0) {
    return;
  }

  if (currentBrush_->getType() == BrushType::Doodad) {
    cycleDoodadBrushVariation(delta);
    return;
  }

  if (currentBrush_->supportsUnboundedVariation()) {
    variation_ = std::max(0, variation_ + delta);
    currentBrush_->setVariation(static_cast<size_t>(variation_));
    invalidatePreview();
    return;
  }

  const auto maxVariation = static_cast<int>(currentBrush_->getMaxVariation());
  if (maxVariation == 0) {
    variation_ = 0;
    return;
  }

  variation_ += delta;
  while (variation_ < 0) {
    variation_ += maxVariation;
  }
  while (variation_ >= maxVariation) {
    variation_ -= maxVariation;
  }

  currentBrush_->setVariation(static_cast<size_t>(variation_));
  invalidatePreview();
}

void BrushController::setBrushVariation(int variation) {
  variation_ = std::max(0, variation);
  if (currentBrush_) {
    currentBrush_->setVariation(static_cast<size_t>(variation_));
    if (auto *doodadBrush = dynamic_cast<DoodadBrush *>(currentBrush_)) {
      auto &hist = seedHistoryFor(doodadBrush);
      const size_t currentVar = static_cast<size_t>(variation_);
      hist.ensureInitialized(1337u, currentVar);
      if (hist.current().variation != currentVar) {
        hist.push({.nonce = hist.current().nonce, .variation = currentVar});
      }
      if (previewService_) {
        if (auto *doodadProvider =
                dynamic_cast<Services::Preview::DoodadBrushPreviewProvider *>(
                    previewService_->getProvider())) {
          doodadProvider->setSeedState(hist.current().nonce, currentVar);
          return;
        }
      }
    }
  }
  invalidatePreview();
}

void BrushController::setBrushThickness(float thickness) {
  const float clamped = std::clamp(thickness, 0.0f, 1.0f);
  if (brushSettingsService_) {
    brushSettingsService_->setUseCustomThickness(true);
    brushSettingsService_->setCustomThicknessMod(clamped);
    invalidatePreview();
    return;
  }
  if (auto *doodadBrush = dynamic_cast<DoodadBrush *>(currentBrush_)) {
    doodadBrush->setThickness(clamped);
    invalidatePreview();
  }
}

float BrushController::getBrushThickness() const {
  if (brushSettingsService_ && brushSettingsService_->getUseCustomThickness()) {
    return brushSettingsService_->getCustomThicknessMod();
  }
  if (const auto *doodadBrush = dynamic_cast<const DoodadBrush *>(currentBrush_)) {
    return doodadBrush->getThickness();
  }
  return 1.0f;
}

bool BrushController::floodFillAt(const Domain::Position &pos,
                                  bool *outCapped) {
  if (outCapped) {
    *outCapped = false;
  }
  if (!map_ || !historyManager_ || !registry_ || !currentBrush_) {
    return false;
  }
  if (currentBrush_->getType() == BrushType::Wall) {
    if (strokeActive_) {
      return false;
    }
    return toggleWallSwapPreview(pos);
  }
  const auto *groundBrush = dynamic_cast<const GroundBrush *>(currentBrush_);
  if (!groundBrush) {
    return false;
  }
  auto ctx = createDrawContext(0, false);
  const auto result = Services::Map::applyGroundFloodFill(
      *map_, *historyManager_, autoborderEngine_, *groundBrush, pos, ctx,
      16384, ctx.experimentalConfig);
  if (outCapped) {
    *outCapped = result.capped;
  }
  if (result.applied) {
    notifyTilesMutated(result.changed_positions);
  }
  return result.applied;
}

void BrushController::adjustBrushSize(int delta) {
  if (delta == 0) {
    return;
  }

  if (currentBrush_ && (currentBrush_->getType() == BrushType::Creature ||
                        currentBrush_->getType() == BrushType::Spawn)) {
    if (brushSettingsService_) {
      int newSpawnSize = std::clamp(
          brushSettingsService_->getDefaultSpawnRadius() + delta,
          Services::BrushSettingsService::MIN_SPAWN_RADIUS,
          Services::BrushSettingsService::MAX_SPAWN_RADIUS);
      brushSettingsService_->setDefaultSpawnRadius(newSpawnSize);
    }
    return;
  }

  if (brushSettingsService_) {
    brushSettingsService_->adjustSize(delta);
    return;
  }

  setBrushSize(brushSize_ + delta);
}

void BrushController::stepBrushSize(int delta) {
  if (delta == 0) {
    return;
  }
  if (currentBrush_ && (currentBrush_->getType() == BrushType::Creature ||
                        currentBrush_->getType() == BrushType::Spawn)) {
    adjustBrushSize(delta);
    return;
  }
  if (brushSettingsService_) {
    if (brushSettingsService_->isExactBrushSize()) {
      brushSettingsService_->adjustSize(delta);
    } else if (delta > 0) {
      brushSettingsService_->increaseSize();
    } else {
      brushSettingsService_->decreaseSize();
    }
    return;
  }
  setBrushSize(brushSize_ + delta);
}

void BrushController::toggleAutoBorder() {
  if (brushSettingsService_) {
    brushSettingsService_->toggleAutoBorder();
  }
}

bool BrushController::storeBrushSlot(size_t slot) {
  if (slot >= brushHotkeys_.size() || !currentBrush_) {
    return false;
  }

  brushHotkeys_[slot] = captureCurrentSelection();
  return true;
}

bool BrushController::recallBrushSlot(size_t slot) {
  if (slot >= brushHotkeys_.size() || !brushHotkeys_[slot].has_value()) {
    return false;
  }

  return applyResolvedSelection(*brushHotkeys_[slot]);
}

bool BrushController::usesPreciseMutationNotifications() const {
  return currentBrush_ != nullptr && static_cast<bool>(onTilesMutated_);
}

} // namespace MapEditor::Brushes
