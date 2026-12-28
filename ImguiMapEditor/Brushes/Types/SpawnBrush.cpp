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

SpawnBrush::SpawnBrush(Domain::SpawnKind targetKind)
    : targetKind_(targetKind),
      name_(targetKind == Domain::SpawnKind::Npc ? "NPC Spawn" : "Spawn") {}

bool SpawnBrush::canDraw(const Domain::ChunkedMap &map,
                         const Domain::Position &pos) const {
  const bool splitSpawns = map.getFormatProfile().usesSplitSpawns();
  if (isNpcSpawn() && !splitSpawns) {
    return false;
  }
  const Domain::Tile *tile = map.getTile(pos);
  if (!tile || !tile->hasSpawn()) {
    return true;
  }
  if (!splitSpawns) {
    return false;
  }
  const Domain::Spawn *spawn = tile->getSpawn();
  return isNpcSpawn() ? !spawn->hasNpcs() : !spawn->hasMonsters();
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
  if (!tile || !canDraw(map, tile->getPosition())) {
    return false;
  }
  const int clampedRadius =
      std::clamp(radius, Config::Spawn::MIN_RADIUS, Config::Spawn::MAX_RADIUS);
  const bool splitSpawns = map.getFormatProfile().usesSplitSpawns();

  if (splitSpawns) {
    if (Domain::Spawn *existing = tile->getSpawn()) {
      if (isNpcSpawn()) {
        existing->kinds |= Domain::SpawnKind::Npc;
        existing->npc_radius = clampedRadius;
        tile->setNpcSpawnBrushId(ctx.ownerBrushId);
      } else {
        existing->kinds |= Domain::SpawnKind::Monster;
        existing->radius = clampedRadius;
        tile->setSpawnBrushId(ctx.ownerBrushId);
      }
      if (auto *chunk = tile->getParentChunk()) {
        chunk->invalidateSpawns();
      }
      tile->markDirty();
      map.markChanged();
      return true;
    }

    if (isNpcSpawn()) {
      auto spawn = std::make_unique<Domain::Spawn>(
          tile->getPosition(), 0, Domain::SpawnKind::Npc, clampedRadius);
      tile->setSpawn(std::move(spawn));
      tile->setNpcSpawnBrushId(ctx.ownerBrushId);
    } else {
      auto spawn = std::make_unique<Domain::Spawn>(
          tile->getPosition(), clampedRadius, Domain::SpawnKind::Monster, 0);
      tile->setSpawn(std::move(spawn));
      tile->setSpawnBrushId(ctx.ownerBrushId);
    }
    map.markChanged();
    return true;
  }

  constexpr int32_t kInheritNpcRadius = 0;
  auto spawn = std::make_unique<Domain::Spawn>(
      tile->getPosition(), clampedRadius,
      Domain::SpawnKind::Monster | Domain::SpawnKind::Npc, kInheritNpcRadius);
  tile->setSpawn(std::move(spawn));
  tile->setSpawnBrushId(ctx.ownerBrushId);
  map.markChanged();
  return true;
}

bool SpawnBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  if (!tile || !tile->hasSpawn()) {
    return false;
  }
  const bool splitSpawns = map.getFormatProfile().usesSplitSpawns();
  if (splitSpawns) {
    Domain::Spawn *spawn = tile->getSpawn();
    if (isNpcSpawn()) {
      if (!spawn->hasNpcs()) {
        return false;
      }
      if (spawn->hasMonsters()) {
        spawn->kinds = Domain::SpawnKind::Monster;
        spawn->npc_radius = 0;
        tile->setNpcSpawnBrushId(InvalidBrushId);
        if (auto *chunk = tile->getParentChunk()) {
          chunk->invalidateSpawns();
        }
        tile->markDirty();
        map.markChanged();
        return true;
      }
    } else {
      if (!spawn->hasMonsters()) {
        return false;
      }
      if (spawn->hasNpcs()) {
        spawn->kinds = Domain::SpawnKind::Npc;
        spawn->radius = 0;
        tile->setSpawnBrushId(InvalidBrushId);
        if (auto *chunk = tile->getParentChunk()) {
          chunk->invalidateSpawns();
        }
        tile->markDirty();
        map.markChanged();
        return true;
      }
    }
  }

  tile->removeSpawn();
  tile->setSpawnBrushId(InvalidBrushId);
  tile->setNpcSpawnBrushId(InvalidBrushId);
  map.markChanged();
  return true;
}

} // namespace MapEditor::Brushes
