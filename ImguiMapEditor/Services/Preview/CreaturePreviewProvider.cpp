#include "CreaturePreviewProvider.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/SpawnQueries.h"
#include "Domain/Tile.h"
#include "PreviewInternalHelpers.h"
#include "Brushes/Core/IBrushSettings.h"
#include <algorithm>
#include <spdlog/spdlog.h>

namespace MapEditor::Services::Preview {

CreaturePreviewProvider::CreaturePreviewProvider(
    const std::string &creatureName,
    const ::MapEditor::Brushes::IBrushSettings *brushSettings,
    uint8_t direction, const ::MapEditor::Brushes::CreatureBrush *brush,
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

void CreaturePreviewProvider::prepare() {
  if (needsRegen_ || checkSettingsChanged()) {
    buildPreview();
    needsRegen_ = false;
  }
}

const std::vector<PreviewTileData> &CreaturePreviewProvider::getTiles() const {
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

void CreaturePreviewProvider::updateModifiers(uint32_t modifiers) {
  const uint32_t relevant = modifiers & ::MapEditor::Brushes::Modifiers::Ctrl;
  if (relevant != modifiers_) {
    modifiers_ = relevant;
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

void CreaturePreviewProvider::buildPreview() {
  tiles_.clear();
  bounds_ = PreviewBounds{};
  lastMapRevision_ = map_ ? map_->getRevision() : 0u;
  lastSettingsRevision_ = brushSettings_ ? brushSettings_->getRevision() : 0u;
  if (++contentRevision_ == 0u) {
    contentRevision_ = 1u;
  }

  if (creatureName_.empty()) {
    return;
  }

  const uint8_t effectiveDirection =
      brush_ ? static_cast<uint8_t>(brush_->getVariation()) : direction_;
  lastDirection_ = effectiveDirection;

  if ((modifiers_ & ::MapEditor::Brushes::Modifiers::Ctrl) != 0) {
    PreviewTileData tile(0, 0, 0);
    tile.zone_color = kCtrlEraseFootprintColor;
    tile.is_erase_footprint = true;
    if (map_ && hasCursor_) {
      if (const auto *existing = map_->getTile(anchor_);
          existing && existing->hasCreature()) {
        tile.is_invalid = true;
        copyCreatureToPreview(tile, existing->getCreature(),
                              PreviewItemRole::Doomed);
      }
    }
    tiles_.push_back(std::move(tile));
    bounds_.expand(0, 0, 0);
    return;
  }

  bool canDraw = true;
  bool previewAutoSpawn = false;
  bool previewSpawnIsNpc = false;
  int previewSpawnRadius = Config::Spawn::DEFAULT_RADIUS;
  if (map_ && brush_ && hasCursor_) {
    canDraw = brush_->canDrawWithSettings(*map_, anchor_, brushSettings_);
    const Domain::Tile *existing = map_->getTile(anchor_);
    const bool splitSpawns = map_->getFormatProfile().usesSplitSpawns();
    const bool canAutoCreateHere =
        existing != nullptr &&
        (!existing->hasSpawn() ||
         (splitSpawns &&
          (brush_->isNpc() ? !existing->getSpawn()->hasNpcs()
                           : !existing->getSpawn()->hasMonsters())));
    if (canDraw && brushSettings_ && brushSettings_->getAutoCreateSpawn() &&
        canAutoCreateHere &&
        !Domain::hasCoveringSpawn(*map_, anchor_, brush_->isNpc())) {
      previewAutoSpawn = true;
      previewSpawnIsNpc = splitSpawns && brush_->isNpc();
      previewSpawnRadius =
          std::clamp(brushSettings_->getDefaultSpawnRadius(),
                     Config::Spawn::MIN_RADIUS, Config::Spawn::MAX_RADIUS);
    }
  }

  // Creature brush is always 1x1
  PreviewTileData tile(0, 0, 0);
  tile.creature_name = creatureName_;
  if (brush_) {
    tile.creature_outfit = brush_->getOutfit();
    tile.creature_is_npc = brush_->isNpc();
  }
  tile.creature_direction = effectiveDirection;
  tile.is_invalid = !canDraw;
  if (previewAutoSpawn) {
    tile.has_spawn = true;
    tile.spawn_is_npc = previewSpawnIsNpc;
    tile.spawn_radius = previewSpawnRadius;
  }
  tiles_.push_back(std::move(tile));
  bounds_.expand(0, 0, 0);
  if (previewAutoSpawn) {
    bounds_.expand(-previewSpawnRadius, -previewSpawnRadius, 0);
    bounds_.expand(previewSpawnRadius, previewSpawnRadius, 0);
  }

  spdlog::debug("[CreaturePreviewProvider] Built preview with {} tiles",
                tiles_.size());
}

bool CreaturePreviewProvider::checkSettingsChanged() const {
  const uint8_t effectiveDirection =
      brush_ ? static_cast<uint8_t>(brush_->getVariation()) : direction_;
  if (effectiveDirection != lastDirection_) {
    return true;
  }
  if (map_ && map_->getRevision() != lastMapRevision_) {
    return true;
  }
  if (brushSettings_ && brushSettings_->getRevision() != lastSettingsRevision_) {
    return true;
  }
  return false;
}

} // namespace MapEditor::Services::Preview
