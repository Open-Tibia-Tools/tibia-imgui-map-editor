#include "DoodadBrushPreviewProvider.h"

#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/DoodadPlacementPlanner.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include "Utils/HashUtils.h"
#include <random>

namespace MapEditor::Services::Preview {

namespace {

constexpr uint32_t kEraseFootprintTint = 0x50FF4444u;
constexpr uint32_t kEraseDoomedTint = 0x90FF3333u;
constexpr uint32_t kEraseProtectedTint = 0x35888888u;

uint32_t randomUint32() {
  std::random_device rd;
  return rd();
}

} // namespace

DoodadBrushPreviewProvider::DoodadBrushPreviewProvider(
    const Brushes::DoodadBrush &brush, const BrushSettingsService *brushSettings,
    const Domain::ChunkedMap *map)
    : brush_(brush), brushSettings_(brushSettings), map_(map),
      previewNonce_(1337u) {
  buildPreview();
}

bool DoodadBrushPreviewProvider::isActive() const { return true; }

Domain::Position DoodadBrushPreviewProvider::getAnchorPosition() const {
  return anchor_;
}

bool DoodadBrushPreviewProvider::checkSettingsChanged() const {
  const bool useCustom =
      brushSettings_ && brushSettings_->getUseCustomThickness();
  const float customMod =
      brushSettings_ ? brushSettings_->getCustomThicknessMod() : 1.0f;
  const bool forcePlace = Brushes::Modifiers::isForcePlace(modifiers_);
  const bool ctrlErase = (modifiers_ & Brushes::Modifiers::Ctrl) != 0;
  const bool eraseLike =
      brushSettings_ && brushSettings_->getDoodadBrushEraseLike();
  const bool leaveUnique =
      !brushSettings_ || brushSettings_->getEraserLeaveUniqueItems();
  const uint32_t mapRev = map_ ? map_->getRevision() : 0u;
  if (brush_.getVariation() != lastVariation_ ||
      brush_.getThickness() != lastThickness_ ||
      brush_.getThicknessNumerator() != lastThicknessNum_ ||
      brush_.getThicknessDenominator() != lastThicknessDen_ ||
      useCustom != lastUseCustomThickness_ ||
      customMod != lastCustomThicknessMod_ ||
      forcePlace != lastForcePlace_ ||
      ctrlErase != lastCtrlErase_ ||
      eraseLike != lastEraseLike_ ||
      leaveUnique != lastLeaveUnique_ ||
      mapRev != lastMapRevision_) {
    return true;
  }
  if (!brushSettings_) {
    return false;
  }

  return brushSettings_->getBrushOffsets() != cachedOffsets_;
}

const std::vector<PreviewTileData> &DoodadBrushPreviewProvider::getTiles() const {
  if (checkSettingsChanged()) {
    needsRegen_ = true;
  }

  if (needsRegen_) {
    buildPreview();
  }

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
  needsRegen_ = true;
}

void DoodadBrushPreviewProvider::updateModifiers(uint32_t modifiers) {
  const bool prevForce = Brushes::Modifiers::isForcePlace(modifiers_);
  const bool nextForce = Brushes::Modifiers::isForcePlace(modifiers);
  const bool prevCtrl = (modifiers_ & Brushes::Modifiers::Ctrl) != 0;
  const bool nextCtrl = (modifiers & Brushes::Modifiers::Ctrl) != 0;
  modifiers_ = modifiers;
  if (prevForce != nextForce || prevCtrl != nextCtrl) {
    needsRegen_ = true;
  }
}

void DoodadBrushPreviewProvider::setSeedState(uint32_t nonce,
                                              size_t variation) {
  previewNonce_ = nonce;
  lastVariation_ = variation;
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

void DoodadBrushPreviewProvider::buildErasePreview() const {
  const Brushes::DoodadBrush::EraseOptions eraseOptions{
      .matchingBrushOnly = lastEraseLike_,
      .preserveComplexItems = lastLeaveUnique_,
  };
  const Brushes::DoodadBrush::EraseOptions anyDoodadOpts{
      .matchingBrushOnly = false,
      .preserveComplexItems = false,
  };

  std::vector<Domain::Position> positions;
  if (map_) {
    const auto plan = brush_.buildErasePlan(
        anchor_, brushSettings_, lastVariation_, map_, false, currentSeed_,
        eraseOptions);
    positions = plan.positions;
  } else {
    auto offsets =
        (!brush_.isOneSize() && brushSettings_)
            ? brushSettings_->getBrushOffsets()
            : std::vector<std::pair<int, int>>{{0, 0}};
    if (offsets.empty()) {
      offsets.emplace_back(0, 0);
    }
    for (const auto &[dx, dy] : offsets) {
      positions.emplace_back(anchor_.x + dx, anchor_.y + dy, anchor_.z);
    }
  }

  tiles_.clear();
  tiles_.reserve(positions.size());
  for (const auto &pos : positions) {
    PreviewTileData previewTile(pos.x - anchor_.x, pos.y - anchor_.y,
                                pos.z - anchor_.z);
    if (map_) {
      bool willEraseAny = false;
      bool hasProtectedOrUnmatched = false;
      if (const auto *tile = map_->getTile(pos)) {
        auto inspect = [&](const Domain::Item *item) {
          if (!item) return;
          if (brush_.shouldEraseDoodadItem(item, eraseOptions)) {
            willEraseAny = true;
            previewTile.addItem(item->getServerId(), item->getSubtype(), 0.0f,
                                item->getSubtype());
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
        previewTile.zone_color = kEraseFootprintTint;
      }
    } else {
      previewTile.zone_color = kEraseFootprintTint;
    }
    tiles_.push_back(std::move(previewTile));
  }
}

void DoodadBrushPreviewProvider::buildPreview() const {
  currentSeed_ = buildStableSeed();
  lastVariation_ = brush_.getVariation();
  lastThickness_ = brush_.getThickness();
  lastThicknessNum_ = brush_.getThicknessNumerator();
  lastThicknessDen_ = brush_.getThicknessDenominator();
  lastUseCustomThickness_ =
      brushSettings_ && brushSettings_->getUseCustomThickness();
  lastCustomThicknessMod_ =
      brushSettings_ ? brushSettings_->getCustomThicknessMod() : 1.0f;
  lastForcePlace_ = Brushes::Modifiers::isForcePlace(modifiers_);
  lastCtrlErase_ = (modifiers_ & Brushes::Modifiers::Ctrl) != 0;
  lastEraseLike_ = brushSettings_ && brushSettings_->getDoodadBrushEraseLike();
  lastLeaveUnique_ =
      !brushSettings_ || brushSettings_->getEraserLeaveUniqueItems();
  lastMapRevision_ = map_ ? map_->getRevision() : 0u;

  if (lastCtrlErase_) {
    buildErasePreview();
  } else {
    const auto rawStamp = Brushes::DoodadPlacementPlanner::generateRawStamp(
        brush_, brushSettings_, lastVariation_, currentSeed_);
    const auto eval = Brushes::DoodadPlacementPlanner::evaluateRawStamp(
        {.brush = brush_,
         .center = anchor_,
         .brushSettings = brushSettings_,
         .preferredVariation = lastVariation_,
         .map = map_,
         .forcePlace = lastForcePlace_,
         .seed = currentSeed_},
        rawStamp);

    tiles_.clear();
    tiles_.reserve(eval.rawStamp.size());
    for (size_t i = 0; i < eval.rawStamp.size(); ++i) {
      auto previewTile = eval.rawStamp[i];
      previewTile.is_invalid = eval.tileSkips[i].has_value();
      tiles_.push_back(std::move(previewTile));
    }
  }

  bounds_ = PreviewBounds();
  needsRegen_ = false;
  cachedOffsets_ = brushSettings_ ? brushSettings_->getBrushOffsets()
                                  : std::vector<std::pair<int, int>>{{0, 0}};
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
