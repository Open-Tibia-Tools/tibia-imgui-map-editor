#include "OrganicBorderStroke.h"

#include "Brushes/BrushFloorBelowOps.h"
#include "Brushes/Types/BrushUtils.h"
#include "Brushes/WallHollowStroke.h"
#include "Domain/ChunkedMap.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/AutoborderExperimentalConfig.h"
#include "Services/Autoborder/AutoborderFootprintOps.h"
#include "Services/Autoborder/DualGridBorderPlanner.h"
#include "Services/Autoborder/PlannedMutation.h"
#include "Services/Autoborder/StructureBarrierFilter.h"
#include "Services/BrushSettingsService.h"
#include "Services/Preview/PreviewService.h"
#include <utility>

namespace MapEditor::Brushes {

bool OrganicBorderStroke::isBorderArtActive(
    const IBrush *activeBrush, const Services::BrushSettingsService *settings,
    uint32_t modifiers, bool eraseMode, bool geometricDragActive,
    bool ignoreGeometricDrag) noexcept {
  if (!activeBrush || !settings || eraseMode ||
      (!ignoreGeometricDrag && geometricDragActive)) {
    return false;
  }
  const auto &exp = settings->getExperimentalAutoborder();
  if (!exp.enable_border_art) {
    return false;
  }
  if (activeBrush->getType() == BrushType::Ground) {
    return !shouldDrawOnFloorBelow(activeBrush, settings, modifiers, eraseMode);
  }
  return Services::Autoborder::supportsDualGridBrush(activeBrush);
}

bool OrganicBorderStroke::isSmartAutoFeatherActive(
    const Domain::ChunkedMap *map, const IBrush *activeBrush,
    const Services::BrushSettingsService *settings, uint32_t modifiers,
    bool eraseMode, bool geometricDragActive) noexcept {
  if (eraseMode || geometricDragActive || !map || !activeBrush || !settings ||
      !settings->getAutoBorder()) {
    return false;
  }
  const BrushType type = activeBrush->getType();
  if (type != BrushType::Ground && type != BrushType::Carpet &&
      type != BrushType::Border) {
    return false;
  }
  if (type == BrushType::Ground &&
      shouldDrawOnFloorBelow(activeBrush, settings, modifiers, eraseMode)) {
    return false;
  }
  const auto &exp = settings->getExperimentalAutoborder();
  return exp.enable_edge_feathering && !exp.enable_border_art &&
         exp.edge_feathering_strength > 0.0f;
}

void OrganicBorderStroke::paintBorderArtClick(
    const Domain::Position &center, uint32_t modifiers,
    const Services::BrushSettingsService *settings,
    Services::Preview::PreviewService *previewService,
    const std::function<bool(const Domain::Position &, uint32_t)>
        &paintFootprint) {
  if (!settings || !paintFootprint) {
    return;
  }
  const bool applied = paintFootprint(center, modifiers);
  const auto &expCfg = settings->getExperimentalAutoborder();
  if (applied && expCfg.border_art_auto_reroll && previewService) {
    previewService->rerollSeed();
  }
}

void OrganicBorderStroke::continueBorderArtStroke(
    const Domain::Position &pos, uint32_t modifiers,
    const Services::BrushSettingsService *settings,
    Services::Preview::PreviewService *previewService,
    const std::function<bool(const Domain::Position &, uint32_t)>
        &paintFootprint) {
  if (stampCommitted_) {
    return;
  }
  stampCommitted_ = true;
  paintBorderArtClick(pos, modifiers, settings, previewService, paintFootprint);
}

void OrganicBorderStroke::continueSmartAutoFeatherStroke(
    const FeatherContext &ctx, std::span<const Domain::Position> linePositions,
    const Domain::Position &pos) {
  if (!ctx.map || !ctx.history || !ctx.activeBrush || !ctx.settings ||
      !ctx.autoborderEngine) {
    return;
  }
  if (ctx.activeBrush->getType() == BrushType::Ground &&
      (ctx.strokeModifiers & Modifiers::Alt) != 0 && ctx.altReplaceState &&
      !ctx.altReplaceState->active) {
    *ctx.altReplaceState =
        Types::captureAltGroundReplaceState(ctx.registry, ctx.map->getTile(pos));
    if (ctx.previewService) {
      ctx.previewService->setLatchedAltReplace(*ctx.altReplaceState);
    }
  }

  const auto &exp = ctx.settings->getExperimentalAutoborder();
  const bool protectWalls = ctx.settings->getProtectWalls();
  const bool protectMountains = ctx.settings->getProtectMountains();
  const uint32_t previewSeed =
      (ctx.previewService && ctx.previewService->getCurrentSeed().has_value())
          ? *ctx.previewService->getCurrentSeed()
          : 0u;
  const uint32_t featureSeed =
      Services::Autoborder::computeWorldStableFeatureSeed(ctx.activeBrush,
                                                          previewSeed);

  auto applyBatch = [&](std::vector<Domain::Position> tiles,
                        const Domain::Position &anchor) {
    if (tiles.empty()) {
      return;
    }
    Services::Autoborder::PlacementIntent intent;
    intent.brush = ctx.activeBrush;
    intent.context = ctx.baseDrawContext;
    intent.context.protectWalls = protectWalls;
    intent.context.protectMountains = protectMountains;
    intent.mode = Services::Autoborder::PlacementMode::Draw;
    intent.positions = std::move(tiles);
    intent.experimentalConfig = intent.context.experimentalConfig;
    intent.seed = previewSeed;
    intent.anchorPos = anchor;
    intent.skipFeathering = true;
    intent.skipStructureFilter = true;
    if (ctx.populateStrokeScope) {
      ctx.populateStrokeScope(intent);
    }

    std::vector<Domain::Position> changedPositions;
    const auto result = Services::Autoborder::applyPlannedIntentWithHistory(
        *ctx.autoborderEngine, *ctx.map, *ctx.history, intent,
        &changedPositions);
    if (result == Services::Autoborder::PlannedMutationResult::Applied) {
      for (const auto &p : intent.positions) {
        if (ctx.markPainted) {
          ctx.markPainted(p);
        }
      }
      if (ctx.onTilesMutated && !changedPositions.empty()) {
        ctx.onTilesMutated(changedPositions);
      }
    }
  };

  if (protectWalls && linePositions.size() > 1) {
    for (const auto &linePos : linePositions) {
      auto feathered = Services::Autoborder::applyOrganicFeathering(
          ctx.getBrushPositionsForCenter(linePos), featureSeed,
          exp.edge_feathering_strength, exp.edge_feathering_scale);
      feathered = Services::Autoborder::filterProtectedPositions(
          *ctx.map, ctx.activeBrush, linePos, feathered, ctx.baseDrawContext,
          protectWalls, protectMountains);
      std::vector<Domain::Position> fresh;
      fresh.reserve(feathered.size());
      for (const auto &p : feathered) {
        if (!ctx.isAlreadyPainted(p)) {
          fresh.push_back(p);
        }
      }
      applyBatch(std::move(fresh), linePos);
    }
    return;
  }

  std::vector<Domain::Position> uniqueFeathered;
  WallHollowPosSet localSeen;
  for (const auto &linePos : linePositions) {
    auto feathered = Services::Autoborder::applyOrganicFeathering(
        ctx.getBrushPositionsForCenter(linePos), featureSeed,
        exp.edge_feathering_strength, exp.edge_feathering_scale);
    if (protectWalls || protectMountains) {
      feathered = Services::Autoborder::filterProtectedPositions(
          *ctx.map, ctx.activeBrush, linePos, feathered, ctx.baseDrawContext,
          protectWalls, protectMountains);
    }
    for (const auto &p : feathered) {
      if (!ctx.isAlreadyPainted(p) && localSeen.insert(p).second) {
        uniqueFeathered.push_back(p);
      }
    }
  }
  applyBatch(std::move(uniqueFeathered), pos);
}

bool OrganicBorderStroke::isSeedSteppingActive(
    const IBrush *activeBrush,
    const Services::Preview::PreviewService *previewService,
    const Services::BrushSettingsService *settings) noexcept {
  if (!activeBrush || !previewService || !settings) {
    return false;
  }
  const BrushType type = activeBrush->getType();
  const auto &exp = settings->getExperimentalAutoborder();
  if (exp.enable_border_art) {
    if (type == BrushType::Ground) {
      return !shouldDrawOnFloorBelow(activeBrush, settings, 0, false);
    }
    return Services::Autoborder::supportsDualGridBrush(activeBrush);
  }
  return (type == BrushType::Ground || type == BrushType::Carpet ||
          type == BrushType::Border) &&
         settings->getAutoBorder() && exp.enable_edge_feathering &&
         exp.edge_feathering_strength > 0.0f &&
         !(type == BrushType::Ground &&
           shouldDrawOnFloorBelow(activeBrush, settings, 0, false));
}

bool OrganicBorderStroke::canStepPreviewSeedBack(
    const IBrush *activeBrush,
    const Services::Preview::PreviewService *previewService,
    const Services::BrushSettingsService *settings) noexcept {
  return isSeedSteppingActive(activeBrush, previewService, settings) &&
         previewService->canStepSeedBack();
}

bool OrganicBorderStroke::stepPreviewSeed(
    const IBrush *activeBrush,
    Services::Preview::PreviewService *previewService,
    const Services::BrushSettingsService *settings, int delta) {
  if (!isSeedSteppingActive(activeBrush, previewService, settings)) {
    return false;
  }
  (void)previewService->stepSeedHistory(delta);
  return true;
}

void OrganicBorderStroke::maybeRerollFeatheringSeed(
    const IBrush *activeBrush,
    Services::Preview::PreviewService *previewService,
    const Services::BrushSettingsService *settings, bool eraseMode,
    uint32_t modifiers) {
  if (!activeBrush || eraseMode || !previewService || !settings ||
      !settings->getAutoBorder()) {
    return;
  }
  const BrushType type = activeBrush->getType();
  const bool featherBrush = type == BrushType::Ground ||
                            type == BrushType::Carpet ||
                            type == BrushType::Border;
  if (!featherBrush ||
      (type == BrushType::Ground &&
       shouldDrawOnFloorBelow(activeBrush, settings, modifiers, false))) {
    return;
  }
  const auto &exp = settings->getExperimentalAutoborder();
  if (exp.enable_edge_feathering && exp.edge_feathering_strength > 0.0f &&
      exp.edge_feathering_auto_reroll && !exp.enable_border_art) {
    previewService->rerollSeed();
  }
}

} // namespace MapEditor::Brushes
