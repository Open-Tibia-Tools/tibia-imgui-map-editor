#include "BrushTileExecutor.h"

#include "Brushes/BrushFloorBelowOps.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushSelectionState.h"
#include "Brushes/BuiltinBrushSet.h"
#include "Brushes/OrganicBorderStroke.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/DoodadPlacementPlanner.h"
#include "Brushes/Types/DoorBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/House.h"
#include "Domain/Tile.h"
#include "Domain/TilePrunePolicy.h"
#include "Services/Autoborder/PlannedMutation.h"
#include "Services/Autoborder/StructureBarrierFilter.h"
#include "Services/BrushSettingsService.h"
#include "Services/Preview/PreviewService.h"
#include "Utils/HashUtils.h"
#include <algorithm>
#include <array>
#include <random>
#include <utility>

namespace MapEditor::Brushes {

namespace {

void appendNeighborhood3x3(const Domain::Position &pos,
                           std::vector<Domain::Position> &out) {
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      out.emplace_back(pos.x + dx, pos.y + dy, pos.z);
    }
  }
}

void recordBeforeForTraits(Domain::History::HistoryManager &history,
                           Domain::ChunkedMap &map, const BrushTraits &traits,
                           BrushType brushType, bool autoBorderEnabled,
                           const Domain::Position &pos) {
  const bool singleTileOnly =
      traits.singleTileHistory ||
      (!autoBorderEnabled && brushType != BrushType::Door);
  if (singleTileOnly) {
    history.recordTileBefore(pos, map.getTile(pos));
  } else {
    history.recordTileAndNeighborsBefore(&map, pos);
  }
}

void pruneIfEmpty(Domain::ChunkedMap &map, const Domain::Position &pos) {
  if (const auto *tile = map.getTile(pos);
      tile && Domain::canPruneEmptyTile(map, *tile)) {
    map.removeTile(pos);
  }
}

void recordAffectedBefore(Domain::History::HistoryManager &history,
                          Domain::ChunkedMap &map,
                          std::span<const Domain::Position> positions) {
  for (const auto &ap : positions) {
    history.recordTileBefore(ap, map.getTile(ap));
  }
}

} // namespace

BrushTileExecutor::BrushTileExecutor(
    BuiltinBrushSet &builtins, BrushSelectionState &selection,
    Domain::ChunkTileMask &paintedMask,
    DrawContext::AltGroundReplaceState &altReplaceState,
    const NotifyCallback &onTilesMutated,
    const StrokeFlags &strokeFlags) noexcept
    : builtins_(builtins), selection_(selection),
      paintedMask_(paintedMask), altReplaceState_(altReplaceState),
      onTilesMutated_(onTilesMutated), stroke_(strokeFlags) {}

void BrushTileExecutor::bindContext(
    Domain::ChunkedMap *map, Domain::History::HistoryManager *history,
    Services::ClientDataService *clientData) noexcept {
  if (map_ != map) {
    autoborderScratch_.clearScratchMap();
  }
  map_ = map;
  history_ = history;
  clientData_ = clientData;
}

void BrushTileExecutor::notifyMutated(
    const std::vector<Domain::Position> &positions,
    std::span<const Domain::Position> newlyPainted) const {
  if (stroke_.active && !positions.empty()) {
    if (auto *ps = selection_.getPreviewService()) {
      ps->getActiveStrokeTracker().onTilesMutated(positions, newlyPainted);
    }
  }
  if (onTilesMutated_ && !positions.empty()) onTilesMutated_(positions);
}

std::vector<Domain::Position> BrushTileExecutor::dedupFreshPositions(
    std::span<const Domain::Position> positions) const {
  std::vector<Domain::Position> deduped;
  deduped.reserve(positions.size());
  Domain::ChunkTileMask localSeen;
  for (const auto &pos : positions) {
    if (!paintedMask_.contains(pos) && localSeen.set(pos)) {
      deduped.push_back(pos);
    }
  }
  return deduped;
}

Services::Autoborder::PlannedMutationResult
BrushTileExecutor::tryApplyPlannedIntent(
    Services::Autoborder::PlacementIntent &intent) {
  std::vector<Domain::Position> changedPositions;
  const auto result = Services::Autoborder::applyPlannedIntentWithHistory(
      autoborderEngine_, *map_, *history_, intent, autoborderScratch_,
      &changedPositions);
  if (result == Services::Autoborder::PlannedMutationResult::Applied) {
    for (const auto &p : intent.positions) (void)paintedMask_.set(p);
    notifyMutated(changedPositions, intent.positions);
  }
  return result;
}

uint32_t BrushTileExecutor::resolveDoodadSeed(const DoodadBrush &brush,
                                              const Domain::Position &pos,
                                              bool forcePlace) const {
  if (const auto *ps = selection_.getPreviewService();
      ps && ps->getCurrentSeed().has_value()) {
    return *ps->getCurrentSeed();
  }
  return DoodadPlacementPlanner::buildSeed(
      brush, pos, selection_.getBrushSettingsService(),
      static_cast<size_t>(selection_.getVariation()), forcePlace);
}

Services::Autoborder::PlacementIntent BrushTileExecutor::makePlacementIntent(
    Services::Autoborder::PlacementMode mode,
    std::vector<Domain::Position> positions, uint32_t modifiers,
    bool specialAction) const {
  const auto *ps = selection_.getPreviewService();
  Services::Autoborder::PlacementIntent intent;
  intent.brush = selection_.activeBrush();
  intent.context = createDrawContext(modifiers, specialAction);
  intent.mode = mode;
  intent.positions = std::move(positions);
  intent.experimentalConfig = intent.context.experimentalConfig;
  intent.seed =
      (ps && ps->getCurrentSeed().has_value()) ? *ps->getCurrentSeed() : 0u;
  return intent;
}

DrawContext BrushTileExecutor::createDrawContext(uint32_t modifiers,
                                                 bool specialAction) const {
  IBrush *brush = selection_.activeBrush();
  auto *settings = selection_.getBrushSettingsService();
  auto *registry = selection_.getRegistry();
  DrawContext ctx;
  ctx.variation = selection_.getVariation();
  ctx.modifiers = modifiers;
  ctx.isDragging = stroke_.active;
  ctx.specialAction = specialAction;
  ctx.forcePlace = (brush && brush->getType() == BrushType::OptionalBorder)
                       ? ((modifiers & Modifiers::Alt) != 0u)
                       : Modifiers::isForcePlace(modifiers);
  ctx.brushSettings = settings;
  ctx.clientData = clientData_;
  ctx.brushRegistry = registry;
  ctx.ownerBrushId = registry ? registry->getBrushId(brush) : InvalidBrushId;
  ctx.altReplace = &altReplaceState_;
  ctx.experimentalConfig =
      settings ? &settings->getExperimentalAutoborder() : nullptr;
  ctx.activeStrokeBrush = brush;
  return ctx;
}

uint32_t BrushTileExecutor::buildDirectDrawSeed(
    const Services::Autoborder::PlacementIntent &intent) const noexcept {
  uint32_t seed = intent.seed != 0u ? intent.seed : Utils::kFnvOffsetBasis;
  if (const IBrush *brush = selection_.activeBrush()) {
    Utils::mixSeed(seed, brush->getName());
    Utils::mixSeed(seed, static_cast<uint32_t>(brush->getType()));
  }
  Utils::mixSeed(seed, intent.context.modifiers);
  for (const auto &pos : intent.positions) {
    Utils::mixSeed(seed, static_cast<uint32_t>(pos.x));
    Utils::mixSeed(seed, static_cast<uint32_t>(pos.y));
    Utils::mixSeed(seed, static_cast<uint32_t>(pos.z));
  }
  return seed;
}

void BrushTileExecutor::populateStrokeScope(
    Services::Autoborder::PlacementIntent &intent) const {
  if (!intent.brush ||
      intent.mode != Services::Autoborder::PlacementMode::Draw) {
    return;
  }
  const BrushType type = intent.brush->getType();
  const bool needsCarpetScope =
      type == BrushType::Carpet &&
      CarpetBrush::isEffectiveStackMode(intent.context);
  const bool needsBorderScope =
      type == BrushType::Border &&
      (!intent.context.brushSettings ||
       intent.context.brushSettings->getAutoBorder());
  if (!needsCarpetScope && !needsBorderScope) return;
  Domain::ChunkTileMask scopeMask = paintedMask_;
  for (const auto &p : intent.positions) (void)scopeMask.set(p);
  intent.stackScope.clear();
  intent.stackScope.reserve(scopeMask.tileCount());
  scopeMask.forEachPosition(
      [&intent](const Domain::Position &p) { intent.stackScope.push_back(p); });
}

bool BrushTileExecutor::applyStructureProtectionFilter(
    Services::Autoborder::PlacementIntent &intent) const {
  if (!map_ || !intent.brush || intent.positions.empty()) {
    return !intent.positions.empty();
  }
  if (intent.skipStructureFilter ||
      intent.mode != Services::Autoborder::PlacementMode::Draw ||
      (!intent.context.protectWalls && !intent.context.protectMountains) ||
      !intent.brush->getTraits().supportsStructureProtection) {
    return true;
  }
  if (!intent.anchorPos.has_value()) {
    int32_t minX = intent.positions.front().x, maxX = minX;
    int32_t minY = intent.positions.front().y, maxY = minY;
    for (const auto &p : intent.positions) {
      minX = std::min(minX, p.x); maxX = std::max(maxX, p.x);
      minY = std::min(minY, p.y); maxY = std::max(maxY, p.y);
    }
    intent.anchorPos = Domain::Position{minX + (maxX - minX) / 2,
                                        minY + (maxY - minY) / 2,
                                        intent.positions.front().z};
  }
  intent.positions = Services::Autoborder::filterProtectedPositions(
      *map_, intent.brush, *intent.anchorPos, intent.positions, intent.context,
      intent.context.protectWalls, intent.context.protectMountains);
  intent.skipStructureFilter = true;
  return !intent.positions.empty();
}

bool BrushTileExecutor::paintTileDirect(const Domain::Position &pos,
                                        uint32_t modifiers,
                                        bool specialAction) {
  IBrush *brush = selection_.activeBrush();
  if (!map_ || !brush || !brush->canDraw(*map_, pos)) return false;
  const bool existedBefore = (map_->getTile(pos) != nullptr);
  Domain::Tile *tile = map_->getOrCreateTile(pos);
  if (!tile) return false;
  const bool mutated =
      brush->draw(*map_, tile, createDrawContext(modifiers, specialAction));
  if (!existedBefore) pruneIfEmpty(*map_, pos);
  return mutated;
}

bool BrushTileExecutor::applyDirectDrawBatch(
    Services::Autoborder::PlacementIntent &intent) {
  IBrush *brush = selection_.activeBrush();
  if (!map_ || !history_ || !brush || intent.positions.empty() ||
      !applyStructureProtectionFilter(intent)) {
    return false;
  }

  const BrushTraits traits = brush->getTraits();
  const BrushType brushType = brush->getType();
  const bool isEraser = (brushType == BrushType::Eraser);
  const bool autoBorderEnabled =
      !intent.context.brushSettings ||
      intent.context.brushSettings->getAutoBorder();
  std::mt19937 localRng(buildDirectDrawSeed(intent));
  intent.context.rng = &localRng;

  history_->reserveTiles(intent.positions.size());
  std::vector<Domain::Position> appliedPositions;
  appliedPositions.reserve(intent.positions.size());
  for (const auto &pos : intent.positions) {
    if (isEraser) {
      if (auto *tile = map_->getTile(pos)) {
        history_->recordTileBefore(pos, tile);
        if (brush->draw(*map_, tile, intent.context)) {
          (void)paintedMask_.set(pos);
          appliedPositions.push_back(pos);
        }
      }
      continue;
    }
    if (!brush->canDraw(*map_, pos)) continue;
    recordBeforeForTraits(*history_, *map_, traits, brushType,
                          autoBorderEnabled, pos);
    builtins_.recordSpecialBrushHistoryBefore(*map_, *history_, brush, pos,
                                              false);
    const bool existedBefore = (map_->getTile(pos) != nullptr);
    if (Domain::Tile *tile = map_->getOrCreateTile(pos)) {
      const bool mutated = brush->draw(*map_, tile, intent.context);
      if (!existedBefore) pruneIfEmpty(*map_, pos);
      if (mutated) {
        (void)paintedMask_.set(pos);
        appliedPositions.push_back(pos);
      }
    }
  }

  intent.context.rng = nullptr;
  notifyMutated(appliedPositions, appliedPositions);
  return !appliedPositions.empty();
}

bool BrushTileExecutor::applyDirectEraseTile(
    const Domain::Position &pos, const DrawContext &ctx,
    std::vector<Domain::Position> &outDirty) {
  IBrush *brush = selection_.activeBrush();
  if (!map_ || !history_ || !brush) return false;
  const BrushTraits traits = brush->getTraits();
  auto *tile = map_->getTile(pos);
  if (!tile) {
    if (!traits.allowsVoidUndraw || !brush->hasVoidUndrawTarget(*map_, pos)) {
      return false;
    }
    builtins_.recordSpecialBrushHistoryBefore(*map_, *history_, brush, pos,
                                              true);
    Domain::Tile voidTile(pos);
    if (!brush->undraw(*map_, &voidTile, ctx)) return false;
    (void)paintedMask_.set(pos);
    outDirty.push_back(pos);
    return true;
  }

  if (brush->getType() == BrushType::Door &&
      !static_cast<const DoorBrush *>(brush)->canUndraw(*map_, pos)) {
    return false;
  }

  const bool autoBorderEnabled =
      !ctx.brushSettings || ctx.brushSettings->getAutoBorder();
  recordBeforeForTraits(*history_, *map_, traits, brush->getType(),
                        autoBorderEnabled, pos);
  builtins_.recordSpecialBrushHistoryBefore(*map_, *history_, brush, pos, true);
  if (!brush->undraw(*map_, tile, ctx)) return false;

  pruneIfEmpty(*map_, pos);
  (void)paintedMask_.set(pos);
  if (brush->getType() == BrushType::Door) {
    appendNeighborhood3x3(pos, outDirty);
  } else {
    outDirty.push_back(pos);
  }
  return true;
}

bool BrushTileExecutor::paintRecordedPosition(const Domain::Position &pos,
                                              uint32_t modifiers,
                                              bool specialAction) {
  IBrush *brush = selection_.activeBrush();
  if (!map_ || !history_ || !brush || paintedMask_.contains(pos)) {
    return false;
  }
  const BrushTraits traits = brush->getTraits();
  if (traits.requiresCanDrawGate && !brush->canDraw(*map_, pos)) return false;

  auto intent = makePlacementIntent(Services::Autoborder::PlacementMode::Draw,
                                    {pos}, modifiers, specialAction);
  if (const auto res = tryApplyPlannedIntent(intent);
      res != Services::Autoborder::PlannedMutationResult::Unsupported) {
    return res == Services::Autoborder::PlannedMutationResult::Applied;
  }

  const bool autoBorderEnabled =
      !intent.context.brushSettings ||
      intent.context.brushSettings->getAutoBorder();
  recordBeforeForTraits(*history_, *map_, traits, brush->getType(),
                        autoBorderEnabled, pos);
  std::optional<Domain::Position> oldHouseExitPos;
  if (brush->getType() == BrushType::HouseExit) {
    const uint32_t hid = builtins_.houseExit()->getHouseId();
    if (const auto *house = (hid != 0) ? map_->getHouse(hid) : nullptr;
        house && house->entry_position.isPositive() &&
        house->entry_position != pos) {
      oldHouseExitPos = house->entry_position;
    }
  }
  builtins_.recordSpecialBrushHistoryBefore(*map_, *history_, brush, pos, false);
  const bool mutated = paintTileDirect(pos, modifiers, specialAction);
  const bool isTownTemple = (brush->getType() == BrushType::TownTemple);
  if (!mutated && !isTownTemple) {
    selection_.finishTownTempleIfCompleted();
    return false;
  }
  (void)paintedMask_.set(pos);
  if (mutated) {
    const std::array<Domain::Position, 1> painted{pos};
    notifyMutated(oldHouseExitPos
                      ? std::vector<Domain::Position>{*oldHouseExitPos, pos}
                      : std::vector<Domain::Position>{pos},
                  painted);
  }
  selection_.finishTownTempleIfCompleted();
  return mutated || isTownTemple;
}

bool BrushTileExecutor::paintRecordedPositions(
    std::span<const Domain::Position> positions, uint32_t modifiers,
    bool specialAction, std::optional<Domain::Position> anchorPos,
    bool positionsAlreadyFresh) {
  IBrush *brush = selection_.activeBrush();
  if (positions.empty() || !map_ || !history_ || !brush) return false;
  std::vector<Domain::Position> deduped =
      positionsAlreadyFresh
          ? std::vector<Domain::Position>(positions.begin(), positions.end())
          : dedupFreshPositions(positions);
  if (deduped.empty()) return false;

  auto *settings = selection_.getBrushSettingsService();
  auto intent = makePlacementIntent(Services::Autoborder::PlacementMode::Draw,
                                    std::move(deduped), modifiers,
                                    specialAction);
  if (settings) {
    intent.context.protectWalls = settings->getProtectWalls();
    intent.context.protectMountains = settings->getProtectMountains();
  }
  intent.anchorPos = anchorPos;

  if (!OrganicBorderStroke::isBorderArtActive(
          brush, settings, modifiers, false, stroke_.geometricDragActive) &&
      !OrganicBorderStroke::isSmartAutoFeatherActive(
          map_, brush, settings, modifiers, false,
          stroke_.geometricDragActive) &&
      !applyStructureProtectionFilter(intent)) {
    return false;
  }

  const auto res = tryApplyPlannedIntent(intent);
  if (res == Services::Autoborder::PlannedMutationResult::Applied) return true;
  return res == Services::Autoborder::PlannedMutationResult::Unsupported &&
         applyDirectDrawBatch(intent);
}

void BrushTileExecutor::eraseRecordedPosition(const Domain::Position &pos) {
  IBrush *brush = selection_.activeBrush();
  if (!map_ || !history_ || !brush || paintedMask_.contains(pos)) return;
  auto intent = makePlacementIntent(Services::Autoborder::PlacementMode::Erase,
                                    {pos}, stroke_.modifiers);
  if (tryApplyPlannedIntent(intent) !=
      Services::Autoborder::PlannedMutationResult::Unsupported) {
    return;
  }
  std::vector<Domain::Position> dirty;
  if (applyDirectEraseTile(pos, intent.context, dirty)) {
    const std::array<Domain::Position, 1> erased{pos};
    notifyMutated(dirty, erased);
  }
}

bool BrushTileExecutor::eraseRecordedPositions(
    std::span<const Domain::Position> positions, bool positionsAlreadyFresh) {
  IBrush *brush = selection_.activeBrush();
  if (positions.empty() || !map_ || !history_ || !brush) return false;
  std::vector<Domain::Position> deduped =
      positionsAlreadyFresh
          ? std::vector<Domain::Position>(positions.begin(), positions.end())
          : dedupFreshPositions(positions);
  if (deduped.empty()) return false;

  auto intent = makePlacementIntent(Services::Autoborder::PlacementMode::Erase,
                                    std::move(deduped), stroke_.modifiers);
  const auto res = tryApplyPlannedIntent(intent);
  if (res == Services::Autoborder::PlannedMutationResult::Applied) return true;
  if (res != Services::Autoborder::PlannedMutationResult::Unsupported) {
    return false;
  }
  history_->reserveTiles(intent.positions.size());
  std::vector<Domain::Position> mutated;
  mutated.reserve(intent.positions.size());
  for (const auto &pos : intent.positions) {
    applyDirectEraseTile(pos, intent.context, mutated);
  }
  if (!mutated.empty()) {
    notifyMutated(mutated, intent.positions);
    return true;
  }
  return false;
}

void BrushTileExecutor::applyWallLikeBatch(std::vector<Domain::Position> batch,
                                           const Domain::Position &anchor,
                                           bool protectWalls,
                                           bool protectMountains,
                                           uint32_t previewSeed) {
  IBrush *brush = selection_.activeBrush();
  if (batch.empty() || !map_ || !history_ || !brush) return;
  auto intent = makePlacementIntent(
      stroke_.eraseMode ? Services::Autoborder::PlacementMode::Erase
                        : Services::Autoborder::PlacementMode::Draw,
      std::move(batch), stroke_.modifiers, false);
  intent.context.protectWalls = protectWalls;
  intent.context.protectMountains = protectMountains;
  intent.seed = previewSeed;
  intent.anchorPos = anchor;
  if (!applyStructureProtectionFilter(intent)) return;
  populateStrokeScope(intent);

  if (tryApplyPlannedIntent(intent) !=
      Services::Autoborder::PlannedMutationResult::Unsupported) {
    return;
  }
  if (stroke_.eraseMode) {
    std::mt19937 localRng(buildDirectDrawSeed(intent));
    intent.context.rng = &localRng;
    std::vector<Domain::Position> mutated;
    mutated.reserve(intent.positions.size());
    for (const auto &p : intent.positions) {
      applyDirectEraseTile(p, intent.context, mutated);
    }
    intent.context.rng = nullptr;
    notifyMutated(mutated, intent.positions);
  } else {
    applyDirectDrawBatch(intent);
  }
}

void BrushTileExecutor::paintDoodadRecordedPosition(const Domain::Position &pos,
                                                    uint32_t modifiers) {
  if (!map_ || !history_) return;
  IBrush *active = selection_.activeBrush();
  auto *doodadBrush = (active && active->getType() == BrushType::Doodad)
                          ? static_cast<DoodadBrush *>(active)
                          : nullptr;
  if (!doodadBrush) {
    paintRecordedPosition(pos, modifiers);
    return;
  }
  auto *settings = selection_.getBrushSettingsService();
  const bool forcePlace = Modifiers::isForcePlace(modifiers);
  const auto plan = doodadBrush->buildPlacementPlan(
      pos, settings, static_cast<size_t>(selection_.getVariation()), map_,
      forcePlace, resolveDoodadSeed(*doodadBrush, pos, forcePlace));
  if (plan.layout.empty()) return;

  recordAffectedBefore(*history_, *map_, plan.affectedPositions);
  std::vector<Domain::Position> footprint;
  footprint.reserve(plan.layout.size() + 1u);
  (void)paintedMask_.set(pos);
  footprint.push_back(pos);
  for (const auto &lt : plan.layout) {
    const Domain::Position wp{
        pos.x + lt.relativePosition.x, pos.y + lt.relativePosition.y,
        static_cast<int16_t>(pos.z + lt.relativePosition.z)};
    (void)paintedMask_.set(wp);
    footprint.push_back(wp);
  }
  auto ctx = createDrawContext(modifiers);
  ctx.isDragging = stroke_.active;
  (void)doodadBrush->applyPlacementPlan(*map_, pos, plan, ctx);
  notifyMutated(plan.affectedPositions, footprint);
  if (settings && settings->getRandomizeDoodads()) {
    selection_.rerollDoodadPreview();
  }
}

void BrushTileExecutor::eraseDoodadRecordedPosition(const Domain::Position &pos,
                                                    uint32_t modifiers) {
  if (!map_ || !history_) return;
  IBrush *active = selection_.activeBrush();
  auto *doodadBrush = (active && active->getType() == BrushType::Doodad)
                          ? static_cast<DoodadBrush *>(active)
                          : nullptr;
  if (!doodadBrush) {
    eraseRecordedPosition(pos);
    return;
  }
  auto *settings = selection_.getBrushSettingsService();
  const DoodadBrush::EraseOptions eraseOptions{
      .matchingBrushOnly = settings && settings->getDoodadBrushEraseLike(),
      .preserveComplexItems =
          !settings || settings->getEraserLeaveUniqueItems()};
  const bool forcePlace = Modifiers::isForcePlace(modifiers);
  const auto plan = doodadBrush->buildErasePlan(
      pos, settings, static_cast<size_t>(selection_.getVariation()), map_,
      forcePlace, resolveDoodadSeed(*doodadBrush, pos, forcePlace),
      eraseOptions);
  if (plan.positions.empty()) return;

  recordAffectedBefore(*history_, *map_, plan.affectedPositions);
  if (doodadBrush->applyErasePlan(*map_, plan, eraseOptions,
                                  !settings || settings->getAutoBorder())) {
    (void)paintedMask_.set(pos);
    for (const auto &ap : plan.positions) (void)paintedMask_.set(ap);
    notifyMutated(plan.affectedPositions, plan.positions);
  }
}

bool BrushTileExecutor::applyFloorBelowBatch(
    std::span<const Domain::Position> positions, uint32_t modifiers) {
  if (!map_ || !history_) return false;
  const IBrush *active = selection_.activeBrush();
  const auto *gb = (active && active->getType() == BrushType::Ground)
                       ? static_cast<const GroundBrush *>(active)
                       : nullptr;
  const auto *settings = selection_.getBrushSettingsService();
  if (!gb || !settings) return false;
  const auto *ps = selection_.getPreviewService();
  const uint32_t seedNonce =
      (ps && ps->getCurrentSeed().has_value()) ? *ps->getCurrentSeed() : 0u;
  std::vector<Domain::Position> mutated;
  const int ox = std::clamp(settings->getFloorBelowOffsetX(), -1, 1);
  const int oy = std::clamp(settings->getFloorBelowOffsetY(), -1, 1);
  if (applyGroundFloorBelow(*map_, *history_, selection_.getRegistry(), *gb,
                            positions, createDrawContext(modifiers, false), ox,
                            oy, settings->getAutoBorder(), mutated,
                            seedNonce)) {
    std::vector<Domain::Position> footprint;
    footprint.reserve(positions.size() * 2u);
    for (const auto &p : positions) {
      (void)paintedMask_.set(p);
      footprint.push_back(p);
      footprint.emplace_back(p.x + ox, p.y + oy,
                             static_cast<int16_t>(p.z + 1));
    }
    notifyMutated(mutated, footprint);
    return true;
  }
  return false;
}

} // namespace MapEditor::Brushes
