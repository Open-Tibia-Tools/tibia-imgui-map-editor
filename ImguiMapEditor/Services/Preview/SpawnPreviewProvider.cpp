/**
 * @file SpawnPreviewProvider.cpp
 * @brief Implementation of SpawnPreviewProvider for spawn radius preview.
 */

#include "SpawnPreviewProvider.h"
#include "Core/Config.h"
#include "Services/BrushSettingsService.h"
#include <algorithm>

namespace MapEditor::Services::Preview {

SpawnPreviewProvider::SpawnPreviewProvider(const BrushSettingsService *brushSettings)
    : brushSettings_(brushSettings) {
  buildSquarePreview();
}

bool SpawnPreviewProvider::isActive() const { return true; }

Domain::Position SpawnPreviewProvider::getAnchorPosition() const {
  return hasDragOverride_ ? dragCenter_ : anchor_;
}

const std::vector<PreviewTileData> &SpawnPreviewProvider::getTiles() const {
  // Check if radius changed
  const int currentRadius =
      hasDragOverride_ ? dragRadius_
                       : (brushSettings_ ? brushSettings_->getDefaultSpawnRadius()
                                         : kDefaultSpawnRadius);
  if (currentRadius != cachedRadius_) {
    cachedRadius_ = currentRadius;
    needsRegen_ = true;
  }

  if (needsRegen_) {
    buildSquarePreview();
    needsRegen_ = false;
  }
  return tiles_;
}

PreviewBounds SpawnPreviewProvider::getBounds() const { return bounds_; }

void SpawnPreviewProvider::updateCursorPosition(
    const Domain::Position &cursor) {
  anchor_ = cursor;
}

void SpawnPreviewProvider::regenerate() {
  buildSquarePreview();
  needsRegen_ = false;
}

void SpawnPreviewProvider::setDragOverride(const Domain::Position &center,
                                           int radius) {
  hasDragOverride_ = true;
  dragCenter_ = center;
  dragRadius_ =
      std::clamp(radius, Config::Spawn::MIN_RADIUS, Config::Spawn::MAX_RADIUS);
  needsRegen_ = true;
}

void SpawnPreviewProvider::clearDragOverride() {
  if (hasDragOverride_) {
    hasDragOverride_ = false;
    needsRegen_ = true;
  }
}

void SpawnPreviewProvider::buildSquarePreview() const {
  tiles_.clear();
  bounds_ = PreviewBounds();

  int radius = kDefaultSpawnRadius;
  if (hasDragOverride_) {
    radius = dragRadius_;
  } else if (brushSettings_) {
    radius = brushSettings_->getDefaultSpawnRadius();
  }
  cachedRadius_ = radius;

  // Only generate CENTER tile - the renderer will draw the full border
  // based on the spawn_radius value
  PreviewTileData center(0, 0, 0);
  center.has_spawn = true;
  center.spawn_radius = radius; // Pass radius to renderer
  tiles_.push_back(center);

  // Bounds cover the full spawn area
  bounds_.expand(-radius, -radius, 0);
  bounds_.expand(radius, radius, 0);
}

} // namespace MapEditor::Services::Preview
