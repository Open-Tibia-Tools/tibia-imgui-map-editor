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
  if (Domain::hasCoveringSpawn(map, pos, isNpc_)) {
    return true;
  }
  return settings != nullptr && settings->getAutoCreateSpawn();
}

bool CreatureBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                         const DrawContext &ctx) {
  const Services::BrushSettingsService *settings =
      ctx.brushSettings ? ctx.brushSettings : settings_;
  if (!tile || !canDrawWithSettings(map, tile->getPosition(), settings)) {
    return false;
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
      const int clamped_weight =
          std::clamp(settings->getDefaultCreatureWeight(),
                     Config::Spawn::MIN_CREATURE_WEIGHT,
                     Config::Spawn::MAX_CREATURE_WEIGHT);
      if (clamped_weight > 0) {
        creature->weight = static_cast<uint32_t>(clamped_weight);
      }
    }
  } else {
    creature->spawn_time = Config::Spawn::DEFAULT_SPAWN_TIME;
  }

  // Add to tile (routes to independent monster or npc slot)
  tile->setCreature(std::move(creature));
  tile->setCreatureBrushId(isNpc_, ctx.ownerBrushId);

  // Check matching-kind covering spawn (NEVER hijack another kind's spawn on split maps)
  const bool withinExistingSpawn = Domain::hasCoveringSpawn(map, pos, isNpc_);
  const Domain::SpawnKind placedKind =
      isNpc_ ? Domain::SpawnKind::Npc : Domain::SpawnKind::Monster;

  // Auto-create matching-kind spawn if enabled and not covered by one
  if (!withinExistingSpawn && settings && settings->getAutoCreateSpawn()) {
    const int radius =
        std::clamp(settings->getDefaultSpawnRadius(),
                   Config::Spawn::MIN_RADIUS, Config::Spawn::MAX_RADIUS);
    if (!tile->hasSpawn()) {
      const int32_t monRadius = (splitSpawns && isNpc_) ? 0 : radius;
      const int32_t npcRadius = (splitSpawns && isNpc_) ? radius : 0;
      const Domain::SpawnKind kinds =
          splitSpawns ? placedKind
                      : (Domain::SpawnKind::Monster | Domain::SpawnKind::Npc);
      auto spawn =
          std::make_unique<Domain::Spawn>(pos, monRadius, kinds, npcRadius);
      tile->setSpawn(std::move(spawn));
      if (isNpc_) {
        tile->setNpcSpawnBrushId(InvalidBrushId);
      } else {
        tile->setSpawnBrushId(InvalidBrushId);
      }
      spdlog::debug(
          "[CreatureBrush] Auto-created {} spawn at ({},{},{}) with radius {}",
          isNpc_ ? "NPC" : "Monster", pos.x, pos.y, pos.z, radius);
    } else if (splitSpawns) {
      // Tile already hosts the opposite spawn kind at this exact center:
      // add this kind cleanly onto the same center tile without clobbering it.
      Domain::Spawn *existing = tile->getSpawn();
      if (isNpc_ && !existing->hasNpcs()) {
        existing->kinds |= Domain::SpawnKind::Npc;
        existing->npc_radius = radius;
        tile->setNpcSpawnBrushId(InvalidBrushId);
        if (auto *chunk = tile->getParentChunk()) chunk->invalidateSpawns();
        tile->markDirty();
      } else if (!isNpc_ && !existing->hasMonsters()) {
        existing->kinds |= Domain::SpawnKind::Monster;
        existing->radius = radius;
        tile->setSpawnBrushId(InvalidBrushId);
        if (auto *chunk = tile->getParentChunk()) chunk->invalidateSpawns();
        tile->markDirty();
      }
    }
  }

  map.markChanged();
  return true;
}

bool CreatureBrush::undraw(Domain::ChunkedMap &map, Domain::Tile *tile) {
  if (!tile || !tile->hasCreature()) {
    return false;
  }
  if (tile->getCreatureByKind(isNpc_)) {
    (void)tile->removeCreatureByKind(isNpc_);
    tile->setCreatureBrushId(isNpc_, InvalidBrushId);
  } else {
    (void)tile->removeCreature();
  }
  map.markChanged();
  return true;
}

} // namespace MapEditor::Brushes
