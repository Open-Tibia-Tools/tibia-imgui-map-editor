/**
 * @file SpawnBrush.cpp
 * @brief Implementation of SpawnBrush for placing spawn points.
 */

#include "SpawnBrush.h"

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include <algorithm>
#include <memory>

namespace MapEditor::Brushes {

SpawnBrush::SpawnBrush() = default;

bool SpawnBrush::canDraw(const Domain::ChunkedMap &map,
                         const Domain::Position &pos) const {
  const Domain::Tile *tile = map.getTile(pos);
  return !(tile && tile->hasSpawn());
}

bool SpawnBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                      const DrawContext &ctx) {
  int radius = Config::Spawn::DEFAULT_RADIUS;
  if (ctx.brushSettings) {
    radius = ctx.brushSettings->getDefaultSpawnRadius();
  } else if (settingsService_) {
    radius = settingsService_->getDefaultSpawnRadius();
  }
  return drawWithRadius(map, tile, ctx, radius);
}

bool SpawnBrush::drawWithRadius(Domain::ChunkedMap &map, Domain::Tile *tile,
                                const DrawContext &ctx, int radius) {
  if (!tile || tile->hasSpawn()) {
    return false;
  }
  const int clampedRadius =
      std::clamp(radius, Config::Spawn::MIN_RADIUS, Config::Spawn::MAX_RADIUS);
  const bool splitSpawns = map.getFormatProfile().usesSplitSpawns();
  const int32_t npcRadius = splitSpawns ? clampedRadius : 0;
  auto spawn = std::make_unique<Domain::Spawn>(
      tile->getPosition(), clampedRadius,
      Domain::SpawnKind::Monster | Domain::SpawnKind::Npc, npcRadius);
  tile->setSpawn(std::move(spawn));
  tile->setSpawnBrushId(ctx.ownerBrushId);
  map.markChanged();
  return true;
}

bool SpawnBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  if (!tile || !tile->hasSpawn()) {
    return false;
  }

  tile->removeSpawn();
  tile->setSpawnBrushId(InvalidBrushId);
  map.markChanged();
  return true;
}

} // namespace MapEditor::Brushes
