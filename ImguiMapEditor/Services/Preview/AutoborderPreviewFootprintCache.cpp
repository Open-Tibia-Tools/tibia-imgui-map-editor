#include "AutoborderPreviewFootprintCache.h"

#include "Brushes/Core/BrushCast.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/WallHollowStroke.h"
#include "Core/Config.h"
#include "Core/RenderLodPolicy.h"
#include "Domain/ChunkedMap.h"
#include "PreviewInternalHelpers.h"
#include "PreviewService.h"
#include "Brushes/AutoborderFootprintOps.h"
#include "Brushes/Core/AutoborderExperimentalConfig.h"
#include "Services/Autoborder/DualGridBorderPlanner.h"
#include "Brushes/Core/IBrushSettings.h"
#include <algorithm>
#include <array>
#include <limits>
#include <utility>
#include <vector>

namespace MapEditor::Services::Preview {

namespace {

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
                              std::span<const Domain::Position> positions,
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
      for (int64_t dy = -2; dy <= 1; ++dy) {
        for (int64_t dx = -2; dx <= 1; ++dx) {
          tryPush(static_cast<int64_t>(p.x) + dx,
                  static_cast<int64_t>(p.y) + dy, p.z);
        }
      }
    } else {
      for (const auto &[dx, dy] : kBorderArtEraseDiamond) {
        tryPush(static_cast<int64_t>(p.x) + dx,
                static_cast<int64_t>(p.y) + dy, p.z);
      }
    }
  }
  return expanded;
}

void stampBorderArtEraseLocalMask(
    std::span<const Domain::Position> localPositions, bool full4x4,
    Domain::ChunkTileMask &out) {
  for (const auto &p : localPositions) {
    if (full4x4) {
      for (int32_t dy = -2; dy <= 1; ++dy) {
        (void)out.stampRowSpan(p.y + dy, p.x - 2, p.x + 1, 0);
      }
    } else {
      for (const auto &[dx, dy] : kBorderArtEraseDiamond) {
        (void)out.set(p.x + dx, p.y + dy, 0);
      }
    }
  }
}

} // namespace

AutoborderPreviewFootprintCache::AutoborderPreviewFootprintCache(
    const ::MapEditor::Brushes::IBrush *brush,
    const ::MapEditor::Brushes::IBrushSettings *brushSettings,
    const Domain::ChunkedMap *map) noexcept
    : brush_(brush), brushSettings_(brushSettings), map_(map) {}

void AutoborderPreviewFootprintCache::setCustomPositions(
    std::vector<Domain::Position> positions) {
  customPositions_ = std::move(positions);
  customChunkCount_ = countFootprintChunks(customPositions_);
  ++customPositionsRev_;
}

void AutoborderPreviewFootprintCache::clearCustomPositions() {
  customPositions_.clear();
  customChunkCount_ = 0u;
  ++customPositionsRev_;
}

size_t AutoborderPreviewFootprintCache::estimateTileCount(
    uint32_t modifiers) const {
  if (!brush_) {
    return 0u;
  }
  const bool isEraseMode =
      (modifiers & ::MapEditor::Brushes::Modifiers::Ctrl) != 0u;
  const bool isShift =
      (modifiers & ::MapEditor::Brushes::Modifiers::Shift) != 0u;
  const bool isAlt = (modifiers & ::MapEditor::Brushes::Modifiers::Alt) != 0u;
  if (!isEraseMode && !isShift && isAlt &&
      brush_->getType() == ::MapEditor::Brushes::BrushType::Wall) {
    return 1u;
  }
  if (!customPositions_.empty()) {
    return customPositions_.size();
  }
  if (!brushSettings_) {
    return 1u;
  }
  const auto fp = brushSettings_->getBrushFootprint();
  if (brush_->getType() == ::MapEditor::Brushes::BrushType::Wall &&
      (fp.span_x > 1 || fp.span_y > 1)) {
    return static_cast<size_t>(std::max(1, 2 * (fp.span_x + fp.span_y) - 4));
  }
  return static_cast<size_t>(std::max(1, fp.span_x)) *
         static_cast<size_t>(std::max(1, fp.span_y));
}

size_t AutoborderPreviewFootprintCache::estimateChunkCount(
    const Domain::Position &anchor) const {
  if (!brush_) {
    return 0u;
  }
  if (!customPositions_.empty()) {
    return std::max<size_t>(1u, customChunkCount_);
  }
  return brushSettings_
             ? estimateFootprintChunkCount(brushSettings_->getBrushFootprint(),
                                           anchor, 1)
             : 1u;
}

std::vector<Domain::Position>
AutoborderPreviewFootprintCache::buildLocalBasePositions() const {
  if (!brushSettings_) {
    return {{0, 0, 0}};
  }
  const auto offsets = brushSettings_->getCachedOffsets();
  std::vector<Domain::Position> rel;
  rel.reserve(offsets.size());
  for (const auto &[dx, dy] : offsets) {
    rel.emplace_back(dx, dy, 0);
  }
  return rel;
}

void AutoborderPreviewFootprintCache::populateBorderArtMask(
    bool isEraseMode, uint32_t seed,
    const ::MapEditor::Brushes::AutoborderExperimentalConfig &expCfg) {
  const auto baseRel = buildLocalBasePositions();
  if (isEraseMode) {
    const auto *gb =
        ::MapEditor::Brushes::asBrush<::MapEditor::Brushes::GroundBrush>(
            brush_);
    stampBorderArtEraseLocalMask(
        baseRel, gb != nullptr && Autoborder::is25DCliffGroundBrush(*gb),
        cachedFootprintMask_);
    return;
  }
  const uint32_t featureSeed =
      ::MapEditor::Brushes::computeWorldStableFeatureSeed(brush_, seed);
  for (const auto &v : Autoborder::generateBorderArtStampVertices(
           {0, 0, 0}, baseRel, featureSeed, expCfg.border_art_stamp_pattern)) {
    (void)cachedFootprintMask_.stampRowSpan(v.y - 1, v.x - 1, v.x, 0);
    (void)cachedFootprintMask_.stampRowSpan(v.y, v.x - 1, v.x, 0);
  }
}

void AutoborderPreviewFootprintCache::populateWallMask() {
  const auto offsets = brushSettings_->getCachedOffsets();
  if (offsets.size() > 1u) {
    for (const auto &p :
         ::MapEditor::Brushes::computeOuterBoundary8FromOffsets({0, 0, 0},
                                                                  offsets)) {
      (void)cachedFootprintMask_.set(p);
    }
  } else {
    (void)cachedFootprintMask_.set(0, 0, 0);
  }
}

void AutoborderPreviewFootprintCache::populateFeatheredMask(
    uint32_t seed,
    const ::MapEditor::Brushes::AutoborderExperimentalConfig &expCfg) {
  const uint32_t featureSeed =
      ::MapEditor::Brushes::computeWorldStableFeatureSeed(brush_, seed);
  cachedFeatheredOffsets_ = ::MapEditor::Brushes::applyOrganicFeathering(
      buildLocalBasePositions(), featureSeed, expCfg.edge_feathering_strength,
      expCfg.edge_feathering_scale);
  for (const auto &p : cachedFeatheredOffsets_) {
    (void)cachedFootprintMask_.set(p);
  }
  cachedHasFeathering_ = true;
}

void AutoborderPreviewFootprintCache::ensureBuilt(
    const Domain::Position &anchor, uint32_t modifiers, uint32_t seed) {
  if (!brush_) {
    cachedFootprintMask_.clear();
    cachedFeatheredOffsets_.clear();
    cachedHasFeathering_ = false;
    footprintCacheValid_ = true;
    return;
  }

  const uint64_t settingsRev =
      brushSettings_ ? brushSettings_->getRevision() : 0u;
  const uint32_t shapeMods =
      modifiers & (::MapEditor::Brushes::Modifiers::Ctrl |
                   ::MapEditor::Brushes::Modifiers::Alt |
                   ::MapEditor::Brushes::Modifiers::Shift);
  const bool customValid =
      customPositions_.empty() || (fpCustomAnchor_ == anchor);
  if (footprintCacheValid_ && fpSettingsRev_ == settingsRev &&
      fpSeed_ == seed && fpShapeMods_ == shapeMods &&
      fpCustomRev_ == customPositionsRev_ && customValid) {
    return;
  }

  cachedFootprintMask_.clear();
  cachedFeatheredOffsets_.clear();
  cachedHasFeathering_ = false;

  const auto brushType = brush_->getType();
  const bool isEraseMode =
      (shapeMods & ::MapEditor::Brushes::Modifiers::Ctrl) != 0u;
  const bool isAlt = (shapeMods & ::MapEditor::Brushes::Modifiers::Alt) != 0u;
  const bool isShift =
      (shapeMods & ::MapEditor::Brushes::Modifiers::Shift) != 0u;
  const bool isWallAltClick =
      !isEraseMode && !isShift &&
      brushType == ::MapEditor::Brushes::BrushType::Wall && isAlt;
  const auto *expCfg =
      brushSettings_ ? &brushSettings_->getExperimentalAutoborder() : nullptr;
  const bool previewBorder =
      !brushSettings_ || brushSettings_->getPreviewBorder();
  const bool drawOnFloorBelow =
      brushType == ::MapEditor::Brushes::BrushType::Ground && brushSettings_ &&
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

  if (isWallAltClick) {
    (void)cachedFootprintMask_.set(0, 0, 0);
  } else if (!customPositions_.empty()) {
    for (const auto &p : customPositions_) {
      (void)cachedFootprintMask_.set(p.x - anchor.x, p.y - anchor.y,
                                     static_cast<int16_t>(p.z - anchor.z));
    }
    fpCustomAnchor_ = anchor;
  } else if (borderArtActive) {
    populateBorderArtMask(isEraseMode, seed, *expCfg);
  } else if (brushType == ::MapEditor::Brushes::BrushType::Wall &&
             brushSettings_) {
    populateWallMask();
  } else if (featherActive) {
    populateFeatheredMask(seed, *expCfg);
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

std::optional<PreviewFootprintMaskView>
AutoborderPreviewFootprintCache::buildMaskView(
    const Domain::Position &anchor, uint32_t modifiers) const {
  if (!brush_ || !map_ || !footprintCacheValid_ ||
      cachedFootprintMask_.empty()) {
    return std::nullopt;
  }
  const auto brushType = brush_->getType();
  const bool isEraseMode =
      (modifiers & ::MapEditor::Brushes::Modifiers::Ctrl) != 0u;
  const bool isAlt = (modifiers & ::MapEditor::Brushes::Modifiers::Alt) != 0u;
  if (brushType == ::MapEditor::Brushes::BrushType::Ground && brushSettings_ &&
      brushSettings_->isDrawOnFloorBelow() && !isEraseMode && !isAlt &&
      anchor.z >= Config::Map::MAX_FLOOR) {
    return std::nullopt;
  }

  const bool isEraser = (brushType == ::MapEditor::Brushes::BrushType::Eraser);
  const bool isOptBorder =
      (brushType == ::MapEditor::Brushes::BrushType::OptionalBorder);
  uint32_t zoneColor = 0u;
  if (isOptBorder && !isEraseMode) {
    zoneColor = kOptionalBorderColor;
  } else if (isEraser) {
    zoneColor =
        isEraseMode ? kEraserSuperFootprintColor : kEraserFootprintColor;
  } else if (isEraseMode) {
    zoneColor = kCtrlEraseFootprintColor;
  }

  return PreviewFootprintMaskView{
      .mask = &cachedFootprintMask_,
      .origin = anchor,
      .is_world_space = false,
      .is_destructive = isEraser || isEraseMode,
      .is_invalid = false,
      .zone_color = zoneColor,
      .use_map_bounds = true,
  };
}

PreviewBounds AutoborderPreviewFootprintCache::getMaskBounds() const noexcept {
  return boundsFromTileMask(cachedFootprintMask_);
}

std::vector<Domain::Position>
AutoborderPreviewFootprintCache::buildPlacementPositions(
    const Domain::Position &anchor) const {
  if (!customPositions_.empty()) {
    return customPositions_;
  }
  std::vector<Domain::Position> positions;
  if (!brushSettings_ || !brush_) {
    positions.push_back(anchor);
    return positions;
  }

  const auto offsets = brushSettings_->getCachedOffsets();
  if (brush_->getType() == ::MapEditor::Brushes::BrushType::Wall &&
      offsets.size() > 1u) {
    return ::MapEditor::Brushes::computeOuterBoundary8FromOffsets(anchor,
                                                                   offsets);
  }

  positions.reserve(offsets.size());
  for (const auto &[dx, dy] : offsets) {
    positions.emplace_back(anchor.x + dx, anchor.y + dy, anchor.z);
  }
  return positions;
}

ResolvedPlacementPositions
AutoborderPreviewFootprintCache::resolvePlacementPositions(
    const PlacementResolveRequest &request) {
  ensureBuilt(request.anchor, request.modifiers, request.seed);

  ResolvedPlacementPositions result;
  if (request.isWallAltClick) {
    result.positions.push_back(request.anchor);
  } else if (cachedHasFeathering_) {
    result.positions.reserve(cachedFeatheredOffsets_.size());
    for (const auto &rel : cachedFeatheredOffsets_) {
      result.positions.emplace_back(
          request.anchor.x + rel.x, request.anchor.y + rel.y,
          static_cast<int16_t>(request.anchor.z + rel.z));
    }
    result.preFeathered = true;
  } else {
    result.positions = buildPlacementPositions(request.anchor);
  }

  if (request.frameCtx &&
      request.frameCtx->detail_tier ==
          Core::PreviewDetailTier::ViewportSpriteLod &&
      request.frameCtx->has_viewport && !request.borderArtActive &&
      !request.floorBelowActive) {
    const int32_t margin =
        (brush_ &&
         (brush_->getType() == ::MapEditor::Brushes::BrushType::Carpet ||
          brush_->getType() == ::MapEditor::Brushes::BrushType::Border ||
          brush_->getType() == ::MapEditor::Brushes::BrushType::Eraser))
            ? 4
            : 2;
    const int32_t minX = request.frameCtx->viewport_bounds.min_x - margin;
    const int32_t maxX = request.frameCtx->viewport_bounds.max_x + margin;
    const int32_t minY = request.frameCtx->viewport_bounds.min_y - margin;
    const int32_t maxY = request.frameCtx->viewport_bounds.max_y + margin;
    std::erase_if(result.positions, [&](const Domain::Position &p) noexcept {
      return p.x < minX || p.x > maxX || p.y < minY || p.y > maxY;
    });
    if (result.positions.empty()) {
      result.clippedToEmpty = true;
    }
  }

  return result;
}

std::vector<Domain::Position>
AutoborderPreviewFootprintCache::buildSortedFootprintPositions(
    const Domain::ChunkedMap &map,
    std::span<const Domain::Position> positions,
    const ::MapEditor::Brushes::GroundBrush *groundBrush,
    bool borderArtErase) {
  std::vector<Domain::Position> sorted;
  if (borderArtErase) {
    const bool full4x4 = groundBrush != nullptr &&
                         Autoborder::is25DCliffGroundBrush(*groundBrush);
    sorted = expandBorderArtEraseFootprint(map, positions, full4x4);
  } else {
    sorted.assign(positions.begin(), positions.end());
  }
  std::sort(sorted.begin(), sorted.end());
  sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
  return sorted;
}

} // namespace MapEditor::Services::Preview
