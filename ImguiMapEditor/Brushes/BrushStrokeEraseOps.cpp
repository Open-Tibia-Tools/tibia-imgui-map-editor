#include "BrushController.h"
#include "Domain/Tile.h"
#include "Domain/TilePrunePolicy.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/PlannedMutation.h"
#include "Services/BrushSettingsService.h"
#include "Services/Preview/PreviewService.h"
#include "Types/DoorBrush.h"
#include "Types/EraserBrush.h"
#include <tuple>
#include <unordered_set>
#include <vector>

namespace MapEditor::Brushes {

namespace {

bool allowsVoidUndraw(BrushType type) noexcept {
  return type == BrushType::Zone || type == BrushType::Waypoint;
}

bool hasVoidUndrawTarget(const Domain::ChunkedMap &map, BrushType type,
                         const Domain::Position &pos) noexcept {
  if (type == BrushType::Zone) {
    const auto *store = map.getZoneStore();
    return store && store->hasDataAt(pos);
  }
  if (type == BrushType::Waypoint) {
    return map.getWaypointAt(pos) != nullptr;
  }
  return false;
}

void appendNeighborhood3x3(const Domain::Position &pos,
                           std::vector<Domain::Position> &out) {
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      out.emplace_back(pos.x + dx, pos.y + dy, pos.z);
    }
  }
}

} // namespace

bool BrushController::applyDirectEraseTile(
    const Domain::Position &pos, const DrawContext &ctx,
    std::vector<Domain::Position> &outDirty) {
  if (!map_ || !historyManager_ || !currentBrush_) {
    return false;
  }

  const BrushType brushType = currentBrush_->getType();
  auto *tile = map_->getTile(pos);
  if (!tile) {
    if (!allowsVoidUndraw(brushType) ||
        !hasVoidUndrawTarget(*map_, brushType, pos)) {
      return false;
    }
    recordSpecialBrushBefore(pos, true);
    const uint32_t revBefore = map_->getRevision();
    Domain::Tile voidTile(pos);
    currentBrush_->undraw(*map_, &voidTile, ctx);
    if (map_->getRevision() != revBefore) {
      paintedPositions_.insert(std::make_tuple(pos.x, pos.y, pos.z));
      outDirty.push_back(pos);
      return true;
    }
    return false;
  }

  if (const auto *doorBrush = dynamic_cast<const DoorBrush *>(currentBrush_);
      doorBrush && !doorBrush->canUndraw(*map_, pos)) {
    return false;
  }

  if (isSingleTileHistoryBrush(currentBrush_)) {
    historyManager_->recordTileBefore(pos, tile);
  } else {
    historyManager_->recordTileAndNeighborsBefore(map_, pos);
  }
  recordSpecialBrushBefore(pos, true);

  if (auto *eraserBrush = dynamic_cast<EraserBrush *>(currentBrush_)) {
    if (!eraserBrush->applyErase(*tile, ctx, true)) {
      return false;
    }
    if (Domain::canPruneEmptyTile(*map_, *tile)) {
      map_->removeTile(pos);
    }
    map_->markChanged();
    paintedPositions_.insert(std::make_tuple(pos.x, pos.y, pos.z));
    outDirty.push_back(pos);
    return true;
  }

  const auto beforeSnap = tile->clone();
  const uint32_t revBefore = map_->getRevision();
  currentBrush_->undraw(*map_, tile, ctx);
  const auto *afterTile = map_->getTile(pos);
  const bool tileChanged = (map_->getRevision() != revBefore) ||
                           (afterTile == nullptr) ||
                           !beforeSnap->hasSameState(afterTile);
  if (!tileChanged) {
    return false;
  }

  if (afterTile && Domain::canPruneEmptyTile(*map_, *afterTile)) {
    map_->removeTile(pos);
  }
  paintedPositions_.insert(std::make_tuple(pos.x, pos.y, pos.z));
  if (brushType == BrushType::Door) {
    appendNeighborhood3x3(pos, outDirty);
  } else {
    outDirty.push_back(pos);
  }
  return true;
}

void BrushController::eraseRecordedPosition(const Domain::Position &pos) {
  if (!map_ || !historyManager_ || !currentBrush_) {
    return;
  }

  const auto key = std::make_tuple(pos.x, pos.y, pos.z);
  if (paintedPositions_.contains(key)) {
    return;
  }

  Services::Autoborder::PlacementIntent intent;
  intent.brush = currentBrush_;
  intent.context = createDrawContext(strokeModifiers_);
  intent.mode = Services::Autoborder::PlacementMode::Erase;
  intent.positions = {pos};
  intent.experimentalConfig = intent.context.experimentalConfig;
  intent.seed = (previewService_ && previewService_->getCurrentSeed().has_value())
                    ? *previewService_->getCurrentSeed()
                    : 0u;
  std::vector<Domain::Position> changedPositions;
  const auto plannedResult = Services::Autoborder::applyPlannedIntentWithHistory(
      autoborderEngine_, *map_, *historyManager_, intent, &changedPositions);
  if (plannedResult !=
      Services::Autoborder::PlannedMutationResult::Unsupported) {
    if (plannedResult != Services::Autoborder::PlannedMutationResult::Applied) {
      return;
    }
    paintedPositions_.insert(key);
    notifyTilesMutated(changedPositions);
    return;
  }

  std::vector<Domain::Position> dirty;
  if (applyDirectEraseTile(pos, intent.context, dirty)) {
    notifyTilesMutated(dirty);
  }
}

bool BrushController::eraseRecordedPositions(
    std::span<const Domain::Position> positions) {
  if (positions.empty() || !map_ || !historyManager_ || !currentBrush_) {
    return false;
  }

  std::vector<Domain::Position> deduped;
  deduped.reserve(positions.size());
  std::unordered_set<std::tuple<int32_t, int32_t, int16_t>, PositionHash>
      localSeen;
  for (const auto &pos : positions) {
    const auto key = std::make_tuple(pos.x, pos.y, pos.z);
    if (!paintedPositions_.contains(key) && localSeen.insert(key).second) {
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
  intent.experimentalConfig = intent.context.experimentalConfig;
  intent.seed = (previewService_ && previewService_->getCurrentSeed().has_value())
                    ? *previewService_->getCurrentSeed()
                    : 0u;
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

  if (plannedResult ==
      Services::Autoborder::PlannedMutationResult::Unsupported) {
    std::vector<Domain::Position> mutated;
    mutated.reserve(intent.positions.size());
    for (const auto &pos : intent.positions) {
      applyDirectEraseTile(pos, intent.context, mutated);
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

} // namespace MapEditor::Brushes
