/**
 * @file SpawnPreviewProvider.cpp
 * @brief Implementation of SpawnPreviewProvider for spawn radius preview.
 */

#include "SpawnPreviewProvider.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Tile.h"
#include "Brushes/Core/IBrushSettings.h"
#include <algorithm>

namespace MapEditor::Services::Preview {

SpawnPreviewProvider::SpawnPreviewProvider(
    const ::MapEditor::Brushes::IBrushSettings *brushSettings,
    const Domain::ChunkedMap *map, bool isNpcSpawn)
    : brushSettings_(brushSettings), map_(map), isNpcSpawn_(isNpcSpawn) {
  buildSquarePreview();
}

bool SpawnPreviewProvider::isActive() const { return true; }

Domain::Position SpawnPreviewProvider::getAnchorPosition() const {
  return hasDragOverride_ ? dragCenter_ : anchor_;
}

bool SpawnPreviewProvider::isInvalidAt(const Domain::Position &pos) const {
  if (!map_) {
    return false;
  }
  const bool splitSpawns = map_->getFormatProfile().usesSplitSpawns();
  if (isNpcSpawn_ && !splitSpawns) {
    return true;
  }
  const Domain::Tile *tile = map_->getTile(pos);
  if (!tile || !tile->hasSpawn()) {
    return false;
  }
  if (!splitSpawns) {
    return true;
  }
  const Domain::Spawn *spawn = tile->getSpawn();
  return isNpcSpawn_ ? spawn->hasNpcs() : spawn->hasMonsters();
}

void SpawnPreviewProvider::prepare() {
  const int currentRadius =
      hasDragOverride_ ? dragRadius_
                       : (brushSettings_ ? brushSettings_->getDefaultSpawnRadius()
                                         : Config::Spawn::DEFAULT_RADIUS);
  const bool currentInvalid = isInvalidAt(getAnchorPosition());
  if (currentRadius != cachedRadius_ || currentInvalid != cachedInvalid_) {
    cachedRadius_ = currentRadius;
    cachedInvalid_ = currentInvalid;
    needsRegen_ = true;
  }

  if (needsRegen_) {
    buildSquarePreview();
    needsRegen_ = false;
  }
}

const std::vector<PreviewTileData> &SpawnPreviewProvider::getTiles() const {
  return tiles_;
}

PreviewBounds SpawnPreviewProvider::getBounds() const { return bounds_; }

void SpawnPreviewProvider::updateCursorPosition(
    const Domain::Position &cursor) {
  if (cursor != anchor_) {
    anchor_ = cursor;
    needsRegen_ = true;
  }
}

void SpawnPreviewProvider::regenerate() {
  buildSquarePreview();
  needsRegen_ = false;
}

void SpawnPreviewProvider::setSpawnDragOverride(const Domain::Position &center,
                                                int radius) {
  hasDragOverride_ = true;
  dragCenter_ = center;
  dragRadius_ =
      std::clamp(radius, Config::Spawn::MIN_RADIUS, Config::Spawn::MAX_RADIUS);
  needsRegen_ = true;
}

void SpawnPreviewProvider::clearSpawnDragOverride() {
  if (hasDragOverride_) {
    hasDragOverride_ = false;
    needsRegen_ = true;
  }
}

void SpawnPreviewProvider::buildSquarePreview() {
  tiles_.clear();
  bounds_ = PreviewBounds();

  int radius = Config::Spawn::DEFAULT_RADIUS;
  if (hasDragOverride_) {
    radius = dragRadius_;
  } else if (brushSettings_) {
    radius = brushSettings_->getDefaultSpawnRadius();
  }
  cachedRadius_ = radius;
  cachedInvalid_ = isInvalidAt(getAnchorPosition());

  // Only generate CENTER tile - the renderer draws the full border
  // based on spawn_radius and tints red when is_invalid is true
  PreviewTileData center(0, 0, 0);
  center.has_spawn = true;
  center.spawn_is_npc = isNpcSpawn_;
  center.spawn_radius = radius;
  center.is_invalid = cachedInvalid_;
  tiles_.push_back(center);

  // Bounds cover the full spawn area
  bounds_.expand(-radius, -radius, 0);
  bounds_.expand(radius, radius, 0);
}

} // namespace MapEditor::Services::Preview
