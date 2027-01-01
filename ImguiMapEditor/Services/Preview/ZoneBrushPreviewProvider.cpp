#include "ZoneBrushPreviewProvider.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Types/ZoneBrush.h"
#include "Core/RenderLodPolicy.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Tile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/TileZoneStoreBase.h"
#include "PreviewService.h"
#include "Brushes/Core/IBrushSettings.h"
#include <algorithm>
#include <array>

namespace MapEditor::Services::Preview {

namespace {
constexpr uint32_t kClearZoneColor = 0x80FF4444u;
} // namespace

ZoneBrushPreviewProvider::ZoneBrushPreviewProvider(
    uint32_t color,
    const ::MapEditor::Brushes::IBrushSettings *brushSettings,
    bool singleTileOnly, Core::TileIndicatorType indicator,
    const ::MapEditor::Brushes::IBrush *brush, const Domain::ChunkedMap *map)
    : color_(color), brushSettings_(brushSettings),
      singleTileOnly_(singleTileOnly), indicator_(indicator),
      brush_(brush), map_(map) {
  buildPreview();
}

uint32_t ZoneBrushPreviewProvider::resolveActiveColor() const {
  if (brush_ && brush_->getType() == ::MapEditor::Brushes::BrushType::Zone) {
    if (const auto *zoneBrush = ::MapEditor::Brushes::asBrush<::MapEditor::Brushes::ZoneBrush>(brush_)) {
      const uint16_t zid = zoneBrush->getZoneId();
      if (zid == 0) {
        return kClearZoneColor;
      }
      const auto c = Domain::TileZoneStoreBase::colorForId(zid);
      return (0x80u << 24) | (static_cast<uint32_t>(c.r) << 16) |
             (static_cast<uint32_t>(c.g) << 8) | static_cast<uint32_t>(c.b);
    }
  }
  return color_;
}

bool ZoneBrushPreviewProvider::isActive() const {
  return resolveActiveColor() != 0 ||
         indicator_ != Core::TileIndicatorType::None;
}

Domain::Position ZoneBrushPreviewProvider::getAnchorPosition() const {
  return anchor_;
}

bool ZoneBrushPreviewProvider::checkSettingsChanged() const {
  if (resolveActiveColor() != cachedColor_) {
    return true;
  }
  if (brush_ && map_ && hasCursor_) {
    if (map_->getRevision() != cachedMapRevision_) {
      return true;
    }
    if (brush_->canDraw(*map_, anchor_) != cachedAnchorValid_) {
      return true;
    }
  }
  if (!customPositions_.empty() || singleTileOnly_) {
    return false;
  }
  if (!brushSettings_) {
    return false;
  }
  return brushSettings_->getRevision() != cachedSettingsRevision_;
}

void ZoneBrushPreviewProvider::prepareFootprint() {
  if (singleTileOnly_) return;
  if (resolveActiveColor() == 0u) return;
  ensureRelativeMaskBuilt();
  if (cachedRelativeMask_.empty()) return;
  if (resolveValidityMode() == ValidityMode::PerTileGround) {
    ensureOccupancySplitBuilt();
  }
}

void ZoneBrushPreviewProvider::prepare() {
  if (checkSettingsChanged()) {
    needsRegen_ = true;
  }

  if (needsRegen_) {
    buildPreview();
  } else {
    prepareFootprint();
  }
}

const std::vector<PreviewTileData> &ZoneBrushPreviewProvider::getTiles() const {
  return tiles_;
}

PreviewBounds ZoneBrushPreviewProvider::getBounds() const { return bounds_; }

void ZoneBrushPreviewProvider::updateCursorPosition(
    const Domain::Position &cursor) {
  const bool moved = !hasCursor_ || cursor != anchor_;
  hasCursor_ = true;
  anchor_ = cursor;
  if (!singleTileOnly_ &&
      frameCtx_.detail_tier == Core::PreviewDetailTier::FootprintMaskLod &&
      customPositions_.empty()) {
    return;
  }
  if (moved && ((brush_ && map_) || !customPositions_.empty() ||
                frameCtx_.detail_tier ==
                    Core::PreviewDetailTier::ViewportSpriteLod)) {
    needsRegen_ = true;
  }
}

void ZoneBrushPreviewProvider::updateFrameContext(
    const PreviewFrameContext &ctx) {
  const bool tierChanged = (ctx.detail_tier != frameCtx_.detail_tier);
  const bool vpChanged =
      ctx.detail_tier == Core::PreviewDetailTier::ViewportSpriteLod &&
      (ctx.has_viewport != frameCtx_.has_viewport ||
       ctx.viewport_bounds != frameCtx_.viewport_bounds);
  frameCtx_ = ctx;
  if (!singleTileOnly_ && (tierChanged || vpChanged)) {
    needsRegen_ = true;
  }
}

size_t ZoneBrushPreviewProvider::getEstimatedTileCount() const {
  if (singleTileOnly_) {
    return 1u;
  }
  if (!customPositions_.empty()) {
    return customPositions_.size();
  }
  if (!brushSettings_) {
    return 1u;
  }
  const auto fp = brushSettings_->getBrushFootprint();
  return static_cast<size_t>(std::max(1, fp.span_x)) *
         static_cast<size_t>(std::max(1, fp.span_y));
}

size_t ZoneBrushPreviewProvider::getEstimatedChunkCount() const {
  if (singleTileOnly_) {
    return 1u;
  }
  if (!customPositions_.empty()) {
    return std::max<size_t>(1u, customChunkCount_);
  }
  return brushSettings_
             ? estimateFootprintChunkCount(brushSettings_->getBrushFootprint(),
                                           anchor_)
             : 1u;
}

void ZoneBrushPreviewProvider::setCustomFootprintOverride(
    std::vector<Domain::Position> positions) {
  customPositions_ = std::move(positions);
  customChunkCount_ = countFootprintChunks(customPositions_);
  ++customPositionsRev_;
  needsRegen_ = true;
}

void ZoneBrushPreviewProvider::clearCustomFootprintOverride() {
  customPositions_.clear();
  customChunkCount_ = 0u;
  ++customPositionsRev_;
  needsRegen_ = true;
}

void ZoneBrushPreviewProvider::ensureRelativeMaskBuilt() {
  const uint64_t settingsRev =
      brushSettings_ ? brushSettings_->getRevision() : 0u;
  const bool customValid =
      customPositions_.empty() || (relMaskCustomAnchor_ == anchor_);
  if (relativeMaskValid_ && relMaskSettingsRev_ == settingsRev &&
      relMaskCustomRev_ == customPositionsRev_ && customValid) {
    return;
  }

  cachedRelativeMask_.clear();
  if (!customPositions_.empty()) {
    for (const auto &p : customPositions_) {
      (void)cachedRelativeMask_.set(p.x - anchor_.x, p.y - anchor_.y,
                                    static_cast<int16_t>(p.z - anchor_.z));
    }
    relMaskCustomAnchor_ = anchor_;
  } else if (singleTileOnly_ || !brushSettings_) {
    (void)cachedRelativeMask_.set(0, 0, 0);
  } else {
    stampBrushFootprintToMask(brushSettings_->getBrushFootprint(),
                              cachedRelativeMask_);
  }

  relativeMaskValid_ = true;
  relMaskSettingsRev_ = settingsRev;
  relMaskCustomRev_ = customPositionsRev_;
  occSplitValid_ = false;
}

ZoneBrushPreviewProvider::ValidityMode
ZoneBrushPreviewProvider::resolveValidityMode() const {
  if (!brush_ || !map_ || !hasCursor_) {
    return ValidityMode::AllValid;
  }
  const auto brushType = brush_->getType();
  if (brushType == ::MapEditor::Brushes::BrushType::House) {
    return brush_->canDraw(*map_, anchor_) ? ValidityMode::AllValid
                                           : ValidityMode::AllInvalid;
  }
  if (brushType == ::MapEditor::Brushes::BrushType::Flag) {
    return ValidityMode::PerTileGround;
  }
  if (brushType == ::MapEditor::Brushes::BrushType::Zone) {
    const auto &sys = map_->getFormatProfile().zone_system_id;
    if (sys.empty()) {
      return ValidityMode::AllInvalid;
    }
    if (sys == Domain::ZoneSystems::kCanary) {
      const auto *store = map_->getCanaryZoneStore();
      const auto *zb = ::MapEditor::Brushes::asBrush<::MapEditor::Brushes::ZoneBrush>(brush_);
      const uint16_t zid = zb ? zb->getZoneId() : 0u;
      if (!store || zid == 0u || !store->getZones().contains(zid)) {
        return ValidityMode::AllInvalid;
      }
      return ValidityMode::PerTileGround;
    }
    if (sys == Domain::ZoneSystems::kTfs) {
      return map_->getTfsZoneStore() ? ValidityMode::PerTileGround
                                     : ValidityMode::AllInvalid;
    }
    return ValidityMode::PerTileBrush;
  }
  return ValidityMode::PerTileBrush;
}

void ZoneBrushPreviewProvider::ensureOccupancySplitBuilt() {
  const uint32_t mapRev = map_ ? map_->getRevision() : 0u;
  const uint64_t relGen = cachedRelativeMask_.getGeneration();
  if (occSplitValid_ && occSplitAnchor_ == anchor_ &&
      occSplitRelGen_ == relGen && occSplitMapRev_ == mapRev) {
    return;
  }

  scratchWorldMask_.clear();
  worldValidMask_.clear();
  worldInvalidMask_.clear();
  (void)scratchWorldMask_.stampBitmaskAt(cachedRelativeMask_, anchor_);

  scratchWorldMask_.forEachChunk([&](const Domain::ChunkCoord &coord,
                                     const Domain::ChunkBitmask32 &fpBits) {
    if (fpBits.count == 0u) return;
    const Domain::Chunk *chunk =
        map_ ? map_->getChunk(coord.x, coord.y, coord.z) : nullptr;
    if (!chunk || chunk->isEmpty()) {
      (void)worldInvalidMask_.setChunkMask(coord.x, coord.y, coord.z,
                                           fpBits.rows);
      return;
    }

    std::array<uint32_t, 32> occRows{};
    chunk->forEachTileWithCoords(
        [&occRows](const Domain::Tile *tile, int lx, int ly) {
          if (tile && tile->hasGround()) {
            occRows[static_cast<size_t>(ly)] |=
                (uint32_t{1} << static_cast<unsigned>(lx));
          }
        });

    std::array<uint32_t, 32> validRows{};
    std::array<uint32_t, 32> invalidRows{};
    uint32_t anyValid = 0u;
    uint32_t anyInvalid = 0u;
    for (size_t ly = 0u; ly < 32u; ++ly) {
      const uint32_t fp = fpBits.rows[ly];
      if (fp == 0u) continue;
      validRows[ly] = fp & occRows[ly];
      invalidRows[ly] = fp & ~occRows[ly];
      anyValid |= validRows[ly];
      anyInvalid |= invalidRows[ly];
    }
    if (anyValid != 0u) {
      (void)worldValidMask_.setChunkMask(coord.x, coord.y, coord.z, validRows);
    }
    if (anyInvalid != 0u) {
      (void)worldInvalidMask_.setChunkMask(coord.x, coord.y, coord.z,
                                           invalidRows);
    }
  });

  occSplitValid_ = true;
  occSplitAnchor_ = anchor_;
  occSplitRelGen_ = relGen;
  occSplitMapRev_ = mapRev;
}

std::optional<PreviewFootprintMaskView>
ZoneBrushPreviewProvider::getFootprintMask() const {
  if (singleTileOnly_) return std::nullopt;
  const uint32_t activeColor = resolveActiveColor();
  if (activeColor == 0u) return std::nullopt;
  if (!relativeMaskValid_ || cachedRelativeMask_.empty()) return std::nullopt;

  const ValidityMode mode = resolveValidityMode();
  if (mode == ValidityMode::PerTileGround) {
    if (!occSplitValid_) return std::nullopt;
    return PreviewFootprintMaskView{
        .mask = !worldValidMask_.empty() ? &worldValidMask_ : nullptr,
        .invalid_mask =
            !worldInvalidMask_.empty() ? &worldInvalidMask_ : nullptr,
        .origin = {0, 0, 0},
        .is_world_space = true,
        .is_destructive = false,
        .is_invalid = worldValidMask_.empty() && !worldInvalidMask_.empty(),
        .zone_color = activeColor,
        .use_map_bounds = true,
    };
  }
  return PreviewFootprintMaskView{
      .mask = &cachedRelativeMask_,
      .origin = anchor_,
      .is_world_space = false,
      .is_destructive = (brush_ == nullptr),
      .is_invalid = (mode == ValidityMode::AllInvalid),
      .zone_color = activeColor,
      .use_map_bounds = true,
  };
}

void ZoneBrushPreviewProvider::regenerate() { buildPreview(); }

void ZoneBrushPreviewProvider::buildPreview() {
  tiles_.clear();
  bounds_ = PreviewBounds();
  needsRegen_ = false;
  if (++contentRevision_ == 0u) contentRevision_ = 1u;

  const uint32_t activeColor = resolveActiveColor();
  cachedColor_ = activeColor;
  if (brushSettings_) cachedSettingsRevision_ = brushSettings_->getRevision();
  if (map_) cachedMapRevision_ = map_->getRevision();
  if (brush_ && map_ && hasCursor_) {
    cachedAnchorValid_ = brush_->canDraw(*map_, anchor_);
  }
  if (activeColor == 0 && indicator_ == Core::TileIndicatorType::None) return;

  ensureRelativeMaskBuilt();
  const ValidityMode mode = resolveValidityMode();
  if (mode == ValidityMode::PerTileGround) {
    ensureOccupancySplitBuilt();
  }
  if (!singleTileOnly_ &&
      frameCtx_.detail_tier == Core::PreviewDetailTier::FootprintMaskLod) {
    bounds_ = boundsFromTileMask(cachedRelativeMask_);
    return;
  }
  const bool clipToViewport =
      !singleTileOnly_ &&
      frameCtx_.detail_tier == Core::PreviewDetailTier::ViewportSpriteLod &&
      frameCtx_.has_viewport;
  const int32_t clipMinX = frameCtx_.viewport_bounds.min_x - 1;
  const int32_t clipMaxX = frameCtx_.viewport_bounds.max_x + 1;
  const int32_t clipMinY = frameCtx_.viewport_bounds.min_y - 1;
  const int32_t clipMaxY = frameCtx_.viewport_bounds.max_y + 1;

  tiles_.reserve(cachedRelativeMask_.tileCount());
  cachedRelativeMask_.forEachPosition([&](const Domain::Position &rel) {
    const Domain::Position worldPos{anchor_.x + rel.x, anchor_.y + rel.y,
                                    static_cast<int16_t>(anchor_.z + rel.z)};
    if (clipToViewport && (worldPos.x < clipMinX || worldPos.x > clipMaxX ||
                           worldPos.y < clipMinY || worldPos.y > clipMaxY)) {
      return;
    }
    PreviewTileData tile(rel);
    tile.zone_color = activeColor;
    tile.indicator_type = indicator_;
    if (mode == ValidityMode::AllInvalid) {
      tile.is_invalid = true;
    } else if (mode == ValidityMode::PerTileGround) {
      tile.is_invalid = worldInvalidMask_.contains(worldPos);
    } else if (mode == ValidityMode::PerTileBrush && brush_ && map_) {
      tile.is_invalid = !brush_->canDraw(*map_, worldPos);
    }
    tiles_.push_back(std::move(tile));
    bounds_.expand(rel);
  });
}

} // namespace MapEditor::Services::Preview
