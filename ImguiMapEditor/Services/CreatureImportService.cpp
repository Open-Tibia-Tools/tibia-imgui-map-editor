#include "Services/CreatureImportService.h"

#include "Brushes/BrushRegistry.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/FormatRules.h"
#include "Domain/Outfit.h"
#include "Domain/Tile.h"
#include "IO/OtCreatureXmlReader.h"
#include "Services/ClientDataService.h"
#include "Services/TilesetService.h"
#include "Utils/PathUtf8.h"
#include <spdlog/spdlog.h>

namespace MapEditor::Services {

size_t CreatureImportService::restampMapCreatures(
    Domain::ChunkedMap &map, const ClientDataService &client_data) {
  size_t updated = 0;
  map.forEachChunkMutable([&](Domain::Chunk *chunk, int16_t) {
    if (!chunk || !chunk->hasCreatures()) {
      return;
    }
    chunk->forEachTileMutable([&](Domain::Tile *tile) {
      if (!tile || !tile->hasCreature()) {
        return;
      }
      bool tile_updated = false;
      tile->forEachCreatureMutable([&](Domain::Creature &creature) {
        const Domain::CreatureType *ct =
            client_data.getCreatureType(creature.name, creature.is_npc);
        if (!ct || ct->missing || !Domain::hasAppearance(ct->outfit)) {
          return;
        }
        if (creature.outfit != ct->outfit) {
          creature.setOutfit(ct->outfit);
          tile_updated = true;
          ++updated;
        }
      });
      if (tile_updated) {
        tile->markDirty();
      }
    });
  });
  return updated;
}

size_t CreatureImportService::syncCreatureBrushesAndTilesets(
    const ClientDataService &client_data,
    Brushes::BrushRegistry *brush_registry,
    TilesetService *tileset_service,
    bool ensure_imported_tileset) {
  if (brush_registry) {
    for (const auto &creature : client_data.getCreatures()) {
      if (creature) {
        (void)brush_registry->upsertCreatureBrush(
            creature->name, creature->outfit, creature->is_npc);
      }
    }
  }
  if (tileset_service) {
    (void)tileset_service->resolveAllPlaceholders();
    if (ensure_imported_tileset) {
      (void)tileset_service->ensureCreatureTileset("Imported");
    }
    const bool split_creatures = Domain::isProtobufServerFamily(
        Domain::inferServerFamily(client_data.getDataSource()));
    return tileset_service->syncUnassignedCreatureBrushes(
        client_data.getCreatures(), split_creatures);
  }
  return 0;
}

CreatureImportResult
CreatureImportService::importFromXml(const std::filesystem::path &path,
                                     const Context &ctx) {
  CreatureImportResult result;
  if (!ctx.client_data) {
    result.error = "Client data service is unavailable";
    return result;
  }
  if (path.empty()) {
    result.error = "Source XML path is empty";
    return result;
  }

  return applyParsedDefinitions(IO::OtCreatureXmlReader::read(path), path, ctx);
}

CreatureImportResult CreatureImportService::applyParsedDefinitions(
    IO::OtCreatureXmlResult parsed, const std::filesystem::path &source_path,
    const Context &ctx) {
  CreatureImportResult result;
  if (!ctx.client_data) {
    result.error = "Client data service is unavailable";
    return result;
  }
  result.warnings = std::move(parsed.warnings);
  if (!parsed.success) {
    result.error = parsed.error;
    return result;
  }

  for (const auto &def : parsed.creatures) {
    if (!def || def->name.empty()) {
      continue;
    }
    const Domain::CreatureType *existing =
        ctx.client_data->getCreatureType(def->name, def->is_npc);
    const bool wasMissing = existing != nullptr && existing->missing;

    const Domain::CreatureType *stored =
        ctx.client_data->upsertCreatureType(*def, /*standard=*/false);
    if (!stored) {
      continue;
    }
    ++result.definitions_imported;
    if (stored->is_npc) {
      ++result.npcs_imported;
    } else {
      ++result.monsters_imported;
    }
    if (wasMissing) {
      ++result.placeholders_resolved;
    }

    if (ctx.brush_registry) {
      (void)ctx.brush_registry->upsertCreatureBrush(
          stored->name, stored->outfit, stored->is_npc);
    }
  }

  result.tileset_entries_added = syncCreatureBrushesAndTilesets(
      *ctx.client_data, nullptr, ctx.tileset_service,
      /*ensure_imported_tileset=*/true);

  for (Domain::ChunkedMap *map : ctx.open_maps) {
    if (map) {
      result.map_creatures_updated +=
          restampMapCreatures(*map, *ctx.client_data);
    }
  }

  result.success = true;
  spdlog::info(
      "[CreatureImportService] Imported {} definition(s) ({} monster(s), {} NPC(s)) "
      "from '{}': {} placeholder(s) resolved, {} tileset entry(s) added, {} map creature(s) updated",
      result.definitions_imported, result.monsters_imported,
      result.npcs_imported, Utils::fromUtf8Path(source_path),
      result.placeholders_resolved, result.tileset_entries_added,
      result.map_creatures_updated);
  return result;
}

} // namespace MapEditor::Services
