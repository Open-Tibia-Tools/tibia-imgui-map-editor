#include "BrushController.h"
#include "BrushRegistry.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/PlannedMutation.h"
#include "Services/BrushSettingsService.h"
#include "Services/Preview/PreviewService.h"
#include "Types/DoodadBrush.h"
#include "Types/DoodadPlacementPlanner.h"
#include "Types/WallBrush.h"
#include <spdlog/spdlog.h>

namespace MapEditor::Brushes {

void BrushController::paintExpandedCenter(const Domain::Position &center,
                                          uint32_t modifiers) {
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
    std::vector<Domain::Position> mutated;
    mutated.reserve(intent.positions.size());
    for (const auto &pos : intent.positions) {
      auto *tile = map_->getTile(pos);
      if (!tile) {
        continue;
      }
      historyManager_->recordTileAndNeighborsBefore(map_, pos);
      currentBrush_->undraw(*map_, tile);
      mutated.push_back(pos);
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

  std::vector<Domain::Position> newPositions;
  for (const auto &linePos : linePositions) {
    std::vector<Domain::Position> footprint = (strokeEraseMode_ || !altPressed)
                                                  ? getBrushPositionsForCenter(linePos)
                                                  : std::vector<Domain::Position>{linePos};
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
        currentBrush_->undraw(*map_, map_->getTile(p));
      } else {
        paintTileDirect(p, strokeModifiers_, false);
      }
    }
    if (!brushSettingsService_ || brushSettingsService_->getAutoBorder()) {
      for (const auto &p : intent.positions) {
        if (auto *wallBrush = dynamic_cast<const WallBrush *>(currentBrush_)) {
          wallBrush->rebuildAround(*map_, p);
        }
      }
    }
    notifyTilesMutated(intent.positions);
  }

  lastStrokePos_ = pos;
}

void BrushController::continueDoorLikeStroke(const Domain::Position &pos) {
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

void BrushController::resetStrokeState() {
  altReplaceState_ = {};
  strokeActive_ = false;
  strokeEraseMode_ = false;
  paintedPositions_.clear();
  lastStrokePos_.reset();
  strokeModifiers_ = 0;
}

void BrushController::endStroke() {
  if (!strokeActive_ || !historyManager_) {
    resetStrokeState();
    return;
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

std::vector<Domain::Position>
BrushController::getLinePositions(const Domain::Position &from,
                                  const Domain::Position &to) const {

  std::vector<Domain::Position> positions;

  int32_t x0 = from.x, y0 = from.y;
  int32_t x1 = to.x, y1 = to.y;
  int16_t z = from.z;

  int32_t dx = std::abs(x1 - x0);
  int32_t dy = -std::abs(y1 - y0);
  int32_t sx = x0 < x1 ? 1 : -1;
  int32_t sy = y0 < y1 ? 1 : -1;
  int32_t err = dx + dy;

  while (true) {
    positions.push_back({x0, y0, z});

    if (x0 == x1 && y0 == y1)
      break;

    int32_t e2 = 2 * err;
    if (e2 >= dy) {
      if (x0 == x1)
        break;
      err += dy;
      x0 += sx;
    }
    if (e2 <= dx) {
      if (y0 == y1)
        break;
      err += dx;
      y0 += sy;
    }
  }

  return positions;
}

} // namespace MapEditor::Brushes
