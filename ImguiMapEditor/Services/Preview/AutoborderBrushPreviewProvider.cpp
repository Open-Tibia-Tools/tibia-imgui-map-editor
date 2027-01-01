#include "AutoborderBrushPreviewProvider.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Types/BrushUtils.h"
#include "Brushes/Types/GroundBrush.h"
#include "Core/BrushId.h"
#include "Core/Config.h"
#include "Core/RenderLodPolicy.h"
#include "Domain/ChunkedMap.h"
#include "PreviewInternalHelpers.h"
#include "Brushes/Core/AutoborderExperimentalConfig.h"
#include "Services/Autoborder/DualGridBorderPlanner.h"
#include "Brushes/Core/IBrushSettings.h"
#include <utility>

namespace MapEditor::Services::Preview {

AutoborderBrushPreviewProvider::AutoborderBrushPreviewProvider(
    const ::MapEditor::Brushes::IBrush *brush,
    const ::MapEditor::Brushes::IBrushSettings *brushSettings,
    const Domain::ChunkedMap *map,
    const ::MapEditor::Brushes::BrushRegistry *registry,
    const Domain::IClientDataProvider *clientData)
    : brush_(brush), brushSettings_(brushSettings), map_(map),
      registry_(registry), clientData_(clientData),
      footprintCache_(brush, brushSettings, map),
      materializer_(brush, brushSettings, map, registry, clientData) {
  buildPreview();
}

bool AutoborderBrushPreviewProvider::isActive() const {
  return brush_ != nullptr && map_ != nullptr;
}

void AutoborderBrushPreviewProvider::updateCursorPosition(
    const Domain::Position &cursor) {
  if (cursor != anchor_) {
    anchor_ = cursor;
    const bool isFloorBelow =
        brush_ && brush_->getType() == ::MapEditor::Brushes::BrushType::Ground &&
        brushSettings_ && brushSettings_->isDrawOnFloorBelow();
    if (frameCtx_.detail_tier != Core::PreviewDetailTier::FootprintMaskLod ||
        footprintCache_.hasCustomPositions() || isFloorBelow) {
      needsRegen_ = true;
    }
  }
}

void AutoborderBrushPreviewProvider::updateModifiers(uint32_t modifiers) {
  if (modifiers != modifiers_) {
    modifiers_ = modifiers;
    needsRegen_ = true;
  }
}

void AutoborderBrushPreviewProvider::updateFrameContext(
    const PreviewFrameContext &ctx) {
  const bool tierChanged = (ctx.detail_tier != frameCtx_.detail_tier);
  const bool vpChanged =
      ctx.detail_tier == Core::PreviewDetailTier::ViewportSpriteLod &&
      (ctx.has_viewport != frameCtx_.has_viewport ||
       ctx.viewport_bounds != frameCtx_.viewport_bounds);
  frameCtx_ = ctx;
  if (tierChanged || vpChanged) {
    needsRegen_ = true;
  }
}

size_t AutoborderBrushPreviewProvider::getEstimatedTileCount() const {
  return footprintCache_.estimateTileCount(modifiers_);
}

size_t AutoborderBrushPreviewProvider::getEstimatedChunkCount() const {
  return footprintCache_.estimateChunkCount(anchor_);
}

void AutoborderBrushPreviewProvider::setCustomFootprintOverride(
    std::vector<Domain::Position> positions) {
  footprintCache_.setCustomPositions(std::move(positions));
  needsRegen_ = true;
}

void AutoborderBrushPreviewProvider::clearCustomFootprintOverride() {
  footprintCache_.clearCustomPositions();
  needsRegen_ = true;
}

void AutoborderBrushPreviewProvider::rerollSeed() {
  if (seedHistory_.empty()) {
    seedHistory_.push_back(0u);
    seedHistoryIndex_ = 0;
  }
  if (seedHistoryIndex_ + 1u < seedHistory_.size()) {
    seedHistory_.resize(seedHistoryIndex_ + 1u);
  }
  uint32_t nextSeed = nextSeedCounter_++;
  if (nextSeed == 0u) {
    nextSeed = nextSeedCounter_++;
  }
  seedHistory_.push_back(nextSeed);
  if (seedHistory_.size() > kMaxSeedHistory) {
    seedHistory_.erase(seedHistory_.begin());
  }
  seedHistoryIndex_ = seedHistory_.size() - 1u;
  needsRegen_ = true;
}

bool AutoborderBrushPreviewProvider::stepSeedHistory(int delta) {
  if (delta < 0) {
    if (seedHistoryIndex_ == 0u) {
      return false;
    }
    --seedHistoryIndex_;
    needsRegen_ = true;
    return true;
  }
  if (delta > 0) {
    if (seedHistoryIndex_ + 1u < seedHistory_.size()) {
      ++seedHistoryIndex_;
      needsRegen_ = true;
      return true;
    }
    rerollSeed();
    return true;
  }
  return false;
}

void AutoborderBrushPreviewProvider::prepareFootprint() {
  if (!brush_ || !map_) {
    return;
  }
  footprintCache_.ensureBuilt(anchor_, modifiers_, currentSeedValue());
}

void AutoborderBrushPreviewProvider::prepare() {
  if (brushSettings_ &&
      brushSettings_->getRevision() != cachedSettingsRevision_) {
    needsRegen_ = true;
  }
  if (frameCtx_.detail_tier != Core::PreviewDetailTier::FootprintMaskLod &&
      map_ && map_->getRevision() != cachedMapRevision_) {
    needsRegen_ = true;
  }

  if (needsRegen_) {
    buildPreview();
  } else if (brush_ && map_) {
    footprintCache_.ensureBuilt(anchor_, modifiers_, currentSeedValue());
  }
}

std::optional<PreviewFootprintMaskView>
AutoborderBrushPreviewProvider::getFootprintMask() const {
  return footprintCache_.buildMaskView(anchor_, modifiers_);
}

void AutoborderBrushPreviewProvider::setLatchedAltReplace(
    std::optional<::MapEditor::Brushes::DrawContext::AltGroundReplaceState>
        state) {
  if (!altReplaceEquals(latchedAltReplace_, state)) {
    latchedAltReplace_ = state;
    needsRegen_ = true;
  }
}

const std::vector<PreviewTileData> &
AutoborderBrushPreviewProvider::getTiles() const {
  return tiles_;
}

PreviewStyle AutoborderBrushPreviewProvider::getStyle() const {
  return PreviewStyle::Outline;
}

AutoborderBrushPreviewProvider::PreviewBuildMode
AutoborderBrushPreviewProvider::resolveBuildMode() const {
  PreviewBuildMode mode;
  mode.brushType = brush_->getType();
  mode.expCfg =
      brushSettings_ ? &brushSettings_->getExperimentalAutoborder() : nullptr;
  mode.isEraser = (mode.brushType == ::MapEditor::Brushes::BrushType::Eraser);
  mode.isCtrl = (modifiers_ & ::MapEditor::Brushes::Modifiers::Ctrl) != 0u;
  mode.isAlt = (modifiers_ & ::MapEditor::Brushes::Modifiers::Alt) != 0u;
  mode.isShift = (modifiers_ & ::MapEditor::Brushes::Modifiers::Shift) != 0u;
  mode.isEraseMode = mode.isCtrl;
  mode.isWallAltClick = (!mode.isEraseMode && !mode.isShift &&
                         mode.brushType == ::MapEditor::Brushes::BrushType::Wall &&
                         mode.isAlt);
  mode.eraserTint =
      mode.isCtrl ? kEraserSuperFootprintColor : kEraserFootprintColor;
  mode.drawOnFloorBelow = mode.brushType == ::MapEditor::Brushes::BrushType::Ground &&
                          brushSettings_ &&
                          brushSettings_->isDrawOnFloorBelow() &&
                          !mode.isEraseMode && !mode.isAlt;
  mode.floorBelowActive =
      mode.drawOnFloorBelow && anchor_.z < Config::Map::MAX_FLOOR;
  mode.previewBorder = !brushSettings_ || brushSettings_->getPreviewBorder();
  mode.borderArtActive = mode.previewBorder && mode.expCfg &&
                         mode.expCfg->enable_border_art &&
                         !mode.floorBelowActive &&
                         Autoborder::supportsDualGridBrush(brush_);
  mode.isTableAltReplace = !mode.isEraseMode && mode.isAlt &&
                           mode.brushType == ::MapEditor::Brushes::BrushType::Table;
  return mode;
}

Autoborder::PlacementIntent
AutoborderBrushPreviewProvider::buildPlacementIntent(
    std::vector<Domain::Position> positions,
    const PreviewBuildMode &mode) const {
  Autoborder::PlacementIntent intent;
  intent.brush = brush_;
  intent.mode = mode.isEraseMode ? Autoborder::PlacementMode::Erase
                                 : Autoborder::PlacementMode::Draw;
  intent.experimentalConfig = mode.expCfg;
  intent.seed = currentSeedValue();
  intent.anchorPos = anchor_;
  intent.context.isDragging = false;
  intent.context.modifiers = modifiers_;
  intent.context.specialAction = mode.isWallAltClick;
  intent.context.forcePlace =
      (mode.brushType == ::MapEditor::Brushes::BrushType::OptionalBorder)
          ? ((modifiers_ & ::MapEditor::Brushes::Modifiers::Alt) != 0u)
          : ::MapEditor::Brushes::Modifiers::isForcePlace(modifiers_);
  intent.context.brushSettings = brushSettings_;
  intent.context.brushRegistry = registry_;
  intent.context.clientData = clientData_;
  intent.context.experimentalConfig = mode.expCfg;
  intent.context.activeStrokeBrush = brush_;
  intent.context.protectWalls =
      brushSettings_ ? brushSettings_->getProtectWalls() : false;
  intent.context.protectMountains =
      brushSettings_ ? brushSettings_->getProtectMountains() : false;
  intent.context.ownerBrushId =
      registry_ ? registry_->getBrushId(brush_) : Core::InvalidBrushId;
  intent.positions = std::move(positions);
  return intent;
}

void AutoborderBrushPreviewProvider::planAndMaterializePreview(
    const PreviewBuildMode &mode, std::vector<Domain::Position> positions,
    bool preFeathered) {
  Autoborder::PlacementIntent intent =
      buildPlacementIntent(std::move(positions), mode);
  intent.skipFeathering = preFeathered;

  ::MapEditor::Brushes::DrawContext::AltGroundReplaceState altReplace;
  const bool useLatchedAlt =
      latchedAltReplace_.has_value() && latchedAltReplace_->active;
  const bool altReplaceActive =
      !mode.isEraseMode && !mode.borderArtActive &&
      ::MapEditor::Brushes::Types::isGroundOrRawGroundBrush(brush_,
                                                            clientData_) &&
      (mode.isAlt || useLatchedAlt);
  if (altReplaceActive) {
    altReplace = useLatchedAlt
                     ? *latchedAltReplace_
                     : ::MapEditor::Brushes::Types::captureAltGroundReplaceState(
                           registry_, map_->getTile(anchor_));
    intent.context.modifiers |= ::MapEditor::Brushes::Modifiers::Alt;
    intent.context.isDragging = true;
    intent.context.altReplace = &altReplace;
  }

  const bool useDirectDraw =
      brushSettings_ &&
      (!brushSettings_->getAutoBorder() || !mode.previewBorder) &&
      mode.brushType != ::MapEditor::Brushes::BrushType::OptionalBorder &&
      !mode.borderArtActive;
  const bool structureProtectionActive =
      brush_->getTraits().supportsStructureProtection &&
      (intent.context.protectWalls || intent.context.protectMountains);
  intent.skipAutoborderRebuild = useDirectDraw;

  engine_.planInto(*map_, intent, scratch_, diffsScratch_, true);

  const auto *groundBrush =
      ::MapEditor::Brushes::asBrush<::MapEditor::Brushes::GroundBrush>(brush_);
  const std::vector<Domain::Position> sortedFootprint =
      AutoborderPreviewFootprintCache::buildSortedFootprintPositions(
          *map_, intent.positions, groundBrush,
          mode.borderArtActive && mode.isEraseMode);
  const AutoborderPreviewTileMaterializer::DiffEmitOptions emitOptions{
      .isEraseMode = mode.isEraseMode,
      .isEraser = mode.isEraser,
      .showFootprintOverlay = mode.isEraser || mode.isEraseMode,
      .isOptBorderDraw =
          (mode.brushType == ::MapEditor::Brushes::BrushType::OptionalBorder) &&
          !mode.isEraseMode,
      .isBorderArtDraw = mode.borderArtActive && !mode.isEraseMode,
      .emitNullAfterReplacement =
          (mode.brushType == ::MapEditor::Brushes::BrushType::Border) &&
          !mode.isEraseMode && !useDirectDraw,
      .allowEmptyFallback =
          !mode.isEraseMode && !altReplaceActive && !mode.isTableAltReplace &&
          !mode.borderArtActive && !structureProtectionActive &&
          (useDirectDraw ||
           mode.brushType != ::MapEditor::Brushes::BrushType::Border),
      .footprintTint =
          mode.isEraser ? mode.eraserTint : kCtrlEraseFootprintColor,
  };
  materializer_.materializePlannedDiffs(diffsScratch_, intent, sortedFootprint,
                                        anchor_, modifiers_, emitOptions,
                                        PreviewOutput{tiles_, bounds_});
}

void AutoborderBrushPreviewProvider::buildPreview() {
  tiles_.clear();
  bounds_ = PreviewBounds();
  needsRegen_ = false;
  if (++contentRevision_ == 0) {
    contentRevision_ = 1;
  }

  if (!brush_ || !map_) {
    return;
  }

  cachedMapRevision_ = map_->getRevision();
  cachedSettingsRevision_ = brushSettings_ ? brushSettings_->getRevision() : 0u;
  const PreviewBuildMode mode = resolveBuildMode();
  if (mode.drawOnFloorBelow && !mode.floorBelowActive) {
    // At z >= MAX_FLOOR, commit is a no-op; emit empty preview to match.
    return;
  }

  const uint32_t seed = currentSeedValue();
  if (frameCtx_.detail_tier == Core::PreviewDetailTier::FootprintMaskLod) {
    footprintCache_.ensureBuilt(anchor_, modifiers_, seed);
    bounds_ = footprintCache_.getMaskBounds();
    return;
  }

  auto resolved = footprintCache_.resolvePlacementPositions({
      .anchor = anchor_,
      .modifiers = modifiers_,
      .seed = seed,
      .isWallAltClick = mode.isWallAltClick,
      .borderArtActive = mode.borderArtActive,
      .floorBelowActive = mode.floorBelowActive,
      .frameCtx = &frameCtx_,
  });
  if (resolved.clippedToEmpty) {
    return;
  }

  PreviewOutput out{tiles_, bounds_};
  if (mode.floorBelowActive) {
    materializer_.materializeFloorBelow(
        {
            .positions = resolved.positions,
            .anchor = anchor_,
            .modifiers = modifiers_,
            .seed = seed,
            .expCfg = mode.expCfg,
        },
        out);
    return;
  }

  if (mode.isEraser && brushSettings_ &&
      (!brushSettings_->getAutoBorder() || !mode.previewBorder)) {
    materializer_.materializeEraserFootprint(resolved.positions, anchor_,
                                             mode.eraserTint, out);
    return;
  }

  planAndMaterializePreview(mode, std::move(resolved.positions),
                            resolved.preFeathered);
}

} // namespace MapEditor::Services::Preview
