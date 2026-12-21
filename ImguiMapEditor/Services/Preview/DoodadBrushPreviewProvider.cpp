#include "DoodadBrushPreviewProvider.h"

#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/DoodadPlacementPlanner.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Services/BrushSettingsService.h"
#include "Utils/HashUtils.h"
#include <random>

namespace MapEditor::Services::Preview {

namespace {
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
  if (brush_.getVariation() != lastVariation_ ||
      brush_.getThickness() != lastThickness_ ||
      useCustom != lastUseCustomThickness_ ||
      customMod != lastCustomThicknessMod_ ||
      forcePlace != lastForcePlace_) {
    return true;
  }
  if (!brushSettings_) {
    return false;
  }

  const auto offsets = brushSettings_->getBrushOffsets();
  return offsets != cachedOffsets_;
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
  return brushSettings_ && brushSettings_->getPreviewBorder()
             ? PreviewStyle::Outline
             : PreviewStyle::Ghost;
}

void DoodadBrushPreviewProvider::updateCursorPosition(const Domain::Position &cursor) {
  if (anchor_ == cursor) {
    return;
  }
  anchor_ = cursor;
  needsRegen_ = true;
}

void DoodadBrushPreviewProvider::updateModifiers(uint32_t modifiers) {
  const bool prevForce = Brushes::Modifiers::isForcePlace(modifiers_);
  const bool nextForce = Brushes::Modifiers::isForcePlace(modifiers);
  modifiers_ = modifiers;
  if (prevForce != nextForce) {
    needsRegen_ = true;
  }
}

uint32_t DoodadBrushPreviewProvider::buildStableSeed() const {
  uint32_t seed = Utils::kFnvOffsetBasis;
  Utils::mixSeed(seed, brush_.getName());
  Utils::mixSeed(seed, previewNonce_);
  Utils::mixSeed(seed, static_cast<uint32_t>(brush_.getVariation()));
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

void DoodadBrushPreviewProvider::buildPreview() const {
  currentSeed_ = buildStableSeed();
  lastVariation_ = brush_.getVariation();
  lastThickness_ = brush_.getThickness();
  lastUseCustomThickness_ =
      brushSettings_ && brushSettings_->getUseCustomThickness();
  lastCustomThicknessMod_ =
      brushSettings_ ? brushSettings_->getCustomThicknessMod() : 1.0f;
  lastForcePlace_ = Brushes::Modifiers::isForcePlace(modifiers_);

  const auto rawStamp = Brushes::DoodadPlacementPlanner::generateRawStamp(
      brush_, brushSettings_, lastVariation_, currentSeed_);
  tiles_.clear();
  tiles_.reserve(rawStamp.size());
  for (const auto &tile : rawStamp) {
    const int32_t absZ =
        static_cast<int32_t>(anchor_.z) + tile.relativePosition.z;
    const Domain::Position absPos{
        anchor_.x + tile.relativePosition.x,
        anchor_.y + tile.relativePosition.y,
        static_cast<int16_t>(absZ)};
    bool blocked = false;
    if (absZ < Config::Map::MIN_FLOOR || absZ > Config::Map::MAX_FLOOR) {
      blocked = true;
    } else if (map_ != nullptr && !lastForcePlace_ && !brush_.isOnBlocking() &&
               Brushes::tileIsBlockingForDoodad(map_->getTile(absPos))) {
      blocked = true;
    }
    auto previewTile = tile;
    previewTile.is_invalid = blocked;
    tiles_.push_back(std::move(previewTile));
  }

  bounds_ = PreviewBounds();
  needsRegen_ = false;
  cachedOffsets_ = brushSettings_ ? brushSettings_->getBrushOffsets()
                                  : std::vector<std::pair<int, int>>{{0, 0}};

  for (const auto &tile : tiles_) {
    bounds_.expand(tile.relativePosition);
  }
}

std::optional<uint32_t> DoodadBrushPreviewProvider::getCurrentSeed() const {
  return currentSeed_;
}

} // namespace MapEditor::Services::Preview
