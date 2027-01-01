#include "DoodadBrushPreviewProvider.h"

#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/DoodadPlacementPlanner.h"
#include "Core/RenderLodPolicy.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "PreviewInternalHelpers.h"
#include "PreviewService.h"
#include "Brushes/Core/IBrushSettings.h"
#include "Utils/HashUtils.h"
#include <algorithm>
#include <array>
#include <random>
#include <span>

namespace MapEditor::Services::Preview {

namespace {

constexpr uint32_t kEraseDoomedTint = 0x90FF3333u;
constexpr uint32_t kEraseProtectedTint = 0x35888888u;

uint32_t randomUint32() {
  std::random_device rd;
  return rd();
}

} // namespace

DoodadBrushPreviewProvider::DoodadBrushPreviewProvider(
    const ::MapEditor::Brushes::DoodadBrush &brush,
    const ::MapEditor::Brushes::IBrushSettings *brushSettings,
    const Domain::ChunkedMap *map)
    : brush_(brush), brushSettings_(brushSettings), map_(map),
      previewNonce_(1337u) {
  buildPreview();
}

bool DoodadBrushPreviewProvider::isActive() const { return true; }

Domain::Position DoodadBrushPreviewProvider::getAnchorPosition() const {
  return anchor_;
}

DoodadBrushPreviewProvider::StampKey
DoodadBrushPreviewProvider::makeCurrentStampKey() const {
  return StampKey{
      .seed = buildStableSeed(),
      .variation = brush_.getVariation(),
      .thickness = brush_.getThickness(),
      .thicknessNum = brush_.getThicknessNumerator(),
      .thicknessDen = brush_.getThicknessDenominator(),
      .useCustomThickness =
          brushSettings_ && brushSettings_->getUseCustomThickness(),
      .customThicknessMod =
          brushSettings_ ? brushSettings_->getCustomThicknessMod() : 1.0f,
      .settingsRev = brushSettings_ ? brushSettings_->getRevision() : 0u,
      .ctrlErase = (modifiers_ & ::MapEditor::Brushes::Modifiers::Ctrl) != 0,
  };
}

bool DoodadBrushPreviewProvider::checkSettingsChanged() const {
  const StampKey key = makeCurrentStampKey();
  const bool forcePlace = ::MapEditor::Brushes::Modifiers::isForcePlace(modifiers_);
  const bool eraseLike =
      brushSettings_ && brushSettings_->getDoodadBrushEraseLike();
  const bool leaveUnique =
      !brushSettings_ || brushSettings_->getEraserLeaveUniqueItems();
  const uint32_t mapRev = map_ ? map_->getRevision() : 0u;
  return key != lastPreviewKey_ || forcePlace != lastForcePlace_ ||
         eraseLike != lastEraseLike_ || leaveUnique != lastLeaveUnique_ ||
         mapRev != lastMapRevision_;
}

void DoodadBrushPreviewProvider::prepareFootprint() {
  ensureStampAndMaskCached();
}

void DoodadBrushPreviewProvider::prepare() {
  if (checkSettingsChanged()) {
    needsRegen_ = true;
  }

  if (needsRegen_) {
    buildPreview();
  } else {
    ensureStampAndMaskCached();
  }
}

const std::vector<PreviewTileData> &DoodadBrushPreviewProvider::getTiles() const {
  return tiles_;
}

PreviewBounds DoodadBrushPreviewProvider::getBounds() const { return bounds_; }

PreviewStyle DoodadBrushPreviewProvider::getStyle() const {
  return PreviewStyle::Ghost;
}

void DoodadBrushPreviewProvider::updateCursorPosition(
    const Domain::Position &cursor) {
  if (anchor_ == cursor) {
    return;
  }
  anchor_ = cursor;
  if (frameCtx_.detail_tier != Core::PreviewDetailTier::FootprintMaskLod) {
    needsRegen_ = true;
  }
}

void DoodadBrushPreviewProvider::updateModifiers(uint32_t modifiers) {
  const bool prevForce = ::MapEditor::Brushes::Modifiers::isForcePlace(modifiers_);
  const bool nextForce = ::MapEditor::Brushes::Modifiers::isForcePlace(modifiers);
  const bool prevCtrl = (modifiers_ & ::MapEditor::Brushes::Modifiers::Ctrl) != 0;
  const bool nextCtrl = (modifiers & ::MapEditor::Brushes::Modifiers::Ctrl) != 0;
  modifiers_ = modifiers;
  if (prevForce != nextForce || prevCtrl != nextCtrl) {
    needsRegen_ = true;
  }
}

void DoodadBrushPreviewProvider::updateFrameContext(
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

size_t DoodadBrushPreviewProvider::getEstimatedTileCount() const {
  if (stampCacheValid_) {
    return cachedFootprintMask_.tileCount();
  }
  if (brush_.isOneSize() || !brushSettings_) {
    return 1u;
  }
  const auto fp = brushSettings_->getBrushFootprint();
  return static_cast<size_t>(std::max(1, fp.span_x)) *
         static_cast<size_t>(std::max(1, fp.span_y));
}

size_t DoodadBrushPreviewProvider::getEstimatedChunkCount() const {
  if (stampCacheValid_) {
    return std::max<size_t>(1u, cachedFootprintMask_.chunkCount());
  }
  if (brush_.isOneSize() || !brushSettings_) {
    return 1u;
  }
  return estimateFootprintChunkCount(brushSettings_->getBrushFootprint(),
                                     anchor_);
}

void DoodadBrushPreviewProvider::ensureStampAndMaskCached() {
  const StampKey key = makeCurrentStampKey();
  if (stampCacheValid_ && cachedStampKey_ == key) {
    return;
  }

  cachedFootprintMask_.clear();
  if (key.ctrlErase) {
    cachedRawStamp_.clear();
    if (!brush_.isOneSize() && brushSettings_) {
      stampBrushFootprintToMask(brushSettings_->getBrushFootprint(),
                                cachedFootprintMask_);
    } else {
      (void)cachedFootprintMask_.set(0, 0, 0);
    }
  } else {
    cachedRawStamp_ = ::MapEditor::Brushes::DoodadPlacementPlanner::generateRawStamp(
        brush_, brushSettings_, key.variation, key.seed);
    for (const auto &pt : cachedRawStamp_) {
      (void)cachedFootprintMask_.set(pt.relativePosition);
    }
  }

  stampCacheValid_ = true;
  cachedStampKey_ = key;
}

std::optional<PreviewFootprintMaskView>
DoodadBrushPreviewProvider::getFootprintMask() const {
  if (!stampCacheValid_ || cachedFootprintMask_.empty()) {
    return std::nullopt;
  }
  const bool ctrlErase = (modifiers_ & ::MapEditor::Brushes::Modifiers::Ctrl) != 0;
  return PreviewFootprintMaskView{
      .mask = &cachedFootprintMask_,
      .origin = anchor_,
      .is_world_space = false,
      .is_destructive = ctrlErase,
      .is_invalid = false,
      .zone_color = ctrlErase ? kCtrlEraseFootprintColor : 0u,
      .use_map_bounds = true,
  };
}

void DoodadBrushPreviewProvider::setSeedState(uint32_t nonce,
                                              size_t variation) {
  previewNonce_ = nonce;
  lastPreviewKey_.variation = variation;
  currentSeed_ = buildStableSeed();
  needsRegen_ = true;
}

uint32_t DoodadBrushPreviewProvider::buildStableSeed() const {
  uint32_t seed = Utils::kFnvOffsetBasis;
  Utils::mixSeed(seed, brush_.getName());
  Utils::mixSeed(seed, previewNonce_);
  return seed;
}

void DoodadBrushPreviewProvider::regenerate() {
  previewNonce_ = randomUint32();
  currentSeed_ = buildStableSeed();
  needsRegen_ = true;
}

void DoodadBrushPreviewProvider::invalidate() {
  currentSeed_ = buildStableSeed();
  needsRegen_ = true;
}

void DoodadBrushPreviewProvider::buildErasePreview() {
  const ::MapEditor::Brushes::DoodadBrush::EraseOptions eraseOptions{
      .matchingBrushOnly = lastEraseLike_,
      .preserveComplexItems = lastLeaveUnique_,
  };
  const ::MapEditor::Brushes::DoodadBrush::EraseOptions anyDoodadOpts{
      .matchingBrushOnly = false,
      .preserveComplexItems = false,
  };

  std::vector<Domain::Position> positions;
  if (map_) {
    const auto plan = brush_.buildErasePlan(
        anchor_, brushSettings_, lastPreviewKey_.variation, map_, false,
        currentSeed_, eraseOptions);
    positions = plan.positions;
  } else {
    static constexpr std::array<std::pair<int, int>, 1> kSingleOffset{{{0, 0}}};
    const std::span<const std::pair<int, int>> offsets =
        (!brush_.isOneSize() && brushSettings_ &&
         !brushSettings_->getCachedOffsets().empty())
            ? brushSettings_->getCachedOffsets()
            : std::span<const std::pair<int, int>>(kSingleOffset);
    positions.reserve(offsets.size());
    for (const auto &[dx, dy] : offsets) {
      positions.emplace_back(anchor_.x + dx, anchor_.y + dy, anchor_.z);
    }
  }

  tiles_.clear();
  tiles_.reserve(positions.size());
  for (const auto &pos : positions) {
    PreviewTileData previewTile(pos.x - anchor_.x, pos.y - anchor_.y,
                                pos.z - anchor_.z);
    previewTile.is_erase_footprint = true;
    if (map_) {
      bool willEraseAny = false;
      bool hasProtectedOrUnmatched = false;
      if (const auto *tile = map_->getTile(pos)) {
        auto inspect = [&](const Domain::Item *item) {
          if (!item) return;
          if (brush_.shouldEraseDoodadItem(item, eraseOptions)) {
            willEraseAny = true;
            previewTile.addItem(item->getServerId(), item->getSubtype(), 0.0f,
                                item->getSubtype(), PreviewItemRole::Doomed);
          } else if (brush_.shouldEraseDoodadItem(item, anyDoodadOpts)) {
            hasProtectedOrUnmatched = true;
          }
        };
        inspect(tile->getGround());
        for (const auto &item : tile->getItems()) {
          inspect(item.get());
        }
      }
      if (willEraseAny) {
        previewTile.zone_color = kEraseDoomedTint;
        previewTile.is_invalid = true;
      } else if (hasProtectedOrUnmatched) {
        previewTile.zone_color = kEraseProtectedTint;
      } else {
        previewTile.zone_color = kCtrlEraseFootprintColor;
      }
    } else {
      previewTile.zone_color = kCtrlEraseFootprintColor;
    }
    tiles_.push_back(std::move(previewTile));
  }
}

void DoodadBrushPreviewProvider::buildPreview() {
  lastPreviewKey_ = makeCurrentStampKey();
  currentSeed_ = lastPreviewKey_.seed;
  lastForcePlace_ = ::MapEditor::Brushes::Modifiers::isForcePlace(modifiers_);
  lastEraseLike_ = brushSettings_ && brushSettings_->getDoodadBrushEraseLike();
  lastLeaveUnique_ =
      !brushSettings_ || brushSettings_->getEraserLeaveUniqueItems();
  lastMapRevision_ = map_ ? map_->getRevision() : 0u;

  ensureStampAndMaskCached();

  if (frameCtx_.detail_tier == Core::PreviewDetailTier::FootprintMaskLod) {
    tiles_.clear();
    bounds_ = boundsFromTileMask(cachedFootprintMask_);
    needsRegen_ = false;
    if (++contentRevision_ == 0) {
      contentRevision_ = 1;
    }
    return;
  }

  if (lastPreviewKey_.ctrlErase) {
    buildErasePreview();
  } else {
    ::MapEditor::Brushes::DoodadBrush::DoodadLayout clippedStamp;
    const ::MapEditor::Brushes::DoodadBrush::DoodadLayout *stampToEval = &cachedRawStamp_;
    if (frameCtx_.detail_tier == Core::PreviewDetailTier::ViewportSpriteLod &&
        frameCtx_.has_viewport) {
      const int32_t minX = frameCtx_.viewport_bounds.min_x - 2;
      const int32_t maxX = frameCtx_.viewport_bounds.max_x + 2;
      const int32_t minY = frameCtx_.viewport_bounds.min_y - 2;
      const int32_t maxY = frameCtx_.viewport_bounds.max_y + 2;
      clippedStamp.reserve(cachedRawStamp_.size());
      for (const auto &pt : cachedRawStamp_) {
        const int32_t wx = anchor_.x + pt.relativePosition.x;
        const int32_t wy = anchor_.y + pt.relativePosition.y;
        if (wx >= minX && wx <= maxX && wy >= minY && wy <= maxY) {
          clippedStamp.push_back(pt);
        }
      }
      stampToEval = &clippedStamp;
    }
    const auto eval = ::MapEditor::Brushes::DoodadPlacementPlanner::evaluateRawStamp(
        {.brush = brush_,
         .center = anchor_,
         .brushSettings = brushSettings_,
         .preferredVariation = lastPreviewKey_.variation,
         .map = map_,
         .forcePlace = lastForcePlace_,
         .seed = currentSeed_},
        *stampToEval);

    tiles_.clear();
    tiles_.reserve(eval.rawStamp.size());
    for (size_t i = 0; i < eval.rawStamp.size(); ++i) {
      const auto &src = eval.rawStamp[i];
      PreviewTileData previewTile(src.relativePosition);
      previewTile.composite_group_id = src.composite_group_id;
      previewTile.is_invalid = eval.tileSkips[i].has_value();
      previewTile.items.reserve(src.items.size());
      for (const auto &item : src.items) {
        previewTile.addItem(item.itemId, item.subtype, 0.0f,
                            item.explicit_subtype);
      }
      tiles_.push_back(std::move(previewTile));
    }
  }

  bounds_ = PreviewBounds();
  needsRegen_ = false;
  for (const auto &tile : tiles_) {
    bounds_.expand(tile.relativePosition);
  }
  if (++contentRevision_ == 0) {
    contentRevision_ = 1;
  }
}

std::optional<uint32_t> DoodadBrushPreviewProvider::getCurrentSeed() const {
  return currentSeed_;
}

} // namespace MapEditor::Services::Preview
