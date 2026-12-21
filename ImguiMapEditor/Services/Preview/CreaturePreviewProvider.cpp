#include "CreaturePreviewProvider.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Core/Config.h"
#include "Domain/SpawnQueries.h"
#include "Services/BrushSettingsService.h"
#include <algorithm>
#include <spdlog/spdlog.h>

namespace MapEditor::Services::Preview {

CreaturePreviewProvider::CreaturePreviewProvider(
    const std::string &creatureName, const BrushSettingsService *brushSettings,
    uint8_t direction, const Brushes::CreatureBrush *brush,
    const Domain::ChunkedMap *map)
    : creatureName_(creatureName), brushSettings_(brushSettings),
      brush_(brush), map_(map), direction_(direction),
      lastDirection_(brush ? static_cast<uint8_t>(brush->getVariation())
                           : direction) {
  buildPreview();
  spdlog::debug("[CreaturePreviewProvider] Created for creature: {}",
                creatureName);
}

bool CreaturePreviewProvider::isActive() const {
  return !creatureName_.empty();
}

Domain::Position CreaturePreviewProvider::getAnchorPosition() const {
  return anchor_;
}

const std::vector<PreviewTileData> &CreaturePreviewProvider::getTiles() const {
  // Check for changes in brush settings before returning
  if (needsRegen_ || checkSettingsChanged()) {
    buildPreview();
    needsRegen_ = false;
  }
  return tiles_;
}

PreviewBounds CreaturePreviewProvider::getBounds() const { return bounds_; }

void CreaturePreviewProvider::updateCursorPosition(
    const Domain::Position &cursor) {
  if (!hasCursor_ || cursor != anchor_) {
    anchor_ = cursor;
    hasCursor_ = true;
    needsRegen_ = true;
  }
}

void CreaturePreviewProvider::regenerate() {
  buildPreview();
  needsRegen_ = false;
}

void CreaturePreviewProvider::invalidate() {
  needsRegen_ = true;
}

void CreaturePreviewProvider::buildPreview() const {
  tiles_.clear();
  bounds_ = PreviewBounds{};

  if (creatureName_.empty()) {
    return;
  }

  const uint8_t effectiveDirection =
      brush_ ? static_cast<uint8_t>(brush_->getVariation()) : direction_;
  lastDirection_ = effectiveDirection;

  // Creature brush is always 1x1
  std::vector<std::pair<int, int>> offsets = {{0, 0}};

  // Cache offsets for change detection
  cachedOffsets_ = offsets;

  bool canDraw = true;
  bool previewAutoSpawn = false;
  int previewSpawnRadius = Config::Spawn::DEFAULT_RADIUS;
  if (map_ && brush_ && hasCursor_) {
    canDraw = brush_->canDrawWithSettings(*map_, anchor_, brushSettings_);
    if (canDraw && brushSettings_ && brushSettings_->getAutoCreateSpawn() &&
        !Domain::hasCoveringSpawn(*map_, anchor_, Config::Spawn::MAX_RADIUS,
                                  brush_->isNpc())) {
      previewAutoSpawn = true;
      previewSpawnRadius =
          std::clamp(brushSettings_->getDefaultSpawnRadius(),
                     Config::Spawn::MIN_RADIUS, Config::Spawn::MAX_RADIUS);
    }
  }

  // Build preview tiles
  for (const auto &[dx, dy] : offsets) {
    PreviewTileData tile(dx, dy, 0);
    tile.creature_name = creatureName_;
    if (brush_) {
      tile.creature_outfit = brush_->getOutfit();
    }
    tile.creature_direction = effectiveDirection;
    tile.is_invalid = !canDraw;
    if (previewAutoSpawn) {
      tile.has_spawn = true;
      tile.spawn_radius = previewSpawnRadius;
    }
    tiles_.push_back(std::move(tile));
    bounds_.expand(dx, dy, 0);
    if (previewAutoSpawn) {
      bounds_.expand(-previewSpawnRadius, -previewSpawnRadius, 0);
      bounds_.expand(previewSpawnRadius, previewSpawnRadius, 0);
    }
  }

  spdlog::debug("[CreaturePreviewProvider] Built preview with {} tiles",
                tiles_.size());
}

bool CreaturePreviewProvider::checkSettingsChanged() const {
  const uint8_t effectiveDirection =
      brush_ ? static_cast<uint8_t>(brush_->getVariation()) : direction_;
  return effectiveDirection != lastDirection_;
}

} // namespace MapEditor::Services::Preview
