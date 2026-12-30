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

#include "Core/Config.h"
#include "Core/Feedback/FeedbackHelpers.h"
#include "Core/Feedback/IOperationRunner.h"
#include "Core/IEditorSessionView.h"
#include "Core/ISessionTabProvider.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/FormatRules.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Outfit.h"
#include "Domain/Position.h"
#include "Domain/Selection/SelectionFilter.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "IO/SpawnXmlReader.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Services/ClientDataService.h"
#include "Services/CreatureImportService.h"
#include "Services/Map/MixedSpawnExtractor.h"
#include "Services/Selection/SelectionService.h"
#include "Utils/PathUtf8.h"

namespace MapEditor::Presentation {

namespace {

using MergeMode = UI::ImportMonstersDialog::MergeMode;
using ImportResult = ImportMonstersController::ImportResult;

using PositionSet = std::unordered_set<Domain::Position>;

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

[[nodiscard]] IO::SpawnReadOptions
makeTargetSpawnReadOptions(const Domain::ChunkedMap &map,
                           std::function<bool()> is_cancelled = {}) {
  IO::SpawnReadOptions opts;
  opts.filter = IO::SpawnKindFilter::All;
  opts.rules = Domain::resolveFormatRules(
      map.getFormatProfile(), nullptr, map.getVersion().items_major_version,
      map.getVersion().items_minor_version);
  opts.is_cancelled = std::move(is_cancelled);
  return opts;
}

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
  if (ct && !Domain::hasAppearance(creature.outfit)) {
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

void clearExistingSpawnsAndCreatures(ImportApplyState &state,
                                     Domain::SpawnKind incoming_kind) {
  const bool clear_monsters =
      Domain::hasFlag(incoming_kind, Domain::SpawnKind::Monster);
  const bool clear_npcs =
      Domain::hasFlag(incoming_kind, Domain::SpawnKind::Npc);
  if (!clear_monsters && !clear_npcs) {
    return;
  }

  std::vector<Domain::Position> positions_to_clear;
  state.map.forEachChunk(
      [&](const Domain::Chunk *chunk, int16_t) {
        if (!chunk || (!chunk->hasSpawns() && chunk->getCreatureCount() == 0)) {
          return;
        }
        chunk->forEachTile([&](const Domain::Tile *tile) {
          if (!tile) {
            return;
          }
          const bool spawn_matches =
              tile->hasSpawn() &&
              ((clear_monsters && tile->getSpawn()->hasMonsters()) ||
               (clear_npcs && tile->getSpawn()->hasNpcs()));
          const bool creature_matches =
              (clear_monsters && tile->hasMonster()) ||
              (clear_npcs && tile->hasNpc());
          if (spawn_matches || creature_matches) {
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
    const Domain::Spawn *sp = tile->getSpawn();
    const bool spawn_matches =
        sp != nullptr && ((clear_monsters && sp->hasMonsters()) ||
                          (clear_npcs && sp->hasNpcs()));
    const bool monster_matches = clear_monsters && tile->hasMonster();
    const bool npc_matches = clear_npcs && tile->hasNpc();
    if (!spawn_matches && !monster_matches && !npc_matches) {
      continue;
    }

    state.history.recordTileBefore(pos, tile);
    if (spawn_matches) {
      if (clear_monsters && clear_npcs) {
        tile->removeSpawn();
      } else if (clear_monsters && !clear_npcs) {
        if (sp->isDualKind()) {
          Domain::Spawn npc_only = *sp;
          npc_only.kinds = Domain::SpawnKind::Npc;
          npc_only.radius = 0;
          if (npc_only.npc_radius < Config::Spawn::MIN_RADIUS) {
            npc_only.npc_radius = Config::Spawn::MIN_RADIUS;
          }
          *tile->getSpawn() = npc_only;
          invalidateSpawnCenter(*tile);
        } else if (sp->isMonsterOnly()) {
          tile->removeSpawn();
        }
      } else if (!clear_monsters && clear_npcs) {
        if (sp->isDualKind()) {
          Domain::Spawn mon_only = *sp;
          mon_only.kinds = Domain::SpawnKind::Monster;
          mon_only.npc_radius = 0;
          if (mon_only.radius < Config::Spawn::MIN_RADIUS) {
            mon_only.radius = Config::Spawn::MIN_RADIUS;
          }
          *tile->getSpawn() = mon_only;
          invalidateSpawnCenter(*tile);
        } else if (sp->isNpcOnly()) {
          tile->removeSpawn();
        }
      }
      ++state.result.spawns_removed;
    }
    if (monster_matches) {
      const int entries =
          1 + static_cast<int>(tile->getMonster()->alternatives.size());
      (void)tile->removeMonster();
      state.result.creatures_removed += entries;
    }
    if (npc_matches) {
      const int entries =
          1 + static_cast<int>(tile->getNpc()->alternatives.size());
      (void)tile->removeNpc();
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

  // Locked editor product rule: minimum spawn time = 10s globally.
  const int32_t clamped_spawn_time =
      std::max<int32_t>(entry.spawn_time, Config::Spawn::MIN_SPAWN_TIME);

  if (Domain::Creature *existing = dst_tile->getCreatureByKind(entry.is_npc)) {
    const bool can_append_alternative =
        state.mode == MergeMode::Merge ||
        state.imported_creature_positions.contains(entry.pos);
    if (!can_append_alternative) {
      ++state.result.creatures_skipped;
      return;
    }

    const Domain::CreatureAlternative candidate{
        entry.name, entry.weight, clamped_spawn_time, entry.direction};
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
      entry.name, clamped_spawn_time, entry.direction, entry.is_npc);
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

  auto &opaque = state.map.mutableOpaqueSpawnXml();
  for (const auto &raw_child : spawn_entry.opaque_children) {
    opaque.opaque_spawn_children.push_back(
        Domain::OpaqueSpawnChildXml{spawn_entry.center, raw_child});
  }
  const auto rules = Domain::resolveFormatRules(
      state.map.getFormatProfile(), nullptr,
      state.map.getVersion().items_major_version,
      state.map.getVersion().items_minor_version);
  for (const auto &group : spawn_entry.monster_groups) {
    Domain::TfsMonsterGroup stored = group;
    stored.spawn_time =
        std::max<int32_t>(stored.spawn_time, Config::Spawn::MIN_SPAWN_TIME);
    if (Domain::Tile *center_tile = state.map.getTile(spawn_entry.center);
        center_tile && center_tile->getSpawn()) {
      if (IO::SpawnXmlReader::expandSpawnRadiusForCreature(
              *center_tile->getSpawn(), spawn_entry.center, group.tile_pos,
              false, false)) {
        invalidateSpawnCenter(*center_tile);
      }
    }
    Domain::Tile *tile = state.map.getTile(group.tile_pos);
    if (tile && !tile->hasMonster() && !group.monsters.empty()) {
      state.history.recordTileBefore(group.tile_pos, tile);
      const int32_t dir = group.direction.value_or(
          static_cast<int32_t>(rules.default_spawn_direction));
      auto primary = std::make_unique<Domain::Creature>(
          group.monsters.front().name, stored.spawn_time, dir, false);
      primary->setPosition(group.tile_pos);
      stampCreatureOutfit(*primary, state.client_data);
      tile->setMonster(std::move(primary));
      stored.bound_to_tile = true;
      ++state.result.creatures_imported;
      recordAffectedPosition(group.tile_pos, state.affected_set, state.result);
    }
    opaque.tfs_monster_groups.push_back(std::move(stored));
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

  const auto parsed = IO::SpawnXmlReader::parseFile(
      options.source_path, makeTargetSpawnReadOptions(map));
  return applyParsedSpawns(map, history, parsed, options, client_data);
}

ImportMonstersController::ImportResult
ImportMonstersController::applyParsedSpawns(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const IO::ParsedSpawnFile &parsed,
    const UI::ImportMonstersDialog::ImportOptions &options,
    Services::ClientDataService *client_data) {
  ImportResult result;
  result.warnings = parsed.warnings;
  if (!parsed.success) {
    result.error = parsed.error.empty() ? "Failed to parse spawn XML file"
                                        : parsed.error;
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
    clearExistingSpawnsAndCreatures(state, parsed.incoming_kind);
  }

  auto &opaque = map.mutableOpaqueSpawnXml();
  for (const auto &raw_root : parsed.opaque_root_nodes) {
    opaque.opaque_root_nodes.push_back(raw_root);
  }

  for (const auto &spawn_entry : parsed.spawns) {
    applyParsedSpawn(spawn_entry, state);
  }

  if (map.getFormatProfile().usesSplitSpawns()) {
    std::vector<Domain::Position> mixed_centers;
    PositionSet checked_centers;
    for (const auto &spawn_entry : parsed.spawns) {
      if (!checked_centers.insert(spawn_entry.center).second) {
        continue;
      }
      const Domain::Tile *tile = map.getTile(spawn_entry.center);
      if (tile && tile->hasSpawn() &&
          Services::MixedSpawnExtractor::hasMixedOrOrphanNpcInSpawn(
              map, spawn_entry.center, *tile->getSpawn())) {
        mixed_centers.push_back(spawn_entry.center);
      }
    }
    if (!mixed_centers.empty()) {
      const auto plan = Services::MixedSpawnExtractor::planExtraction(
          map, mixed_centers);
      if (!plan.empty()) {
        for (const auto &touched : plan.touched_tiles) {
          history.recordTileBefore(touched, map.getTile(touched));
        }
        (void)Services::MixedSpawnExtractor::applyPlan(
            map, plan, result.affected_positions, state.affected_set);
      }
      if (plan.resolved_source_spawns > 0u || plan.extracted_npc_spawns > 0u) {
        Utils::appendUniqueString(
            result.warnings,
            std::format(
                "Auto-split {} mixed Monster/NPC spawn(s) for Canary "
                "split-spawn format ({} dedicated NPC spawn(s) created).",
                plan.resolved_source_spawns, plan.extracted_npc_spawns));
      }
      if (plan.unplaced_orphan_npcs > 0u) {
        Utils::appendUniqueString(
            result.warnings,
            std::format(
                "{} imported NPC(s) could not be given a free adjacent NPC "
                "spawn center; place an NPC spawn manually.",
                plan.unplaced_orphan_npcs));
      }
    }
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
    Core::UserFeedback::postAlertOrLog(
        ctx.feedback, Core::UserFeedback::Severity::Error, "ImportMonsters",
        "Import Monsters/NPCs Failed",
        "Cannot import creature definitions: no client data loaded.");
    return;
  }

  if (!ctx.operation_runner) {
    Core::UserFeedback::postAlertOrLog(
        ctx.feedback, Core::UserFeedback::Severity::Error, "ImportMonsters",
        "Import Monsters/NPCs Failed", "Operation runner is unavailable.");
    return;
  }

  Context main_ctx = ctx;
  main_ctx.dialog = nullptr;
  auto shared_parsed = std::make_shared<IO::OtCreatureXmlResult>();
  const bool started = ctx.operation_runner->startAsync(
      Core::UserFeedback::AsyncOperationSpec{
          .title = "Importing Monsters/NPCs",
          .initial_stage = "Parsing monster/NPC XML definitions...",
          .cancellable = true,
          .determinate = false,
          .cancel_overrides_completion = true,
          .freeze_scope = Core::UserFeedback::FreezeScope::Workspace,
          .owner_token = async_owner_.token(),
          .worker =
              [source_path = options.source_path, shared_parsed](
                  Core::UserFeedback::IProgressReporter &reporter)
              -> Core::UserFeedback::JobState {
            reporter.setIndeterminate(
                "Parsing monster/NPC XML definitions...");
            *shared_parsed = IO::OtCreatureXmlReader::read(source_path);
            if (reporter.isCancelled()) {
              return Core::UserFeedback::JobState::Cancelled;
            }
            return shared_parsed->success
                       ? Core::UserFeedback::JobState::Completed
                       : Core::UserFeedback::JobState::Failed;
          },
          .on_complete =
              [this, main_ctx, options,
               shared_parsed](Core::UserFeedback::JobState final_state) {
                if (final_state == Core::UserFeedback::JobState::Cancelled) {
                  Core::UserFeedback::postStatusOrLog(
                      main_ctx.feedback, Core::UserFeedback::Severity::Info,
                      "ImportMonsters", "Monster/NPC import cancelled.");
                  return;
                }
                commitDefinitionImport(main_ctx, options,
                                       std::move(*shared_parsed));
              },
      });
  if (!started) {
    Core::UserFeedback::postStatusOrLog(
        ctx.feedback, Core::UserFeedback::Severity::Warning, "ImportMonsters",
        "Cannot import monsters/NPCs while another operation is in progress.");
  }
}

void ImportMonstersController::commitDefinitionImport(
    const Context &ctx,
    const UI::ImportMonstersDialog::ImportOptions &options,
    IO::OtCreatureXmlResult parsed) {
  if (!ctx.client_data) {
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

  const auto result = Services::CreatureImportService::applyParsedDefinitions(
      std::move(parsed), options.source_path,
      {
          .client_data = ctx.client_data,
          .brush_registry = brush_reg,
          .tileset_service = tileset_svc,
          .open_maps = open_maps,
      });

  const std::string message = formatDefinitionSummaryMessage(result);
  if (!result.success) {
    Core::UserFeedback::postAlertOrLog(
        ctx.feedback, Core::UserFeedback::Severity::Error, "ImportMonsters",
        "Import Monsters/NPCs Failed", message);
    return;
  }

  if (result.definitions_imported > 0 || result.tileset_entries_added > 0 ||
      result.placeholders_resolved > 0 || result.map_creatures_updated > 0) {
    if (on_mutated) {
      on_mutated();
    }
    if (ctx.rendering_manager &&
        (result.definitions_imported > 0 || result.map_creatures_updated > 0)) {
      ctx.rendering_manager->invalidateCache();
    }
  }
  if (ctx.feedback && !result.warnings.empty()) {
    ctx.feedback->postWarnings({
        .title = "Import Monsters/NPCs Warnings",
        .summary = std::format(
            "Imported '{}' with {} warning(s).",
            Utils::fromUtf8Path(options.source_path.filename()),
            result.warnings.size()),
        .warnings = result.warnings,
        .source = "ImportMonsters",
        .respect_suppress_preference = true,
    });
  }
  Core::UserFeedback::postStatusOrLog(
      ctx.feedback,
      result.definitions_imported > 0 ? Core::UserFeedback::Severity::Success
                                      : Core::UserFeedback::Severity::Info,
      "ImportMonsters", message);
}

void ImportMonstersController::processSpawnImport(
    const Context &ctx,
    const UI::ImportMonstersDialog::ImportOptions &options) {
  auto *session =
      ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
  if (!session || !session->getMap()) {
    Core::UserFeedback::postAlertOrLog(
        ctx.feedback, Core::UserFeedback::Severity::Error, "ImportMonsters",
        "Import Spawns Failed", "Cannot import spawns: no active map loaded.");
    return;
  }

  const uint64_t target_session_id = session->getID();
  if (!ctx.operation_runner) {
    Core::UserFeedback::postAlertOrLog(
        ctx.feedback, Core::UserFeedback::Severity::Error, "ImportMonsters",
        "Import Spawns Failed", "Operation runner is unavailable.");
    return;
  }

  Context main_ctx = ctx;
  main_ctx.dialog = nullptr;
  const IO::SpawnReadOptions base_opts =
      makeTargetSpawnReadOptions(*session->getMap());
  auto shared_parsed = std::make_shared<IO::ParsedSpawnFile>();
  const bool started = ctx.operation_runner->startAsync(
      Core::UserFeedback::AsyncOperationSpec{
          .title = "Importing Spawns",
          .initial_stage = "Parsing spawn XML file...",
          .cancellable = true,
          .determinate = false,
          .cancel_overrides_completion = true,
          .lock_session_id = target_session_id,
          .owner_token = async_owner_.token(),
          .worker =
              [source_path = options.source_path, base_opts, shared_parsed](
                  Core::UserFeedback::IProgressReporter &reporter)
              -> Core::UserFeedback::JobState {
            reporter.setIndeterminate("Parsing spawn XML file...");
            IO::SpawnReadOptions opts = base_opts;
            opts.is_cancelled =
                Core::UserFeedback::makeCancelPredicate(reporter);
            *shared_parsed = IO::SpawnXmlReader::parseFile(source_path, opts);
            if (reporter.isCancelled()) {
              return Core::UserFeedback::JobState::Cancelled;
            }
            return shared_parsed->success
                       ? Core::UserFeedback::JobState::Completed
                       : Core::UserFeedback::JobState::Failed;
          },
          .on_complete =
              [this, main_ctx, target_session_id, options,
               shared_parsed](Core::UserFeedback::JobState final_state) {
                if (final_state == Core::UserFeedback::JobState::Cancelled) {
                  Core::UserFeedback::postStatusOrLog(
                      main_ctx.feedback, Core::UserFeedback::Severity::Info,
                      "ImportMonsters", "Spawn import cancelled.");
                  return;
                }
                commitSpawnImport(main_ctx, target_session_id, options,
                                  *shared_parsed);
              },
      });
  if (!started) {
    Core::UserFeedback::postStatusOrLog(
        ctx.feedback, Core::UserFeedback::Severity::Warning, "ImportMonsters",
        "Cannot import spawns while another operation is in progress.");
  }
}

void ImportMonstersController::commitSpawnImport(
    const Context &ctx, uint64_t session_id,
    const UI::ImportMonstersDialog::ImportOptions &options,
    const IO::ParsedSpawnFile &parsed) {
  auto *session =
      ctx.tab_manager ? ctx.tab_manager->findSessionById(session_id) : nullptr;
  if (!session || !session->getMap()) {
    return;
  }

  const auto result = applyParsedSpawns(*session->getMap(),
                                        session->getHistoryManager(), parsed,
                                        options, ctx.client_data);
  const std::string message = formatSummaryMessage(result, options.merge_mode);

  if (!result.success) {
    Core::UserFeedback::postAlertOrLog(
        ctx.feedback, Core::UserFeedback::Severity::Error, "ImportMonsters",
        "Import Spawns Failed", message);
    return;
  }

  if (result.hasMutations()) {
    pruneStaleSelection(session->getSelectionService(), *session->getMap(),
                        result.affected_positions, options.merge_mode);
    session->notifyTilesMutated(result.affected_positions);
    auto *brush_reg = ctx.brush_registry ? ctx.brush_registry : brush_registry_;
    auto *tileset_svc =
        ctx.tileset_service ? ctx.tileset_service : tileset_service_;
    const auto &on_mutated =
        ctx.on_catalog_mutated ? ctx.on_catalog_mutated : on_catalog_mutated_;
    if (ctx.client_data &&
        Services::CreatureImportService::syncCreatureBrushesAndTilesets(
            *ctx.client_data, brush_reg, tileset_svc,
            /*ensure_imported_tileset=*/false) > 0 &&
        on_mutated) {
      on_mutated();
    }
  }
  if (ctx.feedback && !result.warnings.empty()) {
    ctx.feedback->postWarnings({
        .title = "Import Spawns Warnings",
        .summary = std::format(
            "Imported '{}' with {} warning(s).",
            Utils::fromUtf8Path(options.source_path.filename()),
            result.warnings.size()),
        .warnings = result.warnings,
        .source = "ImportMonsters",
        .respect_suppress_preference = true,
        .scope_session_id = session->getID(),
    });
  }
  Core::UserFeedback::postStatusOrLog(
      ctx.feedback,
      result.hasMutations() ? Core::UserFeedback::Severity::Success
                            : Core::UserFeedback::Severity::Info,
      "ImportMonsters", message);
}

void ImportMonstersController::processResult(const Context &ctx) {
  if (!ctx.dialog) {
    return;
  }

  const auto dialog_result = ctx.dialog->render();
  if (dialog_result != UI::ImportMonstersDialog::Result::Confirmed) {
    return;
  }

  startImport(ctx, ctx.dialog->getOptions());
}

void ImportMonstersController::startImport(
    const Context &ctx,
    const UI::ImportMonstersDialog::ImportOptions &options) {
  if (options.import_mode == UI::ImportMonstersDialog::ImportMode::Definitions) {
    processDefinitionImport(ctx, options);
  } else {
    processSpawnImport(ctx, options);
  }
}

} // namespace MapEditor::Presentation
