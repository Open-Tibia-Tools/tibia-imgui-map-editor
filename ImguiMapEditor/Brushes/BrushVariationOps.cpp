#include "BrushController.h"
#include "BrushRegistry.h"
#include "Services/BrushSettingsService.h"
#include "Types/DoodadBrush.h"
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

  strokeModifiers_ = modifiers;

  if (strokeActive_) {
    continueStroke(pos);
    return true;
  }

  historyManager_->beginOperation("Brush: " + currentBrushName_,
                                  Domain::History::ActionType::Draw, nullptr);
  paintedPositions_.clear();
  lastStrokePos_.reset();

  switch (getActionFamily()) {
  case BrushActionFamily::GroundLike:
    paintExpandedCenter(pos, modifiers);
    break;
  case BrushActionFamily::WallLike:
    if (currentBrush_->getType() == BrushType::Wall &&
        (modifiers & Modifiers::Alt) != 0 &&
        getBrushPositionsForCenter(pos).size() == 1) {
      paintRecordedPosition(pos, modifiers, true);
    } else {
      paintExpandedCenter(pos, modifiers);
    }
    break;
  case BrushActionFamily::DoorLike:
  case BrushActionFamily::PointLike:
    paintRecordedPosition(pos, modifiers);
    break;
  case BrushActionFamily::DoodadLike:
    paintDoodadRecordedPosition(pos, modifiers);
    break;
  }

  const bool changed = !paintedPositions_.empty();
  if (changed) {
    historyManager_->endOperation(map_, nullptr);
  } else {
    historyManager_->cancelOperation();
  }
  paintedPositions_.clear();
  lastStrokePos_.reset();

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

  Domain::Tile *tile = map_->getTile(pos);
  if (!tile) {
    return false;
  }

  historyManager_->beginOperation("Erase: " + currentBrushName_,
                                  Domain::History::ActionType::Delete, nullptr);
  strokeModifiers_ = modifiers;
  paintedPositions_.clear();
  lastStrokePos_.reset();

  switch (getActionFamily()) {
  case BrushActionFamily::GroundLike:
  case BrushActionFamily::WallLike:
    eraseExpandedCenter(pos);
    break;
  case BrushActionFamily::DoorLike:
  case BrushActionFamily::PointLike:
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

  paintedPositions_.clear();
  lastStrokePos_.reset();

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

  if (currentBrush_->supportsUnboundedVariation()) {
    variation_ = std::max(0, variation_ + delta);
    currentBrush_->setVariation(static_cast<size_t>(variation_));
    refreshPreviewOnly();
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
  refreshPreviewOnly();
}

void BrushController::setBrushVariation(int variation) {
  variation_ = std::max(0, variation);
  if (currentBrush_) {
    currentBrush_->setVariation(static_cast<size_t>(variation_));
  }
  refreshPreviewOnly();
}

void BrushController::setBrushThickness(float thickness) {
  if (auto *doodadBrush = dynamic_cast<DoodadBrush *>(currentBrush_)) {
    doodadBrush->setThickness(std::clamp(thickness, 0.0f, 1.0f));
    refreshPreviewOnly();
  }
}

float BrushController::getBrushThickness() const {
  if (const auto *doodadBrush = dynamic_cast<const DoodadBrush *>(currentBrush_)) {
    return doodadBrush->getThickness();
  }
  return 1.0f;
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
