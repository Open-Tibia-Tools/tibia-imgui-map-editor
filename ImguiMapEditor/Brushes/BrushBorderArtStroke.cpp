#include "BrushController.h"

#include "BrushFloorBelowOps.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/AutoborderExperimentalConfig.h"
#include "Services/Autoborder/AutoborderFootprintOps.h"
#include "Services/Autoborder/DualGridBorderPlanner.h"
#include "Services/Autoborder/PlannedMutation.h"
#include "Services/Autoborder/StructureBarrierFilter.h"
#include "Services/BrushSettingsService.h"
#include "Services/Preview/PreviewService.h"
#include "Types/BrushUtils.h"
#include "Types/CarpetBrush.h"
#include <unordered_set>

namespace MapEditor::Brushes {

struct BrushController::BorderArtStrokeState {
  bool stampCommitted = false;
};

void BrushController::BorderArtStrokeDeleter::operator()(
    BorderArtStrokeState *ptr) const noexcept {
  delete ptr;
}

bool BrushController::isBorderArtActive(uint32_t modifiers, bool eraseMode,
                                        bool ignoreGeometricDrag) const noexcept {
  if (!currentBrush_ || !brushSettingsService_ || eraseMode ||
      (!ignoreGeometricDrag && geometricDragActive_)) {
    return false;
  }
  const auto &exp = brushSettingsService_->getExperimentalAutoborder();
  if (!exp.enable_border_art) {
    return false;
  }
  const BrushType type = currentBrush_->getType();
  if (type == BrushType::Ground) {
    return !shouldDrawOnFloorBelow(currentBrush_, brushSettingsService_,
                                   modifiers, eraseMode);
  }
  if (type == BrushType::Carpet) {
    const auto *cb = dynamic_cast<const CarpetBrush *>(currentBrush_);
    return cb != nullptr && Services::Autoborder::supportsDualGridCarpet(*cb);
  }
  return false;
}

bool BrushController::isSmartAutoFeatherActive(uint32_t modifiers,
                                               bool eraseMode) const noexcept {
  if (eraseMode || geometricDragActive_ || !map_ || !currentBrush_ ||
      !brushSettingsService_ || !brushSettingsService_->getAutoBorder()) {
    return false;
  }
  const BrushType type = currentBrush_->getType();
  if (type != BrushType::Ground && type != BrushType::Carpet) {
    return false;
  }
  if (type == BrushType::Ground &&
      shouldDrawOnFloorBelow(currentBrush_, brushSettingsService_, modifiers,
                             eraseMode)) {
    return false;
  }
  const auto &exp = brushSettingsService_->getExperimentalAutoborder();
  return exp.enable_edge_feathering && !exp.enable_border_art &&
         exp.edge_feathering_strength > 0.0f;
}

void BrushController::paintBorderArtClick(const Domain::Position &center,
                                          uint32_t modifiers) {
  if (!map_ || !historyManager_ || !currentBrush_ || !brushSettingsService_) {
    return;
  }
  const bool applied = paintRecordedPositions(
      getBrushPositionsForCenter(center), modifiers, false, center);
  const auto &expCfg = brushSettingsService_->getExperimentalAutoborder();
  if (applied && expCfg.border_art_auto_reroll && previewService_) {
    previewService_->rerollSeed();
  }
}

void BrushController::continueBorderArtStroke(const Domain::Position &pos) {
  if (!map_ || !historyManager_ || !currentBrush_ || !brushSettingsService_) {
    return;
  }
  if (borderArtStroke_ && borderArtStroke_->stampCommitted) {
    lastStrokePos_ = pos;
    return;
  }
  if (!borderArtStroke_) {
    borderArtStroke_.reset(new BorderArtStrokeState());
  }
  borderArtStroke_->stampCommitted = true;
  paintBorderArtClick(pos, strokeModifiers_);
  lastStrokePos_ = pos;
}

void BrushController::continueSmartAutoFeatherStroke(
    const Domain::Position &pos) {
  if (!map_ || !historyManager_ || !currentBrush_ || !brushSettingsService_) {
    return;
  }
  if (currentBrush_->getType() == BrushType::Ground &&
      (strokeModifiers_ & Modifiers::Alt) != 0 && !altReplaceState_.active) {
    altReplaceState_ =
        Types::captureAltGroundReplaceState(registry_, map_->getTile(pos));
    if (previewService_) {
      previewService_->setLatchedAltReplace(altReplaceState_);
    }
  }

  const auto &exp = brushSettingsService_->getExperimentalAutoborder();
  const bool protectWalls = brushSettingsService_->getProtectWalls();
  const bool protectMountains = brushSettingsService_->getProtectMountains();
  const uint32_t previewSeed =
      (previewService_ && previewService_->getCurrentSeed().has_value())
          ? *previewService_->getCurrentSeed()
          : 0u;
  const uint32_t featureSeed =
      Services::Autoborder::computeWorldStableFeatureSeed(currentBrush_,
                                                          previewSeed);
  const auto baseCtx = createDrawContext(strokeModifiers_, false);
  const auto linePositions = !lastStrokePos_.has_value()
                                 ? std::vector<Domain::Position>{pos}
                                 : getLinePositions(*lastStrokePos_, pos);

  auto applyBatch = [&](std::vector<Domain::Position> tiles,
                        const Domain::Position &anchor) {
    if (tiles.empty()) {
      return;
    }
    Services::Autoborder::PlacementIntent intent;
    intent.brush = currentBrush_;
    intent.context = baseCtx;
    intent.context.protectWalls = protectWalls;
    intent.context.protectMountains = protectMountains;
    intent.mode = Services::Autoborder::PlacementMode::Draw;
    intent.positions = std::move(tiles);
    intent.experimentalConfig = intent.context.experimentalConfig;
    intent.seed = previewSeed;
    intent.anchorPos = anchor;
    intent.skipFeathering = true;
    intent.skipStructureFilter = true;
    populateCarpetStackScope(intent);

    std::vector<Domain::Position> changedPositions;
    const auto result = Services::Autoborder::applyPlannedIntentWithHistory(
        autoborderEngine_, *map_, *historyManager_, intent, &changedPositions);
    if (result == Services::Autoborder::PlannedMutationResult::Applied) {
      // Only mark surviving feathered tiles as painted so overlapping drag
      // stamps fuse seamlessly instead of slicing into 1-tile strips.
      for (const auto &p : intent.positions) {
        paintedPositions_.insert(std::make_tuple(p.x, p.y, p.z));
      }
      notifyTilesMutated(changedPositions);
    }
  };

  if (protectWalls && linePositions.size() > 1) {
    for (const auto &linePos : linePositions) {
      auto feathered = Services::Autoborder::applyOrganicFeathering(
          getBrushPositionsForCenter(linePos), featureSeed,
          exp.edge_feathering_strength, exp.edge_feathering_scale);
      feathered = Services::Autoborder::filterProtectedPositions(
          *map_, currentBrush_, linePos, feathered, baseCtx, protectWalls,
          protectMountains);
      std::vector<Domain::Position> fresh;
      fresh.reserve(feathered.size());
      for (const auto &p : feathered) {
        if (!paintedPositions_.contains(std::make_tuple(p.x, p.y, p.z))) {
          fresh.push_back(p);
        }
      }
      applyBatch(std::move(fresh), linePos);
    }
    lastStrokePos_ = pos;
    return;
  }

  std::vector<Domain::Position> uniqueFeathered;
  std::unordered_set<std::tuple<int32_t, int32_t, int16_t>, PositionHash>
      localSeen;
  for (const auto &linePos : linePositions) {
    auto feathered = Services::Autoborder::applyOrganicFeathering(
        getBrushPositionsForCenter(linePos), featureSeed,
        exp.edge_feathering_strength, exp.edge_feathering_scale);
    if (protectWalls || protectMountains) {
      feathered = Services::Autoborder::filterProtectedPositions(
          *map_, currentBrush_, linePos, feathered, baseCtx, protectWalls,
          protectMountains);
    }
    for (const auto &p : feathered) {
      const auto key = std::make_tuple(p.x, p.y, p.z);
      if (!paintedPositions_.contains(key) && localSeen.insert(key).second) {
        uniqueFeathered.push_back(p);
      }
    }
  }
  applyBatch(std::move(uniqueFeathered), pos);
  lastStrokePos_ = pos;
}

void BrushController::resetBorderArtStrokeState() { borderArtStroke_.reset(); }

bool BrushController::isSeedSteppingActive() const noexcept {
  if (!currentBrush_ || !previewService_ || !brushSettingsService_) {
    return false;
  }
  const BrushType type = currentBrush_->getType();
  const auto &exp = brushSettingsService_->getExperimentalAutoborder();
  if (exp.enable_border_art) {
    if (type == BrushType::Ground) {
      return !shouldDrawOnFloorBelow(currentBrush_, brushSettingsService_, 0,
                                     false);
    }
    if (type == BrushType::Carpet) {
      const auto *cb = dynamic_cast<const CarpetBrush *>(currentBrush_);
      return cb != nullptr && Services::Autoborder::supportsDualGridCarpet(*cb);
    }
  }
  return (type == BrushType::Ground || type == BrushType::Carpet) &&
         brushSettingsService_->getAutoBorder() && exp.enable_edge_feathering &&
         exp.edge_feathering_strength > 0.0f &&
         !(type == BrushType::Ground &&
           shouldDrawOnFloorBelow(currentBrush_, brushSettingsService_, 0,
                                  false));
}

bool BrushController::canStepPreviewSeedBack() const noexcept {
  return isSeedSteppingActive() && previewService_->canStepSeedBack();
}

bool BrushController::stepPreviewSeed(int delta) {
  if (!isSeedSteppingActive()) {
    return false;
  }
  (void)previewService_->stepSeedHistory(delta);
  return true;
}

void BrushController::maybeRerollFeatheringSeed(bool eraseMode,
                                                uint32_t modifiers) {
  const BrushType type =
      currentBrush_ ? currentBrush_->getType() : BrushType::Raw;
  const bool featherBrush =
      type == BrushType::Ground || type == BrushType::Carpet;
  if (eraseMode || !previewService_ || !brushSettingsService_ ||
      !brushSettingsService_->getAutoBorder() || !featherBrush ||
      (type == BrushType::Ground &&
       shouldDrawOnFloorBelow(currentBrush_, brushSettingsService_, modifiers,
                              false))) {
    return;
  }
  const auto &exp = brushSettingsService_->getExperimentalAutoborder();
  if (exp.enable_edge_feathering && exp.edge_feathering_strength > 0.0f &&
      exp.edge_feathering_auto_reroll && !exp.enable_border_art) {
    previewService_->rerollSeed();
  }
}

} // namespace MapEditor::Brushes
