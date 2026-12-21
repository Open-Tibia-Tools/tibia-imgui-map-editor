#include "BrushController.h"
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

std::pair<Domain::Position, int>
computeSpawnDragRect(const Domain::Position &start,
                     const Domain::Position &current,
                     const Services::BrushSettingsService *settings) {
  if (current.x == start.x && current.y == start.y) {
    const int defRadius = settings ? settings->getDefaultSpawnRadius()
                                   : Config::Spawn::DEFAULT_RADIUS;
    return {start, std::clamp(defRadius, Config::Spawn::MIN_RADIUS,
                              Config::Spawn::MAX_RADIUS)};
  }
  const int32_t minX = std::min(start.x, current.x);
  const int32_t maxX = std::max(start.x, current.x);
  const int32_t minY = std::min(start.y, current.y);
  const int32_t maxY = std::max(start.y, current.y);
  const Domain::Position center{(minX + maxX) / 2, (minY + maxY) / 2, start.z};
  const int32_t halfExtent = ((maxX - minX) / 2 + (maxY - minY) / 2) / 2;
  const int radius = std::clamp(static_cast<int>(halfExtent),
                                Config::Spawn::MIN_RADIUS,
                                Config::Spawn::MAX_RADIUS);
  return {center, radius};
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

void BrushController::continueSpawnRectStroke(const Domain::Position &pos) {
  if (strokeEraseMode_) {
    eraseRecordedPosition(pos);
    lastStrokePos_ = pos;
    return;
  }
  if (!spawnDragStart_.has_value()) {
    spawnDragStart_ = pos;
  }
  spawnDragCurrent_ = pos;
  const auto [center, radius] = computeSpawnDragRect(
      *spawnDragStart_, *spawnDragCurrent_, brushSettingsService_);
  if (previewService_) {
    if (auto *spawnPreview =
            dynamic_cast<Services::Preview::SpawnPreviewProvider *>(
                previewService_->getProvider())) {
      spawnPreview->setDragOverride(center, radius);
    }
  }
  lastStrokePos_ = pos;
}

bool BrushController::finishSpawnRectStroke() {
  if (previewService_) {
    if (auto *spawnPreview =
            dynamic_cast<Services::Preview::SpawnPreviewProvider *>(
                previewService_->getProvider())) {
      spawnPreview->clearDragOverride();
    }
  }
  if (!spawnDragStart_.has_value() || !map_ || !historyManager_) {
    return false;
  }
  const Domain::Position endPos =
      spawnDragCurrent_.has_value() ? *spawnDragCurrent_ : *spawnDragStart_;
  const auto [center, radius] =
      computeSpawnDragRect(*spawnDragStart_, endPos, brushSettingsService_);
  if (!spawnBrush_.canDraw(*map_, center)) {
    return false;
  }
  historyManager_->recordTileBefore(center, map_->getTile(center));
  Domain::Tile *tile = map_->getOrCreateTile(center);
  if (!tile) {
    return false;
  }
  const auto ctx = createDrawContext(strokeModifiers_, false);
  spawnBrush_.drawWithRadius(*map_, tile, ctx, radius);
  paintedPositions_.insert(std::make_tuple(center.x, center.y, center.z));
  notifyTilesMutated({center});
  return true;
}

void BrushController::resetStrokeState() {
  if (previewService_) {
    if (auto *spawnPreview =
            dynamic_cast<Services::Preview::SpawnPreviewProvider *>(
                previewService_->getProvider())) {
      spawnPreview->clearDragOverride();
    }
  }
  altReplaceState_ = {};
  strokeActive_ = false;
  strokeEraseMode_ = false;
  paintedPositions_.clear();
  lastStrokePos_.reset();
  spawnDragStart_.reset();
  spawnDragCurrent_.reset();
  strokeModifiers_ = 0;
}

void BrushController::endStroke() {
  if (!strokeActive_ || !historyManager_) {
    resetStrokeState();
    return;
  }

  if (currentBrush_ && currentBrush_->getType() == BrushType::Spawn &&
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
