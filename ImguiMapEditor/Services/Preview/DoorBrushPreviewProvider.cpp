#include "DoorBrushPreviewProvider.h"

#include "Brushes/Core/IBrush.h"
#include "Brushes/Types/DoorBrush.h"
#include "Domain/ChunkedMap.h"
#include "Services/BrushSettingsService.h"

namespace MapEditor::Services::Preview {

DoorBrushPreviewProvider::DoorBrushPreviewProvider(
    const Brushes::DoorBrush *brush, const BrushSettingsService *brushSettings,
    const Domain::ChunkedMap *map)
    : brush_(brush), brushSettings_(brushSettings), map_(map) {
  cachedLockDoors_ = brushSettings_ && brushSettings_->getLockDoors();
  buildPreview();
}

bool DoorBrushPreviewProvider::isActive() const {
  return brush_ != nullptr && map_ != nullptr;
}

void DoorBrushPreviewProvider::updateCursorPosition(
    const Domain::Position &cursor) {
  if (cursor != anchor_) {
    anchor_ = cursor;
    needsRegen_ = true;
  }
}

void DoorBrushPreviewProvider::updateModifiers(uint32_t modifiers) {
  if (modifiers != modifiers_) {
    modifiers_ = modifiers;
    needsRegen_ = true;
  }
}

const std::vector<PreviewTileData> &
DoorBrushPreviewProvider::getTiles() const {
  const bool lockDoors = brushSettings_ && brushSettings_->getLockDoors();
  if (lockDoors != cachedLockDoors_) {
    cachedLockDoors_ = lockDoors;
    needsRegen_ = true;
  }
  if (map_ && map_->getRevision() != cachedMapRevision_) {
    cachedMapRevision_ = map_->getRevision();
    needsRegen_ = true;
  }

  if (needsRegen_) {
    buildPreview();
  }
  return tiles_;
}

PreviewStyle DoorBrushPreviewProvider::getStyle() const {
  return brushSettings_ && brushSettings_->getPreviewBorder()
             ? PreviewStyle::Outline
             : PreviewStyle::Ghost;
}

void DoorBrushPreviewProvider::buildPreview() const {
  tiles_.clear();
  bounds_ = PreviewBounds();
  needsRegen_ = false;

  if (!brush_ || !map_) {
    return;
  }
  cachedMapRevision_ = map_->getRevision();

  const bool forceOpen = (modifiers_ & Brushes::Modifiers::Alt) != 0;
  const bool preferLocked = brushSettings_ && brushSettings_->getLockDoors();
  const Domain::Tile *tile = map_->getTile(anchor_);

  const uint16_t previewItemId =
      tile ? brush_->resolvePreviewItemId(*map_, *tile, forceOpen, preferLocked)
           : 0;
  if (previewItemId != 0) {
    PreviewTileData previewTile(0, 0, 0);
    previewTile.addItem(previewItemId);
    previewTile.is_invalid = false;
    bounds_.expand(previewTile.relativePosition);
    tiles_.push_back(std::move(previewTile));
    return;
  }

  const uint16_t fallbackId = brush_->getFallbackItemId();
  if (fallbackId != 0) {
    PreviewTileData previewTile(0, 0, 0);
    previewTile.addItem(fallbackId);
    previewTile.is_invalid = true;
    bounds_.expand(previewTile.relativePosition);
    tiles_.push_back(std::move(previewTile));
  }
}

} // namespace MapEditor::Services::Preview
