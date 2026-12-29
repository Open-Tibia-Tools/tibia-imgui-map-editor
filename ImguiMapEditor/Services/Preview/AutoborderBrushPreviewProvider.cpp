#include "AutoborderBrushPreviewProvider.h"

#include "Brushes/BrushDragShapes.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Types/BrushUtils.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/OptionalBorderBrush.h"
#include "Brushes/WallHollowStroke.h"
#include "Core/BrushId.h"
#include "Core/Config.h"
#include "Core/RenderLodPolicy.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ItemType.h"
#include "PreviewInternalHelpers.h"
#include "PreviewService.h"
#include "Services/Autoborder/AutoborderExperimentalConfig.h"
#include "Services/Autoborder/AutoborderFootprintOps.h"
#include "Services/Autoborder/DualGridBorderPlanner.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include <algorithm>
#include <array>
#include <limits>
#include <optional>
#include <vector>

namespace MapEditor::Services::Preview {

namespace {

bool canDrawOptionalBorder(const ::MapEditor::Brushes::IBrush *brush,
                           const Domain::ChunkedMap &map,
                           const Domain::Position &pos, bool forcePlace) {
  if (const auto *optBrush =
          Brushes::asBrush<Brushes::OptionalBorderBrush>(brush)) {
    return optBrush->canDraw(map, pos, forcePlace);
  }
  return brush && brush->canDraw(map, pos);
}

bool isBorderArtPosInBounds(const Domain::ChunkedMap &map, int64_t tx,
                            int64_t ty, int16_t z) noexcept {
  if (z < Config::Map::MIN_FLOOR || z > Config::Map::MAX_FLOOR ||
      tx < std::numeric_limits<int32_t>::min() ||
      tx > std::numeric_limits<int32_t>::max() ||
      ty < std::numeric_limits<int32_t>::min() ||
      ty > std::numeric_limits<int32_t>::max()) {
    return false;
  }
  const uint16_t w = map.getWidth();
  const uint16_t h = map.getHeight();
  return (w == 0 || h == 0) ||
         (tx >= 0 && ty >= 0 && tx < static_cast<int64_t>(w) &&
          ty < static_cast<int64_t>(h));
}

constexpr std::array<std::pair<int32_t, int32_t>, 12> kBorderArtEraseDiamond{{
    {-1, -1}, {0, -1}, {-1, 0}, {0, 0},
    {-1, -2}, {0, -2}, {-2, -1}, {-2, 0},
    {1, -1},  {1, 0},  {-1, 1}, {0, 1},
}};

std::vector<Domain::Position>
expandBorderArtEraseFootprint(const Domain::ChunkedMap &map,
                              const std::vector<Domain::Position> &positions,
                              bool full4x4) {
  std::vector<Domain::Position> expanded;
  expanded.reserve(positions.size() * (full4x4 ? 16u : 12u));
  auto tryPush = [&](int64_t tx, int64_t ty, int16_t z) {
    if (isBorderArtPosInBounds(map, tx, ty, z)) {
      expanded.emplace_back(static_cast<int32_t>(tx),
                            static_cast<int32_t>(ty), z);
    }
  };
  for (const auto &p : positions) {
    if (full4x4) {
      for (int64_t dy = -2; dy <= 1; ++dy)
        for (int64_t dx = -2; dx <= 1; ++dx)
          tryPush(static_cast<int64_t>(p.x) + dx,
                  static_cast<int64_t>(p.y) + dy, p.z);
    } else {
      for (const auto &[dx, dy] : kBorderArtEraseDiamond)
        tryPush(static_cast<int64_t>(p.x) + dx,
                static_cast<int64_t>(p.y) + dy, p.z);
    }
  }
  return expanded;
}

std::vector<Domain::Position>
buildSortedFootprintPositions(const Domain::ChunkedMap &map,
                              const std::vector<Domain::Position> &positions,
                              const Brushes::GroundBrush *groundBrush,
                              bool borderArtErase) {
  std::vector<Domain::Position> sorted;
  if (borderArtErase) {
    const bool full4x4 = groundBrush != nullptr &&
                         Autoborder::is25DCliffGroundBrush(*groundBrush);
    sorted = expandBorderArtEraseFootprint(map, positions, full4x4);
  } else {
    sorted = positions;
  }
  std::sort(sorted.begin(), sorted.end());
  sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
  return sorted;
}

void stampBorderArtEraseLocalMask(
    const std::vector<Domain::Position> &localPositions, bool full4x4,
    Domain::ChunkTileMask &out) {
  for (const auto &p : localPositions) {
    if (full4x4) {
      for (int32_t dy = -2; dy <= 1; ++dy)
        (void)out.stampRowSpan(p.y + dy, p.x - 2, p.x + 1, 0);
    } else {
      for (const auto &[dx, dy] : kBorderArtEraseDiamond)
        (void)out.set(p.x + dx, p.y + dy, 0);
    }
  }
}

} // namespace

AutoborderBrushPreviewProvider::AutoborderBrushPreviewProvider(
    const Brushes::IBrush *brush, const BrushSettingsService *brushSettings,
    const Domain::ChunkedMap *map, const Brushes::BrushRegistry *registry,
    const ClientDataService *clientData)
    : brush_(brush), brushSettings_(brushSettings), map_(map),
      registry_(registry), clientData_(clientData) {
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
        brush_ && brush_->getType() == Brushes::BrushType::Ground &&
        brushSettings_ && brushSettings_->isDrawOnFloorBelow();
    if (frameCtx_.detail_tier != Core::PreviewDetailTier::FootprintMaskLod ||
        !customPositions_.empty() || isFloorBelow) {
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
  if (!brush_) return 0u;
  const bool isEraseMode = (modifiers_ & Brushes::Modifiers::Ctrl) != 0u;
  const bool isShift = (modifiers_ & Brushes::Modifiers::Shift) != 0u;
  const bool isAlt = (modifiers_ & Brushes::Modifiers::Alt) != 0u;
  if (!isEraseMode && !isShift && isAlt &&
      brush_->getType() == Brushes::BrushType::Wall) {
    return 1u;
  }
  if (!customPositions_.empty()) return customPositions_.size();
  if (!brushSettings_) return 1u;
  const auto fp = brushSettings_->getBrushFootprint();
  if (brush_->getType() == Brushes::BrushType::Wall &&
      (fp.span_x > 1 || fp.span_y > 1)) {
    return static_cast<size_t>(std::max(1, 2 * (fp.span_x + fp.span_y) - 4));
  }
  return static_cast<size_t>(std::max(1, fp.span_x)) *
         static_cast<size_t>(std::max(1, fp.span_y));
}

size_t AutoborderBrushPreviewProvider::getEstimatedChunkCount() const {
  if (!brush_) return 0u;
  if (!customPositions_.empty()) {
    return std::max<size_t>(1u, customChunkCount_);
  }
  return brushSettings_
             ? estimateFootprintChunkCount(brushSettings_->getBrushFootprint(),
                                           anchor_, 1)
             : 1u;
}

void AutoborderBrushPreviewProvider::setCustomFootprintOverride(
    std::vector<Domain::Position> positions) {
  customPositions_ = std::move(positions);
  customChunkCount_ = countFootprintChunks(customPositions_);
  ++customPositionsRev_;
  needsRegen_ = true;
}

void AutoborderBrushPreviewProvider::clearCustomFootprintOverride() {
  customPositions_.clear();
  customChunkCount_ = 0u;
  ++customPositionsRev_;
  needsRegen_ = true;
}

void AutoborderBrushPreviewProvider::ensureFootprintCacheBuilt() {
  if (!brush_) {
    cachedFootprintMask_.clear();
    cachedFeatheredOffsets_.clear();
    cachedHasFeathering_ = false;
    footprintCacheValid_ = true;
    return;
  }

  const uint64_t settingsRev =
      brushSettings_ ? brushSettings_->getRevision() : 0u;
  const uint32_t seed = currentSeedValue();
  const uint32_t shapeMods =
      modifiers_ & (Brushes::Modifiers::Ctrl | Brushes::Modifiers::Alt |
                    Brushes::Modifiers::Shift);
  const bool customValid =
      customPositions_.empty() || (fpCustomAnchor_ == anchor_);
  if (footprintCacheValid_ && fpSettingsRev_ == settingsRev &&
      fpSeed_ == seed && fpShapeMods_ == shapeMods &&
      fpCustomRev_ == customPositionsRev_ && customValid) {
    return;
  }

  cachedFootprintMask_.clear();
  cachedFeatheredOffsets_.clear();
  cachedHasFeathering_ = false;

  const auto brushType = brush_->getType();
  const bool isEraseMode = (shapeMods & Brushes::Modifiers::Ctrl) != 0u;
  const bool isAlt = (shapeMods & Brushes::Modifiers::Alt) != 0u;
  const bool isShift = (shapeMods & Brushes::Modifiers::Shift) != 0u;
  const bool isWallAltClick =
      !isEraseMode && !isShift && brushType == Brushes::BrushType::Wall && isAlt;
  const auto *expCfg =
      brushSettings_ ? &brushSettings_->getExperimentalAutoborder() : nullptr;
  const bool previewBorder =
      !brushSettings_ || brushSettings_->getPreviewBorder();
  const bool drawOnFloorBelow =
      brushType == Brushes::BrushType::Ground && brushSettings_ &&
      brushSettings_->isDrawOnFloorBelow() && !isEraseMode && !isAlt;
  const bool borderArtActive =
      previewBorder && expCfg && expCfg->enable_border_art &&
      !drawOnFloorBelow && Autoborder::supportsDualGridBrush(brush_);
  const bool supportsFeathering =
      brush_->getTraits().supportsStructureProtection;
  const bool featherActive =
      !isEraseMode && supportsFeathering && !borderArtActive &&
      !drawOnFloorBelow && expCfg && expCfg->enable_edge_feathering &&
      expCfg->edge_feathering_strength > 0.0f && customPositions_.empty();

  auto buildLocalBasePositions = [&]() -> std::vector<Domain::Position> {
    if (!brushSettings_) return {{0, 0, 0}};
    const auto offsets = brushSettings_->getCachedOffsets();
    std::vector<Domain::Position> rel;
    rel.reserve(offsets.size());
    for (const auto &[dx, dy] : offsets) rel.emplace_back(dx, dy, 0);
    return rel;
  };

  if (isWallAltClick) {
    (void)cachedFootprintMask_.set(0, 0, 0);
  } else if (!customPositions_.empty()) {
    for (const auto &p : customPositions_)
      (void)cachedFootprintMask_.set(p.x - anchor_.x, p.y - anchor_.y,
                                     static_cast<int16_t>(p.z - anchor_.z));
    fpCustomAnchor_ = anchor_;
  } else if (borderArtActive) {
    const auto baseRel = buildLocalBasePositions();
    if (isEraseMode) {
      const auto *gb = Brushes::asBrush<Brushes::GroundBrush>(brush_);
      stampBorderArtEraseLocalMask(
          baseRel, gb != nullptr && Autoborder::is25DCliffGroundBrush(*gb),
          cachedFootprintMask_);
    } else {
      const uint32_t featureSeed =
          Autoborder::computeWorldStableFeatureSeed(brush_, seed);
      for (const auto &v : Autoborder::generateBorderArtStampVertices(
               {0, 0, 0}, baseRel, featureSeed,
               expCfg->border_art_stamp_pattern)) {
        (void)cachedFootprintMask_.stampRowSpan(v.y - 1, v.x - 1, v.x, 0);
        (void)cachedFootprintMask_.stampRowSpan(v.y, v.x - 1, v.x, 0);
      }
    }
  } else if (brushType == Brushes::BrushType::Wall && brushSettings_) {
    const auto offsets = brushSettings_->getCachedOffsets();
    if (offsets.size() > 1u) {
      for (const auto &p :
           Brushes::computeOuterBoundary8FromOffsets({0, 0, 0}, offsets))
        (void)cachedFootprintMask_.set(p);
    } else {
      (void)cachedFootprintMask_.set(0, 0, 0);
    }
  } else if (featherActive) {
    const uint32_t featureSeed =
        Autoborder::computeWorldStableFeatureSeed(brush_, seed);
    cachedFeatheredOffsets_ = Autoborder::applyOrganicFeathering(
        buildLocalBasePositions(), featureSeed,
        expCfg->edge_feathering_strength, expCfg->edge_feathering_scale);
    for (const auto &p : cachedFeatheredOffsets_)
      (void)cachedFootprintMask_.set(p);
    cachedHasFeathering_ = true;
  } else if (brushSettings_) {
    stampBrushFootprintToMask(brushSettings_->getBrushFootprint(),
                              cachedFootprintMask_);
  } else {
    (void)cachedFootprintMask_.set(0, 0, 0);
  }

  footprintCacheValid_ = true;
  fpSettingsRev_ = settingsRev;
  fpSeed_ = seed;
  fpShapeMods_ = shapeMods;
  fpCustomRev_ = customPositionsRev_;
}

void AutoborderBrushPreviewProvider::prepareFootprint() {
  if (!brush_ || !map_) return;
  ensureFootprintCacheBuilt();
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
    ensureFootprintCacheBuilt();
  }
}

std::optional<PreviewFootprintMaskView>
AutoborderBrushPreviewProvider::getFootprintMask() const {
  if (!brush_ || !map_ || !footprintCacheValid_ ||
      cachedFootprintMask_.empty()) {
    return std::nullopt;
  }
  const auto brushType = brush_->getType();
  const bool isEraseMode = (modifiers_ & Brushes::Modifiers::Ctrl) != 0u;
  const bool isAlt = (modifiers_ & Brushes::Modifiers::Alt) != 0u;
  if (brushType == Brushes::BrushType::Ground && brushSettings_ &&
      brushSettings_->isDrawOnFloorBelow() && !isEraseMode && !isAlt &&
      anchor_.z >= Config::Map::MAX_FLOOR) {
    return std::nullopt;
  }

  const bool isEraser = (brushType == Brushes::BrushType::Eraser);
  const bool isOptBorder = (brushType == Brushes::BrushType::OptionalBorder);
  uint32_t zoneColor = 0u;
  if (isOptBorder && !isEraseMode) zoneColor = kOptionalBorderColor;
  else if (isEraser) zoneColor = isEraseMode ? kEraserSuperFootprintColor : kEraserFootprintColor;
  else if (isEraseMode) zoneColor = kCtrlEraseFootprintColor;

  return PreviewFootprintMaskView{
      .mask = &cachedFootprintMask_,
      .origin = anchor_,
      .is_world_space = false,
      .is_destructive = isEraser || isEraseMode,
      .is_invalid = false,
      .zone_color = zoneColor,
      .use_map_bounds = true,
  };
}

void AutoborderBrushPreviewProvider::setLatchedAltReplace(
    std::optional<Brushes::DrawContext::AltGroundReplaceState> state) {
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

std::vector<Domain::Position>
AutoborderBrushPreviewProvider::getPlacementPositions() const {
  if (!customPositions_.empty()) {
    return customPositions_;
  }
  std::vector<Domain::Position> positions;
  if (!brushSettings_ || !brush_) {
    positions.push_back(anchor_);
    return positions;
  }

  const auto offsets = brushSettings_->getCachedOffsets();
  if (brush_->getType() == Brushes::BrushType::Wall && offsets.size() > 1) {
    return Brushes::computeOuterBoundary8FromOffsets(anchor_, offsets);
  }

  positions.reserve(offsets.size());
  for (const auto &[dx, dy] : offsets) {
    positions.emplace_back(anchor_.x + dx, anchor_.y + dy, anchor_.z);
  }
  return positions;
}

Autoborder::PlacementIntent AutoborderBrushPreviewProvider::buildPlacementIntent(
    std::vector<Domain::Position> positions, bool isEraseMode,
    bool isWallAltClick,
    const Autoborder::AutoborderExperimentalConfig *expCfg) const {
  const auto brushType = brush_->getType();
  Autoborder::PlacementIntent intent;
  intent.brush = brush_;
  intent.mode = isEraseMode ? Autoborder::PlacementMode::Erase
                            : Autoborder::PlacementMode::Draw;
  intent.experimentalConfig = expCfg;
  intent.seed = currentSeedValue();
  intent.anchorPos = anchor_;
  intent.context.isDragging = false;
  intent.context.modifiers = modifiers_;
  intent.context.specialAction = isWallAltClick;
  intent.context.forcePlace =
      (brushType == Brushes::BrushType::OptionalBorder)
          ? ((modifiers_ & Brushes::Modifiers::Alt) != 0u)
          : Brushes::Modifiers::isForcePlace(modifiers_);
  intent.context.brushSettings = brushSettings_;
  intent.context.brushRegistry = registry_;
  intent.context.clientData = clientData_;
  intent.context.experimentalConfig = expCfg;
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

void AutoborderBrushPreviewProvider::emitPlannedDiffs(
    const Autoborder::TileDiffList &diffs,
    const Autoborder::PlacementIntent &intent,
    const std::vector<Domain::Position> &sortedFootprint,
    std::vector<uint8_t> &emittedMask, const DiffEmitOptions &options) {
  auto markIfInFootprint = [&](const Domain::Position &pos) noexcept -> bool {
    if (sortedFootprint.empty()) {
      return false;
    }
    const auto it =
        std::lower_bound(sortedFootprint.begin(), sortedFootprint.end(), pos);
    if (it == sortedFootprint.end() || *it != pos) {
      return false;
    }
    emittedMask[static_cast<size_t>(it - sortedFootprint.begin())] = 1u;
    return true;
  };

  for (const auto &diff : diffs) {
    const bool inFootprint = markIfInFootprint(diff.position);
    const bool isErase = options.isEraseMode || options.isEraser;
    const bool effectiveFootprint = inFootprint || options.isBorderArtDraw;
    const Domain::Tile *beforeTile =
        map_ ? map_->getTile(diff.position) : nullptr;
    if (!diff.after && !beforeTile && !inFootprint && !isErase &&
        !options.emitNullAfterReplacement) {
      continue;
    }

    PreviewTileData previewTile(diff.position.x - anchor_.x,
                                diff.position.y - anchor_.y,
                                diff.position.z - anchor_.z);
    previewTile.is_primary_footprint = effectiveFootprint;
    if (inFootprint) {
      if (options.showFootprintOverlay) {
        previewTile.zone_color = options.footprintTint;
        previewTile.is_erase_footprint = true;
      } else if (options.isOptBorderDraw &&
                 !canDrawOptionalBorder(brush_, *map_, diff.position,
                                        intent.context.forcePlace)) {
        previewTile.zone_color = kOptionalBorderColor;
        previewTile.is_invalid = true;
      }
    }
    if (diff.after) {
      appendClassifiedTileItems(previewTile, *diff.after, beforeTile,
                                effectiveFootprint, isErase);
      previewTile.replace_map_hooks = true;
    } else {
      if (beforeTile) {
        appendAllBeforeItemsAsRemoved(previewTile, *beforeTile);
        if (!previewTile.removed_items.empty() && brush_ != nullptr &&
            brush_->getType() == Brushes::BrushType::Carpet) {
          previewTile.use_closed_outer_silhouette = true;
        }
        previewTile.replace_map_hooks = true;
      }
      if (options.emitNullAfterReplacement) {
        previewTile.is_erase_preview = true;
        previewTile.replace_map_hooks = true;
      }
    }
    if (isErase) {
      previewTile.is_erase_preview = true;
      previewTile.replace_map_hooks = true;
    }
    if (previewTile.empty()) {
      continue;
    }

    bounds_.expand(previewTile.relativePosition);
    tiles_.push_back(std::move(previewTile));
  }
}

void AutoborderBrushPreviewProvider::emitRemainingFootprint(
    const std::vector<Domain::Position> &sortedFootprint,
    const std::vector<uint8_t> &emittedMask,
    const Autoborder::PlacementIntent &intent,
    const DiffEmitOptions &options) {
  if (options.showFootprintOverlay) {
    for (size_t i = 0; i < sortedFootprint.size(); ++i) {
      if (emittedMask[i] != 0u) {
        continue;
      }
      const auto &pos = sortedFootprint[i];
      PreviewTileData previewTile(pos.x - anchor_.x, pos.y - anchor_.y,
                                  pos.z - anchor_.z);
      previewTile.zone_color = options.footprintTint;
      previewTile.is_erase_footprint = true;
      bounds_.expand(previewTile.relativePosition);
      tiles_.push_back(std::move(previewTile));
    }
    return;
  }

  if (!options.isOptBorderDraw) {
    return;
  }
  for (size_t i = 0; i < sortedFootprint.size(); ++i) {
    if (emittedMask[i] != 0u) {
      continue;
    }
    const auto &pos = sortedFootprint[i];
    if (!canDrawOptionalBorder(brush_, *map_, pos, intent.context.forcePlace)) {
      PreviewTileData previewTile(pos.x - anchor_.x, pos.y - anchor_.y,
                                  pos.z - anchor_.z);
      previewTile.zone_color = kOptionalBorderColor;
      previewTile.is_invalid = true;
      bounds_.expand(previewTile.relativePosition);
      tiles_.push_back(std::move(previewTile));
    }
  }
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
  const Autoborder::AutoborderExperimentalConfig *expCfg =
      brushSettings_ ? &brushSettings_->getExperimentalAutoborder() : nullptr;

  const auto brushType = brush_->getType();
  const bool isEraser = (brushType == Brushes::BrushType::Eraser);
  const bool isCtrl = (modifiers_ & Brushes::Modifiers::Ctrl) != 0u;
  const bool isAlt = (modifiers_ & Brushes::Modifiers::Alt) != 0u;
  const bool isShift = (modifiers_ & Brushes::Modifiers::Shift) != 0u;
  const bool isEraseMode = isCtrl;
  const bool isWallAltClick =
      (!isEraseMode && !isShift && brushType == Brushes::BrushType::Wall &&
       isAlt);
  const uint32_t eraserTint =
      isCtrl ? kEraserSuperFootprintColor : kEraserFootprintColor;

  const bool drawOnFloorBelow =
      brushType == Brushes::BrushType::Ground && brushSettings_ &&
      brushSettings_->isDrawOnFloorBelow() && !isEraseMode && !isAlt;
  const bool floorBelowActive =
      drawOnFloorBelow && anchor_.z < Config::Map::MAX_FLOOR;
  if (drawOnFloorBelow && !floorBelowActive) {
    // At z >= MAX_FLOOR, commit is a no-op; emit empty preview to match.
    return;
  }

  if (frameCtx_.detail_tier == Core::PreviewDetailTier::FootprintMaskLod) {
    ensureFootprintCacheBuilt();
    bounds_ = boundsFromTileMask(cachedFootprintMask_);
    return;
  }

  const auto *groundBrush = Brushes::asBrush<Brushes::GroundBrush>(brush_);
  const bool previewBorder =
      !brushSettings_ || brushSettings_->getPreviewBorder();
  const bool borderArtActive =
      previewBorder && expCfg && expCfg->enable_border_art &&
      !floorBelowActive && Autoborder::supportsDualGridBrush(brush_);
  const bool isTableAltReplace =
      !isEraseMode && isAlt && brushType == Brushes::BrushType::Table;

  ensureFootprintCacheBuilt();
  std::vector<Domain::Position> positions;
  bool preFeathered = false;
  if (isWallAltClick) {
    positions.push_back(anchor_);
  } else if (cachedHasFeathering_) {
    positions.reserve(cachedFeatheredOffsets_.size());
    for (const auto &rel : cachedFeatheredOffsets_) {
      positions.emplace_back(anchor_.x + rel.x, anchor_.y + rel.y,
                             static_cast<int16_t>(anchor_.z + rel.z));
    }
    preFeathered = true;
  } else {
    positions = getPlacementPositions();
  }

  if (frameCtx_.detail_tier == Core::PreviewDetailTier::ViewportSpriteLod &&
      frameCtx_.has_viewport && !borderArtActive && !floorBelowActive) {
    const int32_t margin =
        (brushType == Brushes::BrushType::Carpet ||
         brushType == Brushes::BrushType::Border ||
         brushType == Brushes::BrushType::Eraser)
            ? 4
            : 2;
    const int32_t minX = frameCtx_.viewport_bounds.min_x - margin;
    const int32_t maxX = frameCtx_.viewport_bounds.max_x + margin;
    const int32_t minY = frameCtx_.viewport_bounds.min_y - margin;
    const int32_t maxY = frameCtx_.viewport_bounds.max_y + margin;
    std::erase_if(positions, [&](const Domain::Position &p) noexcept {
      return p.x < minX || p.x > maxX || p.y < minY || p.y > maxY;
    });
    if (positions.empty()) {
      return;
    }
  }

  if (floorBelowActive) {
    buildFloorBelowPreview(positions, expCfg);
    return;
  }

  if (isEraser && brushSettings_ &&
      (!brushSettings_->getAutoBorder() || !previewBorder)) {
    tiles_.reserve(positions.size());
    for (const auto &pos : positions) {
      PreviewTileData tile(pos.x - anchor_.x, pos.y - anchor_.y, pos.z - anchor_.z);
      tile.zone_color = eraserTint;
      tile.is_erase_footprint = true;
      bounds_.expand(tile.relativePosition);
      tiles_.push_back(std::move(tile));
    }
    return;
  }

  Autoborder::PlacementIntent intent = buildPlacementIntent(
      std::move(positions), isEraseMode, isWallAltClick, expCfg);
  intent.skipFeathering = preFeathered;

  Brushes::DrawContext::AltGroundReplaceState altReplace;
  const bool useLatchedAlt =
      latchedAltReplace_.has_value() && latchedAltReplace_->active;
  const bool altReplaceActive =
      !isEraseMode && !borderArtActive &&
      Brushes::Types::isGroundOrRawGroundBrush(brush_, clientData_) &&
      (isAlt || useLatchedAlt);
  if (altReplaceActive) {
    altReplace = useLatchedAlt
                     ? *latchedAltReplace_
                     : Brushes::Types::captureAltGroundReplaceState(
                           registry_, map_->getTile(anchor_));
    intent.context.modifiers |= Brushes::Modifiers::Alt;
    intent.context.isDragging = true;
    intent.context.altReplace = &altReplace;
  }

  const bool useDirectDraw =
      brushSettings_ && (!brushSettings_->getAutoBorder() || !previewBorder) &&
      brushType != Brushes::BrushType::OptionalBorder && !borderArtActive;
  const bool structureProtectionActive =
      brush_->getTraits().supportsStructureProtection &&
      (intent.context.protectWalls || intent.context.protectMountains);
  intent.skipAutoborderRebuild = useDirectDraw;

  engine_.planInto(*map_, intent, scratch_, diffsScratch_, true);
  const auto &diffs = diffsScratch_;
  const DiffEmitOptions emitOptions{
      .isEraseMode = isEraseMode,
      .isEraser = isEraser,
      .showFootprintOverlay = isEraser || isEraseMode,
      .isOptBorderDraw =
          (brushType == Brushes::BrushType::OptionalBorder) && !isEraseMode,
      .isBorderArtDraw = borderArtActive && !isEraseMode,
      .emitNullAfterReplacement =
          (brushType == Brushes::BrushType::Border) && !isEraseMode &&
          !useDirectDraw,
      .footprintTint = isEraser ? eraserTint : kCtrlEraseFootprintColor,
  };

  std::vector<Domain::Position> sortedFootprint = buildSortedFootprintPositions(
      *map_, intent.positions, groundBrush, borderArtActive && isEraseMode);
  std::vector<uint8_t> emittedMask(sortedFootprint.size(), 0u);

  tiles_.reserve(diffs.size() + sortedFootprint.size());
  emitPlannedDiffs(diffs, intent, sortedFootprint, emittedMask, emitOptions);
  emitRemainingFootprint(sortedFootprint, emittedMask, intent, emitOptions);
  if (!isEraseMode && !isEraser) {
    applyNoOpFootprintFallbackIfUnchanged();
  }

  if (tiles_.empty() && !isEraseMode && !altReplaceActive &&
      !isTableAltReplace && !borderArtActive && !structureProtectionActive &&
      (useDirectDraw || brushType != Brushes::BrushType::Border)) {
    appendFallbackFootprintPreview(intent.positions);
  }
}

} // namespace MapEditor::Services::Preview
