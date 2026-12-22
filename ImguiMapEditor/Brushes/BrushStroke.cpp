#include "BrushController.h"
#include "BrushDragShapes.h"
#include "BrushFloorBelowOps.h"
#include "BrushRegistry.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/PlannedMutation.h"
#include "Services/BrushSettingsService.h"
#include "Services/Preview/PreviewService.h"
#include "Types/DoodadBrush.h"
#include "Types/DoodadPlacementPlanner.h"
#include "Types/DoorBrush.h"
#include "Types/EraserBrush.h"
#include "Types/GroundBrush.h"
#include "Types/WallBrush.h"
#include <spdlog/spdlog.h>

namespace MapEditor::Brushes {

void BrushController::beginStroke() {
  beginStroke(0);
}

void BrushController::beginStroke(uint32_t modifiers) {
  beginStroke(modifiers, false);
}

void BrushController::beginStroke(uint32_t modifiers, bool eraseMode) {
  if (!historyManager_ || !currentBrush_)
    return;

  altReplaceState_ = {};

  historyManager_->beginOperation(
      (eraseMode ? "Erase: " : "Brush: ") + currentBrushName_,
      eraseMode ? Domain::History::ActionType::Delete
                : Domain::History::ActionType::Draw,
      nullptr);

  strokeActive_ = true;
  strokeEraseMode_ = eraseMode;
  strokeModifiers_ = modifiers;
  geometricDragActive_ =
      ((modifiers & Modifiers::Shift) != 0) &&
      supportsGeometricDrag(currentBrush_) &&
      !shouldDrawOnFloorBelow(currentBrush_, brushSettingsService_, modifiers,
                              eraseMode);
  geometricDragStart_.reset();
  geometricDragCurrent_.reset();
  spawnDragStart_.reset();
  spawnDragCurrent_.reset();
  paintedPositions_.clear();
  lastStrokePos_.reset();
  spdlog::debug("[BrushController] Started {} stroke",
                eraseMode ? "erase" : "draw");
}

DrawContext BrushController::createDrawContext(uint32_t modifiers,
                                               bool specialAction) const {
  DrawContext ctx;
  ctx.variation = variation_;
  ctx.modifiers = modifiers;
  ctx.isDragging = strokeActive_;
  ctx.specialAction = specialAction;
  ctx.forcePlace = Modifiers::isForcePlace(modifiers);
  ctx.brushSettings = brushSettingsService_;
  ctx.clientData = clientData_;
  ctx.brushRegistry = registry_;
  ctx.ownerBrushId =
      registry_ ? registry_->getBrushId(currentBrush_) : InvalidBrushId;
  ctx.altReplace = &altReplaceState_;
  return ctx;
}

void BrushController::paintTileDirect(const Domain::Position &pos,
                                      uint32_t modifiers,
                                      bool specialAction) {
  if (!map_ || !currentBrush_)
    return;

  if (!currentBrush_->canDraw(*map_, pos)) {
    return;
  }

  Domain::Tile *tile = map_->getOrCreateTile(pos);
  if (!tile)
    return;

  const auto ctx = createDrawContext(modifiers, specialAction);
  currentBrush_->draw(*map_, tile, ctx);
}

void BrushController::notifyTilesMutated(
    const std::vector<Domain::Position> &positions) const {
  if (onTilesMutated_ && !positions.empty()) {
    onTilesMutated_(positions);
  }
}

void BrushController::continueStroke(const Domain::Position &pos) {
  if (!strokeActive_ || !historyManager_ || !currentBrush_)
    return;

  switch (getActionFamily()) {
  case BrushActionFamily::GroundLike:
    continueGroundLikeStroke(pos);
    break;
  case BrushActionFamily::WallLike:
    continueWallLikeStroke(pos);
    break;
  case BrushActionFamily::DoorLike:
    continueDoorLikeStroke(pos);
    break;
  case BrushActionFamily::DoodadLike:
    continueDoodadLikeStroke(pos);
    break;
  case BrushActionFamily::PointLike:
    continuePointLikeStroke(pos);
    break;
  case BrushActionFamily::SpawnRect:
    continueSpawnRectStroke(pos);
    break;
  case BrushActionFamily::GeometricDrag:
    continueGeometricDragStroke(pos);
    break;
  }
}

BrushController::BrushActionFamily BrushController::getActionFamily() const {
  if (!currentBrush_) {
    return BrushActionFamily::PointLike;
  }
  if (geometricDragActive_) {
    return BrushActionFamily::GeometricDrag;
  }

  switch (currentBrush_->getType()) {
  case BrushType::Ground:
  case BrushType::OptionalBorder:
  case BrushType::Flag:
  case BrushType::Zone:
  case BrushType::House:
  case BrushType::Eraser:
  case BrushType::Raw:
    return BrushActionFamily::GroundLike;
  case BrushType::Wall:
  case BrushType::WallDecoration:
  case BrushType::Table:
  case BrushType::Carpet:
    return BrushActionFamily::WallLike;
  case BrushType::Door:
    return BrushActionFamily::DoorLike;
  case BrushType::Doodad:
    return BrushActionFamily::DoodadLike;
  case BrushType::Spawn:
    return (strokeActive_ &&
            (strokeEraseMode_ || ((strokeModifiers_ & Modifiers::Shift) != 0)))
               ? BrushActionFamily::SpawnRect
               : BrushActionFamily::PointLike;
  case BrushType::Creature:
  case BrushType::HouseExit:
  case BrushType::Waypoint:
  case BrushType::TownTemple:
  case BrushType::Placeholder:
    return BrushActionFamily::PointLike;
  }

  return BrushActionFamily::PointLike;
}

std::vector<Domain::Position>
BrushController::getBrushPositionsForCenter(const Domain::Position &center) const {
  if (!currentBrush_ || !brushSettingsService_) {
    return {center};
  }

  switch (getActionFamily()) {
  case BrushActionFamily::DoorLike:
  case BrushActionFamily::PointLike:
  case BrushActionFamily::SpawnRect:
  case BrushActionFamily::GeometricDrag:
  case BrushActionFamily::DoodadLike:
    return {center};
  case BrushActionFamily::WallLike: {
    auto allPositions = brushSettingsService_->getBrushPositions(center, false);
    if (allPositions.size() <= 1) {
      return allPositions;
    }

    if (currentBrush_ && (currentBrush_->getType() == BrushType::Carpet ||
                          currentBrush_->getType() == BrushType::Table ||
                          currentBrush_->getType() == BrushType::WallDecoration)) {
      return allPositions;
    }

    auto allOffsets = brushSettingsService_->getBrushOffsets(false);

    auto hasOffset = [&](int dx, int dy) {
      for (const auto &[ox, oy] : allOffsets) {
        if (ox == dx && oy == dy)
          return true;
      }
      return false;
    };

    auto isPerimeter = [&](int dx, int dy) {
      return !hasOffset(dx - 1, dy) || !hasOffset(dx + 1, dy) ||
             !hasOffset(dx, dy - 1) || !hasOffset(dx, dy + 1);
    };

    std::vector<Domain::Position> perimeterPositions;
    for (const auto &[dx, dy] : allOffsets) {
      if (isPerimeter(dx, dy)) {
        perimeterPositions.emplace_back(center.x + dx, center.y + dy,
                                        center.z);
      }
    }
    return perimeterPositions.empty()
               ? std::vector<Domain::Position>{center}
               : perimeterPositions;
  }
  case BrushActionFamily::GroundLike:
    break;
  }

  return brushSettingsService_->getBrushPositions(center, false);
}

std::vector<Domain::Position> BrushController::getPaintedStrokePositions() const {
  std::vector<Domain::Position> positions;
  positions.reserve(paintedPositions_.size());
  for (const auto &key : paintedPositions_) {
    positions.emplace_back(std::get<0>(key), std::get<1>(key),
                           static_cast<int16_t>(std::get<2>(key)));
  }
  std::sort(positions.begin(), positions.end());
  return positions;
}

bool BrushController::paintRecordedPosition(const Domain::Position &pos,
                                            uint32_t modifiers,
                                            bool specialAction) {
  if (!map_ || !historyManager_) {
    return false;
  }

  auto key = std::make_tuple(pos.x, pos.y, pos.z);
  if (paintedPositions_.contains(key)) {
    return false;
  }

  if (currentBrush_ &&
      (currentBrush_->getType() == BrushType::Door ||
       currentBrush_->getType() == BrushType::TownTemple ||
       currentBrush_->getType() == BrushType::HouseExit ||
       currentBrush_->getType() == BrushType::Waypoint ||
       currentBrush_->getType() == BrushType::Creature ||
       currentBrush_->getType() == BrushType::Spawn ||
       currentBrush_->getType() == BrushType::Flag)) {
    if (!currentBrush_->canDraw(*map_, pos)) {
      return false;
    }
  }

  Services::Autoborder::PlacementIntent intent;
  intent.brush = currentBrush_;
  intent.context = createDrawContext(modifiers, specialAction);
  intent.mode = Services::Autoborder::PlacementMode::Draw;
  intent.positions = {pos};
  std::vector<Domain::Position> changedPositions;
  const auto plannedResult = Services::Autoborder::applyPlannedIntentWithHistory(
      autoborderEngine_, *map_, *historyManager_, intent, &changedPositions);
  if (plannedResult != Services::Autoborder::PlannedMutationResult::Unsupported) {
    if (plannedResult != Services::Autoborder::PlannedMutationResult::Applied) {
      return false;
    }
    paintedPositions_.insert(key);
    notifyTilesMutated(changedPositions);
    return true;
  }

  if (isSingleTileHistoryBrush(currentBrush_)) {
    historyManager_->recordTileBefore(pos, map_->getTile(pos));
  } else {
    historyManager_->recordTileAndNeighborsBefore(map_, pos);
  }
  std::optional<Domain::Position> oldHouseExitPos;
  if (currentBrush_ && currentBrush_->getType() == BrushType::HouseExit) {
    const uint32_t hid = houseExitBrush_.getHouseId();
    if (const auto *house = (hid != 0) ? map_->getHouse(hid) : nullptr;
        house && house->entry_position.x > 0 && house->entry_position.y > 0 &&
        house->entry_position != pos) {
      oldHouseExitPos = house->entry_position;
    }
  }
  recordSpecialBrushBefore(pos, false);
  const auto *beforeTile = map_->getTile(pos);
  const auto beforeSnap = beforeTile ? beforeTile->clone() : nullptr;
  const uint32_t revBefore = map_->getRevision();
  paintTileDirect(pos, modifiers, specialAction);
  const auto *afterTile = map_->getTile(pos);
  const bool mutated =
      (map_->getRevision() != revBefore) ||
      (beforeSnap == nullptr) != (afterTile == nullptr) ||
      (beforeSnap && afterTile && !beforeSnap->hasSameState(afterTile));
  const bool isTownPick =
      currentBrush_ && currentBrush_->getType() == BrushType::TownTemple &&
      townTempleBrush_.isPickMode();
  if (!mutated && !isTownPick && currentBrush_ &&
      (currentBrush_->getType() == BrushType::Door ||
       currentBrush_->getType() == BrushType::Flag ||
       currentBrush_->getType() == BrushType::Waypoint ||
       currentBrush_->getType() == BrushType::HouseExit)) {
    finishSpecialBrushAfter(false);
    return false;
  }
  paintedPositions_.insert(key);
  if (mutated) {
    if (oldHouseExitPos.has_value()) {
      notifyTilesMutated({*oldHouseExitPos, pos});
    } else {
      notifyTilesMutated({pos});
    }
  }
  finishSpecialBrushAfter(mutated);
  return mutated;
}

bool BrushController::paintRecordedPositions(
    std::span<const Domain::Position> positions, uint32_t modifiers,
    bool specialAction) {
  if (positions.empty() || !map_ || !historyManager_ || !currentBrush_) {
    return false;
  }

  std::vector<Domain::Position> deduped;
  deduped.reserve(positions.size());
  for (const auto &pos : positions) {
    if (!paintedPositions_.contains(std::make_tuple(pos.x, pos.y, pos.z))) {
      deduped.push_back(pos);
    }
  }
  if (deduped.empty()) {
    return false;
  }

  Services::Autoborder::PlacementIntent intent;
  intent.brush = currentBrush_;
  intent.context = createDrawContext(modifiers, specialAction);
  intent.mode = Services::Autoborder::PlacementMode::Draw;
  intent.positions = std::move(deduped);
  std::vector<Domain::Position> changedPositions;
  const auto plannedResult = Services::Autoborder::applyPlannedIntentWithHistory(
      autoborderEngine_, *map_, *historyManager_, intent, &changedPositions);
  if (plannedResult == Services::Autoborder::PlannedMutationResult::Applied) {
    for (const auto &pos : intent.positions) {
      paintedPositions_.insert(std::make_tuple(pos.x, pos.y, pos.z));
    }
    notifyTilesMutated(changedPositions);
    return true;
  }

  if (plannedResult == Services::Autoborder::PlannedMutationResult::Unsupported) {
    const bool singleTile = isSingleTileHistoryBrush(currentBrush_);
    const BrushType brushType = currentBrush_->getType();
    const bool guardCanDraw =
        brushType == BrushType::Flag || brushType == BrushType::House ||
        brushType == BrushType::Zone;
    auto *eraserBrush = dynamic_cast<EraserBrush *>(currentBrush_);
    std::vector<Domain::Position> appliedPositions;
    appliedPositions.reserve(intent.positions.size());
    for (const auto &pos : intent.positions) {
      if (eraserBrush) {
        auto *tile = map_->getTile(pos);
        if (!tile) {
          continue;
        }
        historyManager_->recordTileBefore(pos, tile);
        if (eraserBrush->applyErase(*tile, intent.context, false)) {
          map_->markChanged();
          paintedPositions_.insert(std::make_tuple(pos.x, pos.y, pos.z));
          appliedPositions.push_back(pos);
        }
        continue;
      }
      if (guardCanDraw && !currentBrush_->canDraw(*map_, pos)) {
        continue;
      }
      if (singleTile) {
        historyManager_->recordTileBefore(pos, map_->getTile(pos));
      } else {
        historyManager_->recordTileAndNeighborsBefore(map_, pos);
      }
      recordSpecialBrushBefore(pos, false);
      const auto *beforeTile = map_->getTile(pos);
      const auto beforeSnap = beforeTile ? beforeTile->clone() : nullptr;
      const uint32_t revBefore = map_->getRevision();
      paintTileDirect(pos, modifiers, specialAction);
      const auto *afterTile = map_->getTile(pos);
      const bool mutated =
          (map_->getRevision() != revBefore) ||
          (beforeSnap == nullptr) != (afterTile == nullptr) ||
          (beforeSnap && afterTile && !beforeSnap->hasSameState(afterTile));
      if (mutated) {
        paintedPositions_.insert(std::make_tuple(pos.x, pos.y, pos.z));
        appliedPositions.push_back(pos);
      }
    }
    notifyTilesMutated(appliedPositions);
    return !appliedPositions.empty();
  }

  return false;
}

} // namespace MapEditor::Brushes
