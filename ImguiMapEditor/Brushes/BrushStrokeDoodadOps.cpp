#include "BrushController.h"
#include "Brushes/Behaviors/WeightedSelection.h"
#include "Brushes/BrushRegistry.h"
#include "Services/BrushSettingsService.h"
#include "Services/Preview/DoodadBrushPreviewProvider.h"
#include "Services/Preview/PreviewService.h"
#include "Types/DoodadBrush.h"
#include "Types/DoodadPlacementPlanner.h"
#include <algorithm>
#include <random>

namespace MapEditor::Brushes {

namespace {

uint32_t rollFreshNonce(std::mt19937 &rng, uint32_t previousNonce) {
  uint32_t next = rng();
  if (next == previousNonce) {
    next = previousNonce ^ 0x9E3779B9u;
    if (next == 0) {
      next = 1337u;
    }
  }
  return next;
}

bool isDoodadScatterMode(const DoodadBrush &brush,
                         const Services::BrushSettingsService *settings) {
  return !brush.isOneSize() && settings &&
         settings->getBrushOffsets().size() > 1;
}

void syncDoodadProviderSeed(Services::Preview::PreviewService *previewService,
                            const DoodadBrush *brush,
                            const DoodadSeedEntry &entry) {
  if (!previewService || !brush) {
    return;
  }
  if (auto *provider =
          dynamic_cast<Services::Preview::DoodadBrushPreviewProvider *>(
              previewService->getProvider())) {
    provider->setSeedState(entry.nonce, entry.variation);
  } else {
    previewService->invalidate();
  }
}

} // namespace

void BrushController::updateStrokeModifiers(uint32_t modifiers) {
  if (!strokeActive_ || !currentBrush_) {
    return;
  }
  if (getActionFamily() == BrushActionFamily::DoodadLike) {
    strokeModifiers_ = modifiers;
  }
}

void BrushController::rerollDoodadPreview() {
  auto *doodadBrush = dynamic_cast<DoodadBrush *>(currentBrush_);
  if (!doodadBrush) {
    return;
  }

  auto &hist = seedHistoryFor(doodadBrush);
  hist.ensureInitialized(1337u, static_cast<size_t>(std::max(0, variation_)));

  std::mt19937 fallbackRng{std::random_device{}()};
  std::mt19937 &rng = registry_ ? registry_->getRng() : fallbackRng;

  size_t nextVar = hist.current().variation;
  if (!isDoodadScatterMode(*doodadBrush, brushSettingsService_)) {
    if (const auto weighted = doodadBrush->selectWeightedVariantIndex(rng)) {
      nextVar = *weighted;
    }
  }

  const uint32_t nextNonce = rollFreshNonce(rng, hist.current().nonce);
  const DoodadSeedEntry entry{.nonce = nextNonce, .variation = nextVar};
  hist.push(entry);

  variation_ = static_cast<int>(nextVar);
  doodadBrush->setVariation(nextVar);
  syncDoodadProviderSeed(previewService_, doodadBrush, entry);
}

void BrushController::cycleDoodadBrushVariation(int delta) {
  auto *doodadBrush = dynamic_cast<DoodadBrush *>(currentBrush_);
  if (!doodadBrush || delta == 0) {
    return;
  }

  auto &hist = seedHistoryFor(doodadBrush);
  hist.ensureInitialized(1337u, static_cast<size_t>(std::max(0, variation_)));
  DoodadSeedEntry nextEntry = hist.current();

  if (isDoodadScatterMode(*doodadBrush, brushSettingsService_)) {
    if (delta < 0) {
      if (hist.canStepBack()) {
        nextEntry = hist.stepBack();
      }
    } else if (hist.canStepForward()) {
      nextEntry = hist.stepForward();
    } else {
      std::mt19937 fallbackRng{std::random_device{}()};
      std::mt19937 &rng = registry_ ? registry_->getRng() : fallbackRng;
      const uint32_t nextNonce = rollFreshNonce(rng, hist.current().nonce);
      nextEntry = {.nonce = nextNonce, .variation = hist.current().variation};
      hist.push(nextEntry);
    }
  } else {
    const size_t total = doodadBrush->getTotalVariants();
    if (delta < 0) {
      if (hist.canStepBack()) {
        nextEntry = hist.stepBack();
      } else if (total > 0) {
        const size_t nextVar = (hist.current().variation % total + total - 1) % total;
        nextEntry = {.nonce = hist.current().nonce, .variation = nextVar};
        hist.prepend(nextEntry);
      }
    } else if (hist.canStepForward()) {
      nextEntry = hist.stepForward();
    } else {
      const size_t nextVar = total > 0
                                 ? ((hist.current().variation + 1) % total)
                                 : (hist.current().variation + 1);
      nextEntry = {.nonce = hist.current().nonce, .variation = nextVar};
      hist.push(nextEntry);
    }
  }

  variation_ = static_cast<int>(nextEntry.variation);
  doodadBrush->setVariation(nextEntry.variation);
  syncDoodadProviderSeed(previewService_, doodadBrush, nextEntry);
}

void BrushController::cycleDoodadVariantInPlace(int delta) {
  auto *doodadBrush = dynamic_cast<DoodadBrush *>(currentBrush_);
  if (!doodadBrush || delta == 0) {
    return;
  }

  auto &hist = seedHistoryFor(doodadBrush);
  hist.ensureInitialized(1337u, static_cast<size_t>(std::max(0, variation_)));
  const bool isScatter = isDoodadScatterMode(*doodadBrush, brushSettingsService_);
  const size_t count = isScatter ? doodadBrush->getScatterVariantCount()
                                 : doodadBrush->getTotalVariants();
  if (count <= 1) {
    return;
  }

  const size_t cur = hist.current().variation % count;
  const int step = delta % static_cast<int>(count);
  const size_t offset =
      static_cast<size_t>(step >= 0 ? step : static_cast<int>(count) + step);
  const size_t nextVar = (cur + offset) % count;
  hist.setCurrentVariation(nextVar);
  variation_ = static_cast<int>(nextVar);
  doodadBrush->setVariation(nextVar);
  syncDoodadProviderSeed(previewService_, doodadBrush, hist.current());
}

void BrushController::continueDoodadLikeStroke(const Domain::Position &pos) {
  if (!currentBrush_->isDraggable() && !strokeEraseMode_ &&
      lastStrokePos_.has_value()) {
    return;
  }

  auto dispatchAt = [&](const Domain::Position &p) {
    const auto key = std::make_tuple(p.x, p.y, p.z);
    if (!visitedStrokeCenters_.insert(key).second) {
      return;
    }
    if (strokeEraseMode_) {
      eraseDoodadRecordedPosition(p, strokeModifiers_);
    } else {
      paintDoodadRecordedPosition(p, strokeModifiers_);
    }
  };

  if (!lastStrokePos_.has_value()) {
    dispatchAt(pos);
    lastStrokePos_ = pos;
    return;
  }

  for (const auto &linePos : getLinePositions(lastStrokePos_.value(), pos)) {
    if (linePos == lastStrokePos_.value()) {
      continue;
    }
    dispatchAt(linePos);
  }

  lastStrokePos_ = pos;
}

void BrushController::paintDoodadRecordedPosition(const Domain::Position &pos,
                                                  uint32_t modifiers) {
  if (!map_ || !historyManager_) return;
  auto *doodadBrush = dynamic_cast<DoodadBrush *>(currentBrush_);
  if (!doodadBrush) {
    paintRecordedPosition(pos, modifiers);
    return;
  }
  const bool forcePlace = Modifiers::isForcePlace(modifiers);
  auto seed = previewService_ ? previewService_->getCurrentSeed() : std::nullopt;
  if (!seed) {
    seed = DoodadPlacementPlanner::buildSeed(
        *doodadBrush, pos, brushSettingsService_,
        static_cast<size_t>(variation_), forcePlace);
  }
  const auto plan = doodadBrush->buildPlacementPlan(
      pos, brushSettingsService_, static_cast<size_t>(variation_), map_,
      forcePlace, *seed);
  if (plan.layout.empty()) {
    return;
  }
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
    rerollDoodadPreview();
  }
}

void BrushController::eraseDoodadRecordedPosition(const Domain::Position &pos,
                                                  uint32_t modifiers) {
  if (!map_ || !historyManager_) return;
  auto *doodadBrush = dynamic_cast<DoodadBrush *>(currentBrush_);
  if (!doodadBrush) {
    eraseRecordedPosition(pos);
    return;
  }
  const DoodadBrush::EraseOptions eraseOptions{
      .matchingBrushOnly =
          brushSettingsService_ && brushSettingsService_->getDoodadBrushEraseLike(),
      .preserveComplexItems =
          !brushSettingsService_ || brushSettingsService_->getEraserLeaveUniqueItems()};
  const bool forcePlace = Modifiers::isForcePlace(modifiers);
  auto seed = previewService_ ? previewService_->getCurrentSeed() : std::nullopt;
  if (!seed) {
    seed = DoodadPlacementPlanner::buildSeed(
        *doodadBrush, pos, brushSettingsService_,
        static_cast<size_t>(variation_), forcePlace);
  }
  const auto plan = doodadBrush->buildErasePlan(
      pos, brushSettingsService_, static_cast<size_t>(variation_), map_,
      forcePlace, *seed, eraseOptions);
  if (plan.positions.empty()) {
    return;
  }
  for (const auto &ap : plan.affectedPositions) {
    historyManager_->recordTileBefore(ap, map_->getTile(ap));
  }
  const bool autoBorder =
      !brushSettingsService_ || brushSettingsService_->getAutoBorder();
  if (doodadBrush->applyErasePlan(*map_, plan, eraseOptions, autoBorder)) {
    paintedPositions_.insert(std::make_tuple(pos.x, pos.y, pos.z));
    for (const auto &ap : plan.positions) {
      paintedPositions_.insert(std::make_tuple(ap.x, ap.y, ap.z));
    }
    notifyTilesMutated(plan.affectedPositions);
  }
}

} // namespace MapEditor::Brushes
