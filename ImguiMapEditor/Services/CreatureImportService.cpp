#include "Services/CreatureImportService.h"

#include "Brushes/BrushRegistry.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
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
  map.forEachTileMutable([&](Domain::Tile *tile) {
    Domain::Creature *creature = tile ? tile->getCreature() : nullptr;
    if (!creature) {
      return;
    }
    const Domain::CreatureType *ct =
        client_data.getCreatureType(creature->name, creature->is_npc);
    if (!ct || ct->missing || !Domain::hasAppearance(ct->outfit)) {
      return;
    }
    if (creature->outfit != ct->outfit) {
      creature->setOutfit(ct->outfit);
      tile->markDirty();
      ++updated;
    }
  });
  return updated;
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

  auto parsed = IO::OtCreatureXmlReader::read(path);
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

  if (ctx.tileset_service) {
    (void)ctx.tileset_service->resolveAllPlaceholders();
    (void)ctx.tileset_service->ensureCreatureTileset("Imported");
    result.tileset_entries_added =
        ctx.tileset_service->syncUnassignedCreatureBrushes(
            ctx.client_data->getCreatures());
  }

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
      result.npcs_imported, Utils::fromUtf8Path(path),
      result.placeholders_resolved, result.tileset_entries_added,
      result.map_creatures_updated);
  return result;
}

} // namespace MapEditor::Services
