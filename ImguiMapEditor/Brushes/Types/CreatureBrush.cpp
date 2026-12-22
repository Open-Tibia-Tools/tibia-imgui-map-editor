#include "CreatureBrush.h"
#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Spawn.h"
#include "Domain/SpawnQueries.h"
#include "Domain/Tile.h"
#include "Services/BrushSettingsService.h"
#include <algorithm>
#include <cstdlib>
#include <memory>
#include <spdlog/spdlog.h>

namespace MapEditor::Brushes {

CreatureBrush::CreatureBrush(const std::string &name,
                             const Domain::Outfit &outfit, bool isNpc)
    : name_(name), outfit_(outfit), isNpc_(isNpc) {}

bool CreatureBrush::canDraw(const Domain::ChunkedMap &map,
                            const Domain::Position &pos) const {
  return canDrawWithSettings(map, pos, settings_);
}

bool CreatureBrush::canDrawWithSettings(
    const Domain::ChunkedMap &map, const Domain::Position &pos,
    const Services::BrushSettingsService *settings) const {
  const Domain::Tile *tile = map.getTile(pos);
  if (!tile || !tile->hasGround() || tile->isBlocking()) {
    return false;
  }
  if (!isNpc_ && tile->hasFlag(Domain::TileFlag::ProtectionZone)) {
    return false;
  }
  if (Domain::hasCoveringSpawn(map, pos, Config::Spawn::MAX_RADIUS, isNpc_)) {
    return true;
  }
  return settings != nullptr && settings->getAutoCreateSpawn();
}

void CreatureBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                         const DrawContext &ctx) {
  const Services::BrushSettingsService *settings =
      ctx.brushSettings ? ctx.brushSettings : settings_;
  if (!tile || !canDrawWithSettings(map, tile->getPosition(), settings)) {
    return;
  }

  const Domain::Position pos = tile->getPosition();
  const bool splitSpawns = map.getFormatProfile().usesSplitSpawns();

  // Create new creature instance
  auto creature = std::make_unique<Domain::Creature>();
  creature->setName(name_);
  creature->setOutfit(outfit_);
  creature->setPosition(pos);
  creature->direction = direction_;
  creature->is_npc = isNpc_;
  if (settings) {
    creature->spawn_time =
        std::clamp(settings->getDefaultSpawnTime(),
                   Config::Spawn::MIN_SPAWN_TIME,
                   Config::Spawn::MAX_SPAWN_TIME);
    if (splitSpawns && !isNpc_) {
      creature->weight = static_cast<uint32_t>(
          std::clamp(settings->getDefaultCreatureWeight(),
                     Config::Spawn::MIN_CREATURE_WEIGHT,
                     Config::Spawn::MAX_CREATURE_WEIGHT));
    }
  } else {
    creature->spawn_time = Config::Spawn::DEFAULT_SPAWN_TIME;
  }

  // Add to tile (Tile takes ownership)
  tile->setCreature(std::move(creature));
  tile->setCreatureBrushId(ctx.ownerBrushId);

  bool withinExistingSpawn = false;
  const Domain::SpawnKind placedKind =
      isNpc_ ? Domain::SpawnKind::Npc : Domain::SpawnKind::Monster;
  Domain::forEachCoveringSpawnMutable(
      map, pos, Config::Spawn::MAX_RADIUS, isNpc_,
      [&](Domain::Tile *spawnTile, Domain::Spawn *spawn) {
        withinExistingSpawn = true;
        spawn->kinds |= placedKind;
        if (isNpc_ && splitSpawns && spawn->npc_radius > 0) {
          const int32_t dist = std::max(std::abs(pos.x - spawnTile->getX()),
                                        std::abs(pos.y - spawnTile->getY()));
          const int32_t minNpcRadius = std::max(1, dist);
          spawn->npc_radius = std::clamp(
              std::max(spawn->npc_radius, minNpcRadius),
              Config::Spawn::MIN_RADIUS, Config::Spawn::MAX_RADIUS);
        }
      });

  // Auto-create spawn if enabled and not covered by any existing spawn
  if (!withinExistingSpawn && settings && settings->getAutoCreateSpawn() &&
      !tile->hasSpawn()) {
    const int radius =
        std::clamp(settings->getDefaultSpawnRadius(),
                   Config::Spawn::MIN_RADIUS, Config::Spawn::MAX_RADIUS);
    const int32_t npcRadius = (splitSpawns && isNpc_) ? radius : 0;
    const Domain::SpawnKind kinds =
        splitSpawns ? placedKind
                    : (Domain::SpawnKind::Monster | Domain::SpawnKind::Npc);
    auto spawn = std::make_unique<Domain::Spawn>(pos, radius, kinds, npcRadius);
    tile->setSpawn(std::move(spawn));
    tile->setSpawnBrushId(InvalidBrushId);
    spdlog::debug(
        "[CreatureBrush] Auto-created spawn at ({},{},{}) with radius {}",
        pos.x, pos.y, pos.z, radius);
  }

  map.markChanged();
}

void CreatureBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  if (!tile || !tile->hasCreature()) {
    return;
  }
  // Remove creature from tile
  tile->removeCreature();
  tile->setCreatureBrushId(InvalidBrushId);
  map.markChanged();
}

} // namespace MapEditor::Brushes
