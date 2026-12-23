#include "BrushController.h"
#include "BrushDragShapes.h"
#include "BrushFloorBelowOps.h"
#include "BrushRegistry.h"
#include "Domain/TilePrunePolicy.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/PlannedMutation.h"
#include "Services/Autoborder/StructureBarrierFilter.h"
#include "Services/BrushSettingsService.h"
#include "Services/Preview/PreviewService.h"
#include "Types/DoodadBrush.h"
#include "Types/DoodadPlacementPlanner.h"
#include "Types/DoorBrush.h"
#include "Types/EraserBrush.h"
#include "Types/GroundBrush.h"
#include "Types/WallBrush.h"
#include "Utils/HashUtils.h"
#include <algorithm>
#include <random>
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
  resetBorderArtStrokeState();

  historyManager_->beginOperation(
      (eraseMode ? "Erase: " : "Brush: ") + currentBrushName_,
      eraseMode ? Domain::History::ActionType::Delete
                : Domain::History::ActionType::Draw,
      nullptr);

  strokeActive_ = true;
  strokeEraseMode_ = eraseMode;
  strokeModifiers_ = modifiers;
  geometricDragActive_ = false;
  geometricDragActive_ =
      ((modifiers & Modifiers::Shift) != 0) &&
      supportsGeometricDrag(currentBrush_) &&
      !isBorderArtActive(modifiers, eraseMode) &&
      !shouldDrawOnFloorBelow(currentBrush_, brushSettingsService_, modifiers,
                              eraseMode);
  geometricDragStart_.reset();
  geometricDragCurrent_.reset();
  spawnDragStart_.reset();
  spawnDragCurrent_.reset();
  paintedPositions_.clear();
  visitedStrokeCenters_.clear();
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
  ctx.forcePlace =
      (currentBrush_ && currentBrush_->getType() == BrushType::OptionalBorder)
          ? ((modifiers & Modifiers::Alt) != 0u)
          : Modifiers::isForcePlace(modifiers);
  ctx.brushSettings = brushSettingsService_;
  ctx.clientData = clientData_;
  ctx.brushRegistry = registry_;
  ctx.ownerBrushId =
      registry_ ? registry_->getBrushId(currentBrush_) : InvalidBrushId;
  ctx.altReplace = &altReplaceState_;
  ctx.experimentalConfig =
      brushSettingsService_ ? &brushSettingsService_->getExperimentalAutoborder()
                            : nullptr;
  ctx.activeStrokeBrush = currentBrush_;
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

  const bool existedBefore = (map_->getTile(pos) != nullptr);
  Domain::Tile *tile = map_->getOrCreateTile(pos);
  if (!tile)
    return;

  const auto ctx = createDrawContext(modifiers, specialAction);
  currentBrush_->draw(*map_, tile, ctx);
  if (!existedBefore) {
    if (const auto *created = map_->getTile(pos);
        created && Domain::canPruneEmptyTile(*map_, *created)) {
      map_->removeTile(pos);
    }
  }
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

    const auto allOffsets = brushSettingsService_->getBrushOffsets(false);
    int minDx = allOffsets.front().first, maxDx = minDx;
    int minDy = allOffsets.front().second, maxDy = minDy;
    for (const auto &[ox, oy] : allOffsets) {
      minDx = std::min(minDx, ox); maxDx = std::max(maxDx, ox);
      minDy = std::min(minDy, oy); maxDy = std::max(maxDy, oy);
    }
    const size_t w = static_cast<size_t>(maxDx - minDx + 1);
    const size_t h = static_cast<size_t>(maxDy - minDy + 1);
    std::vector<uint8_t> mask(w * h, 0u);
    for (const auto &[ox, oy] : allOffsets) {
      mask[static_cast<size_t>(oy - minDy) * w + static_cast<size_t>(ox - minDx)] = 1u;
    }
    auto hasOffset = [&](int dx, int dy) noexcept -> bool {
      if (dx < minDx || dx > maxDx || dy < minDy || dy > maxDy) return false;
      return mask[static_cast<size_t>(dy - minDy) * w + static_cast<size_t>(dx - minDx)] != 0u;
    };
    std::vector<Domain::Position> perimeterPositions;
    perimeterPositions.reserve(allOffsets.size());
    for (const auto &[dx, dy] : allOffsets) {
      if (!hasOffset(dx - 1, dy) || !hasOffset(dx + 1, dy) ||
          !hasOffset(dx, dy - 1) || !hasOffset(dx, dy + 1)) {
        perimeterPositions.emplace_back(center.x + dx, center.y + dy, center.z);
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
  intent.experimentalConfig = intent.context.experimentalConfig;
  intent.seed = (previewService_ && previewService_->getCurrentSeed().has_value())
                    ? *previewService_->getCurrentSeed()
                    : 0u;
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
    bool specialAction, std::optional<Domain::Position> anchorPos) {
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
  if (brushSettingsService_) {
    intent.context.protectWalls = brushSettingsService_->getProtectWalls();
    intent.context.protectMountains = brushSettingsService_->getProtectMountains();
  }
  intent.mode = Services::Autoborder::PlacementMode::Draw;
  intent.positions = std::move(deduped);
  intent.experimentalConfig = intent.context.experimentalConfig;
  intent.seed = (previewService_ && previewService_->getCurrentSeed().has_value())
                    ? *previewService_->getCurrentSeed()
                    : 0u;
  intent.anchorPos = anchorPos;
  const BrushType brushType = currentBrush_->getType();
  const bool preFilterStructure =
      (brushType == BrushType::Ground || brushType == BrushType::Carpet) &&
      (intent.context.protectWalls || intent.context.protectMountains) &&
      !isBorderArtActive(modifiers, false) &&
      !isSmartAutoFeatherActive(modifiers, false);
  if (preFilterStructure) {
    int32_t minX = intent.positions.front().x, maxX = minX;
    int32_t minY = intent.positions.front().y, maxY = minY;
    for (const auto &p : intent.positions) {
      minX = std::min(minX, p.x); maxX = std::max(maxX, p.x);
      minY = std::min(minY, p.y); maxY = std::max(maxY, p.y);
    }
    const Domain::Position anchor = anchorPos.value_or(
        Domain::Position{minX + (maxX - minX) / 2, minY + (maxY - minY) / 2, intent.positions.front().z});
    intent.anchorPos = anchor;
    intent.positions = Services::Autoborder::filterProtectedPositions(
        *map_, currentBrush_, anchor, intent.positions, intent.context,
        intent.context.protectWalls, intent.context.protectMountains);
    if (intent.positions.empty()) return false;
    intent.skipStructureFilter = true;
  }
  std::vector<Domain::Position> changedPositions;
  const auto plannedResult = Services::Autoborder::applyPlannedIntentWithHistory(
      autoborderEngine_, *map_, *historyManager_, intent, &changedPositions);
  if (plannedResult == Services::Autoborder::PlannedMutationResult::Applied) {
    for (const auto &pos : intent.positions)
      paintedPositions_.insert(std::make_tuple(pos.x, pos.y, pos.z));
    notifyTilesMutated(changedPositions);
    return true;
  }

  if (plannedResult == Services::Autoborder::PlannedMutationResult::Unsupported) {
    const bool singleTile = isSingleTileHistoryBrush(currentBrush_);
    auto *eraserBrush = dynamic_cast<EraserBrush *>(currentBrush_);
    uint32_t seed = intent.seed != 0u ? intent.seed : Utils::kFnvOffsetBasis;
    Utils::mixSeed(seed, currentBrush_->getName());
    Utils::mixSeed(seed, static_cast<uint32_t>(brushType));
    Utils::mixSeed(seed, modifiers);
    for (const auto &pos : intent.positions) {
      Utils::mixSeed(seed, static_cast<uint32_t>(pos.x));
      Utils::mixSeed(seed, static_cast<uint32_t>(pos.y));
      Utils::mixSeed(seed, static_cast<uint32_t>(pos.z));
    }
    std::mt19937 localRng(seed);
    intent.context.rng = &localRng;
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
      if (!currentBrush_->canDraw(*map_, pos)) {
        continue;
      }
      if (singleTile) {
        historyManager_->recordTileBefore(pos, map_->getTile(pos));
      } else {
        historyManager_->recordTileAndNeighborsBefore(map_, pos);
      }
      recordSpecialBrushBefore(pos, false);
      const auto *beforeTile = map_->getTile(pos);
      const bool existedBefore = (beforeTile != nullptr);
      const auto beforeSnap = beforeTile ? beforeTile->clone() : nullptr;
      const uint32_t revBefore = map_->getRevision();
      if (Domain::Tile *tile = map_->getOrCreateTile(pos)) {
        currentBrush_->draw(*map_, tile, intent.context);
        if (!existedBefore) {
          if (const auto *created = map_->getTile(pos);
              created && Domain::canPruneEmptyTile(*map_, *created)) {
            map_->removeTile(pos);
          }
        }
      }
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
