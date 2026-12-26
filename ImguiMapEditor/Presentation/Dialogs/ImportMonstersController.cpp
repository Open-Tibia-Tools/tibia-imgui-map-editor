#include "Presentation/Dialogs/ImportMonstersController.h"

#include <cstdint>
#include <format>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include <spdlog/spdlog.h>

#include "Application/EditorSession.h"
#include "Application/MapTabManager.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Selection/SelectionFilter.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "IO/SpawnXmlReader.h"
#include "Presentation/NotificationHelper.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Services/ClientDataService.h"
#include "Services/CreatureImportService.h"
#include "Services/Selection/SelectionService.h"
#include "Services/TilesetService.h"
#include "Utils/PathUtf8.h"

namespace MapEditor::Presentation {

namespace {

using MergeMode = UI::ImportMonstersDialog::MergeMode;
using ImportResult = ImportMonstersController::ImportResult;

struct PositionHash {
  size_t operator()(const Domain::Position &pos) const noexcept {
    return std::hash<uint64_t>{}(pos.pack());
  }
};

using PositionSet = std::unordered_set<Domain::Position, PositionHash>;

struct ImportApplyState {
  Domain::ChunkedMap &map;
  Domain::History::HistoryManager &history;
  Services::ClientDataService *client_data = nullptr;
  MergeMode mode = MergeMode::Merge;
  bool npc_split_context = false;
  ImportResult &result;
  PositionSet affected_set;
  PositionSet imported_spawn_centers;
  PositionSet imported_creature_positions;
};

void stampCreatureOutfit(Domain::Creature &creature,
                         Services::ClientDataService *client_data) {
  if (!client_data) {
    return;
  }
  const Domain::CreatureType *ct =
      client_data->getCreatureType(creature.name, creature.is_npc);
  if (!ct) {
    ct = client_data->addMissingCreatureType(creature.name, creature.is_npc);
  }
  if (ct && creature.outfit.lookType == 0 && creature.outfit.lookItem == 0) {
    creature.setOutfit(ct->outfit);
  }
  for (const auto &alt : creature.alternatives) {
    if (!client_data->getCreatureType(alt.name, creature.is_npc)) {
      client_data->addMissingCreatureType(alt.name, creature.is_npc);
    }
  }
}

void recordAffectedPosition(const Domain::Position &pos,
                            PositionSet &affected_set,
                            ImportResult &result) {
  if (affected_set.insert(pos).second) {
    result.affected_positions.push_back(pos);
  }
}

void invalidateSpawnCenter(Domain::Tile &tile) {
  if (Domain::Chunk *chunk = tile.getParentChunk()) {
    chunk->invalidateSpawns();
  }
  tile.markDirty();
}

void clearExistingSpawnsAndCreatures(ImportApplyState &state) {
  std::vector<Domain::Position> positions_to_clear;
  state.map.forEachChunk(
      [&positions_to_clear](const Domain::Chunk *chunk, int16_t) {
        if (!chunk || (!chunk->hasSpawns() && chunk->getCreatureCount() == 0)) {
          return;
        }
        chunk->forEachTile([&positions_to_clear](const Domain::Tile *tile) {
          if (tile && (tile->hasSpawn() || tile->hasCreature())) {
            positions_to_clear.push_back(tile->getPosition());
          }
        });
      });

  state.history.reserveTiles(positions_to_clear.size());
  for (const auto &pos : positions_to_clear) {
    Domain::Tile *tile = state.map.getTile(pos);
    if (!tile) {
      continue;
    }
    const bool has_spawn = tile->hasSpawn();
    const bool has_creature = tile->hasCreature();
    if (!has_spawn && !has_creature) {
      continue;
    }
    state.history.recordTileBefore(pos, tile);
    if (has_spawn) {
      tile->removeSpawn();
      ++state.result.spawns_removed;
    }
    if (has_creature) {
      const int entries =
          1 + static_cast<int>(tile->getCreature()->alternatives.size());
      tile->removeCreature();
      state.result.creatures_removed += entries;
    }
    recordAffectedPosition(pos, state.affected_set, state.result);
  }
}

void applyParsedCreature(const IO::ParsedCreatureEntry &entry,
                         ImportApplyState &state) {
  Domain::Tile *dst_tile = state.map.getTile(entry.pos);
  if (!dst_tile) {
    ++state.result.creatures_skipped;
    return;
  }

  if (dst_tile->hasCreature()) {
    Domain::Creature *existing = dst_tile->getCreature();
    const bool can_append_alternative =
        existing && !existing->is_npc && !entry.is_npc &&
        (state.mode == MergeMode::Merge ||
         state.imported_creature_positions.contains(entry.pos));
    if (!can_append_alternative) {
      ++state.result.creatures_skipped;
      return;
    }

    const Domain::CreatureAlternative candidate{
        entry.name, entry.weight, entry.spawn_time, entry.direction};
    state.history.recordTileBefore(entry.pos, dst_tile);
    if (!IO::SpawnXmlReader::appendUniqueCreatureAlternative(*existing,
                                                             candidate)) {
      ++state.result.creatures_skipped;
      return;
    }

    stampCreatureOutfit(*existing, state.client_data);
    dst_tile->markDirty();
    ++state.result.creatures_imported;
    recordAffectedPosition(entry.pos, state.affected_set, state.result);
    return;
  }

  state.history.recordTileBefore(entry.pos, dst_tile);
  auto creature = std::make_unique<Domain::Creature>(
      entry.name, entry.spawn_time, entry.direction, entry.is_npc);
  creature->weight = entry.weight;
  creature->setPosition(entry.pos);
  stampCreatureOutfit(*creature, state.client_data);
  dst_tile->setCreature(std::move(creature));
  state.imported_creature_positions.insert(entry.pos);
  ++state.result.creatures_imported;
  recordAffectedPosition(entry.pos, state.affected_set, state.result);
}

void applyParsedSpawn(const IO::ParsedSpawnEntry &spawn_entry,
                      ImportApplyState &state) {
  Domain::Tile *existing_center = state.map.getTile(spawn_entry.center);
  const bool already_imported_center =
      state.imported_spawn_centers.contains(spawn_entry.center);

  if (state.mode == MergeMode::SkipDuplicates && existing_center &&
      existing_center->hasSpawn() && !already_imported_center) {
    ++state.result.spawns_skipped;
    state.result.creatures_skipped +=
        static_cast<int>(spawn_entry.creatures.size());
    return;
  }

  Domain::Spawn incoming = IO::SpawnXmlReader::makeSpawn(
      spawn_entry.center, spawn_entry.radius, spawn_entry.kind);
  for (const auto &creature : spawn_entry.creatures) {
    if (creature.pos == spawn_entry.center ||
        state.map.getTile(creature.pos) != nullptr) {
      (void)IO::SpawnXmlReader::expandSpawnRadiusForCreature(
          incoming, spawn_entry.center, creature.pos, creature.is_npc,
          state.npc_split_context);
    }
  }

  if (existing_center && existing_center->hasSpawn()) {
    if (already_imported_center) {
      if (IO::SpawnXmlReader::mergeSpawnData(*existing_center->getSpawn(),
                                             incoming)) {
        invalidateSpawnCenter(*existing_center);
      }
    } else {
      Domain::Spawn merged = *existing_center->getSpawn();
      if (!IO::SpawnXmlReader::mergeSpawnData(merged, incoming)) {
        ++state.result.spawns_skipped;
      } else {
        state.history.recordTileBefore(spawn_entry.center, existing_center);
        *existing_center->getSpawn() = merged;
        invalidateSpawnCenter(*existing_center);
        ++state.result.spawns_merged;
        recordAffectedPosition(spawn_entry.center, state.affected_set,
                               state.result);
      }
    }
  } else {
    state.history.recordTileBefore(spawn_entry.center, existing_center);
    Domain::Tile *dst_tile = existing_center
                                 ? existing_center
                                 : state.map.getOrCreateTile(spawn_entry.center);
    if (!dst_tile) {
      state.result.creatures_skipped +=
          static_cast<int>(spawn_entry.creatures.size());
      return;
    }
    dst_tile->setSpawn(std::make_unique<Domain::Spawn>(incoming));
    state.imported_spawn_centers.insert(spawn_entry.center);
    ++state.result.spawns_imported;
    recordAffectedPosition(spawn_entry.center, state.affected_set, state.result);
  }

  for (const auto &creature : spawn_entry.creatures) {
    applyParsedCreature(creature, state);
  }
}

[[nodiscard]] const char *historyDescriptionFor(MergeMode mode) noexcept {
  switch (mode) {
  case MergeMode::ReplaceAll:
    return "Import Spawns (Replace All)";
  case MergeMode::Merge:
    return "Import Spawns (Merge)";
  case MergeMode::SkipDuplicates:
    return "Import Spawns (Skip Duplicates)";
  }
  return "Import Spawns";
}

} // namespace

ImportMonstersController::ImportResult ImportMonstersController::importSpawns(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const UI::ImportMonstersDialog::ImportOptions &options,
    Services::ClientDataService *client_data) {
  ImportResult result;

  if (options.source_path.empty()) {
    result.error = "Source spawn XML path is empty";
    return result;
  }

  const auto parsed = IO::SpawnXmlReader::parseFile(options.source_path,
                                                    IO::SpawnKindFilter::All);
  if (!parsed.success) {
    result.error = parsed.error;
    return result;
  }

  size_t estimated_tiles = parsed.spawns.size();
  for (const auto &spawn : parsed.spawns) {
    estimated_tiles += spawn.creatures.size();
  }

  history.beginOperation(historyDescriptionFor(options.merge_mode),
                         Domain::History::ActionType::Spawn);
  history.reserveTiles(estimated_tiles);

  ImportApplyState state{
      .map = map,
      .history = history,
      .client_data = client_data,
      .mode = options.merge_mode,
      .npc_split_context = parsed.npc_split_context,
      .result = result,
  };

  if (options.merge_mode == MergeMode::ReplaceAll) {
    clearExistingSpawnsAndCreatures(state);
  }

  for (const auto &spawn_entry : parsed.spawns) {
    applyParsedSpawn(spawn_entry, state);
  }

  if (result.hasMutations()) {
    map.markChanged();
    history.endOperation(&map);
  } else {
    history.cancelOperation();
  }

  result.success = true;
  spdlog::info(
      "[ImportMonstersController] Imported '{}': +{} spawns ({} merged, {} "
      "skipped, {} removed), +{} creatures ({} skipped, {} removed)",
      Utils::fromUtf8Path(options.source_path), result.spawns_imported,
      result.spawns_merged, result.spawns_skipped, result.spawns_removed,
      result.creatures_imported, result.creatures_skipped,
      result.creatures_removed);
  return result;
}

void ImportMonstersController::pruneStaleSelection(
    Services::Selection::SelectionService &selection,
    const Domain::ChunkedMap &map,
    std::span<const Domain::Position> affected_positions,
    UI::ImportMonstersDialog::MergeMode mode) {
  if (selection.isEmpty() || affected_positions.empty()) {
    return;
  }

  const Domain::Selection::SelectionFilter spawn_only{
      .include_ground = false,
      .include_items = false,
      .include_creatures = false,
      .include_spawns = true,
  };
  const Domain::Selection::SelectionFilter creature_only{
      .include_ground = false,
      .include_items = false,
      .include_creatures = true,
      .include_spawns = false,
  };
  const Domain::Selection::SelectionFilter spawn_and_creature{
      .include_ground = false,
      .include_items = false,
      .include_creatures = true,
      .include_spawns = true,
  };

  Services::Selection::SelectionService::BatchScope batch(selection);
  for (const auto &pos : affected_positions) {
    const bool spawn_sel = selection.isSpawnSelected(pos);
    const bool creature_sel = selection.isCreatureSelected(pos);
    if (!spawn_sel && !creature_sel) {
      continue;
    }
    if (mode == MergeMode::ReplaceAll) {
      selection.deselectAt(pos, spawn_and_creature);
      continue;
    }
    const Domain::Tile *tile = map.getTile(pos);
    if (spawn_sel && (!tile || !tile->hasSpawn())) {
      selection.deselectAt(pos, spawn_only);
    }
    if (creature_sel && (!tile || !tile->hasCreature())) {
      selection.deselectAt(pos, creature_only);
    }
  }
}

std::string ImportMonstersController::formatSummaryMessage(
    const ImportResult &result, UI::ImportMonstersDialog::MergeMode mode) {
  if (!result.success) {
    return std::format("Failed to import spawns: {}", result.error);
  }
  if (!result.hasMutations()) {
    if (result.spawns_skipped > 0 || result.creatures_skipped > 0) {
      return std::format(
          "No changes applied ({} spawn(s), {} creature(s) skipped)",
          result.spawns_skipped, result.creatures_skipped);
    }
    return "No spawns or creatures found to import";
  }

  if (mode == MergeMode::ReplaceAll &&
      (result.spawns_removed > 0 || result.creatures_removed > 0)) {
    return std::format(
        "Replaced {} spawn(s) and {} creature(s) with {} spawn(s) and {} "
        "creature(s)",
        result.spawns_removed, result.creatures_removed, result.spawns_imported,
        result.creatures_imported);
  }

  std::string summary =
      std::format("Imported {} spawn(s) and {} creature(s)",
                  result.spawns_imported, result.creatures_imported);
  std::vector<std::string> details;
  if (result.spawns_merged > 0) {
    details.push_back(std::format("{} merged", result.spawns_merged));
  }
  if (result.spawns_skipped > 0) {
    details.push_back(
        std::format("{} spawn(s) skipped", result.spawns_skipped));
  }
  if (result.creatures_skipped > 0) {
    details.push_back(
        std::format("{} creature(s) skipped", result.creatures_skipped));
  }
  if (!details.empty()) {
    summary += " (";
    for (size_t i = 0; i < details.size(); ++i) {
      if (i > 0) {
        summary += ", ";
      }
      summary += details[i];
    }
    summary += ")";
  }
  return summary;
}

void ImportMonstersController::setDefinitionImportServices(
    Brushes::BrushRegistry *brush_registry,
    Services::TilesetService *tileset_service,
    std::function<void()> on_catalog_mutated) {
  brush_registry_ = brush_registry;
  tileset_service_ = tileset_service;
  on_catalog_mutated_ = std::move(on_catalog_mutated);
}

std::string ImportMonstersController::formatDefinitionSummaryMessage(
    const Services::CreatureImportResult &result) {
  if (!result.success) {
    return std::format("Failed to import creature definitions: {}",
                       result.error);
  }
  if (result.definitions_imported == 0) {
    return "No monster or NPC definitions found in XML file";
  }

  std::string msg = std::format(
      "Imported {} definition(s) ({} monster(s), {} NPC(s)) into 'Imported'",
      result.definitions_imported, result.monsters_imported,
      result.npcs_imported);
  if (result.map_creatures_updated > 0) {
    msg += std::format(" - updated {} creature(s) on open maps",
                       result.map_creatures_updated);
  }
  return msg;
}

void ImportMonstersController::processDefinitionImport(
    const Context &ctx,
    const UI::ImportMonstersDialog::ImportOptions &options) {
  if (!ctx.client_data) {
    spdlog::warn("[ImportMonstersController] Definition import aborted: no client data");
    showError("Cannot import creature definitions: no client data loaded.");
    return;
  }

  std::vector<Domain::ChunkedMap *> open_maps;
  if (ctx.tab_manager) {
    const int tab_count = ctx.tab_manager->getTabCount();
    open_maps.reserve(static_cast<size_t>(tab_count));
    for (int i = 0; i < tab_count; ++i) {
      if (auto *session = ctx.tab_manager->getSession(i);
          session && session->getMap()) {
        open_maps.push_back(session->getMap());
      }
    }
  }

  auto *brush_reg = ctx.brush_registry ? ctx.brush_registry : brush_registry_;
  auto *tileset_svc =
      ctx.tileset_service ? ctx.tileset_service : tileset_service_;
  const auto &on_mutated =
      ctx.on_catalog_mutated ? ctx.on_catalog_mutated : on_catalog_mutated_;

  const auto result = Services::CreatureImportService::importFromXml(
      options.source_path,
      {
          .client_data = ctx.client_data,
          .brush_registry = brush_reg,
          .tileset_service = tileset_svc,
          .open_maps = open_maps,
      });

  const std::string message = formatDefinitionSummaryMessage(result);
  if (!result.success) {
    showError(message);
    return;
  }

  if (result.definitions_imported > 0) {
    if (on_mutated) {
      on_mutated();
    }
    if (ctx.rendering_manager) {
      ctx.rendering_manager->invalidateCache();
    }
    showSuccess(message);
  } else {
    showInfo(message);
  }
}

void ImportMonstersController::processSpawnImport(
    const Context &ctx,
    const UI::ImportMonstersDialog::ImportOptions &options) {
  auto *session =
      ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
  if (!session || !session->getMap()) {
    spdlog::warn("[ImportMonstersController] Import aborted: no active map");
    showError("Cannot import spawns: no active map loaded.");
    return;
  }

  const auto result = importSpawns(*session->getMap(),
                                   session->getHistoryManager(), options,
                                   ctx.client_data);
  const std::string message = formatSummaryMessage(result, options.merge_mode);

  if (!result.success) {
    showError(message);
    return;
  }

  if (result.hasMutations()) {
    pruneStaleSelection(session->getSelectionService(), *session->getMap(),
                        result.affected_positions, options.merge_mode);
    session->notifyTilesMutated(result.affected_positions);
    auto *tileset_svc =
        ctx.tileset_service ? ctx.tileset_service : tileset_service_;
    const auto &on_mutated =
        ctx.on_catalog_mutated ? ctx.on_catalog_mutated : on_catalog_mutated_;
    if (ctx.client_data && tileset_svc &&
        tileset_svc->syncUnassignedCreatureBrushes(
            ctx.client_data->getCreatures()) > 0 &&
        on_mutated) {
      on_mutated();
    }
    if (ctx.rendering_manager) {
      ctx.rendering_manager->invalidateTiles(session->getID(),
                                             result.affected_positions);
    }
    showSuccess(message);
  } else {
    showInfo(message);
  }
}

void ImportMonstersController::processResult(const Context &ctx) {
  if (!ctx.dialog) {
    return;
  }

  const auto dialog_result = ctx.dialog->render();
  if (dialog_result != UI::ImportMonstersDialog::Result::Confirmed) {
    return;
  }

  const auto &options = ctx.dialog->getOptions();
  if (options.import_mode == UI::ImportMonstersDialog::ImportMode::Definitions) {
    processDefinitionImport(ctx, options);
  } else {
    processSpawnImport(ctx, options);
  }
}

} // namespace MapEditor::Presentation
