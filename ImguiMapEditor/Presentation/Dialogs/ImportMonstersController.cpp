#include "Presentation/Dialogs/ImportMonstersController.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include <pugixml.hpp>
#include <spdlog/spdlog.h>

#include "Application/EditorSession.h"
#include "Application/MapTabManager.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "IO/BrushXmlCommon.h"
#include "IO/SpawnXmlReader.h"
#include "IO/XmlUtils.h"
#include "Presentation/NotificationHelper.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Services/ClientDataService.h"
#include "Utils/AsciiStringUtils.h"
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

struct PreScanInfo {
  PositionSet skipped_spawn_centers;
  PositionSet active_creature_positions;
  PositionSet conflicting_creature_positions;
};

[[nodiscard]] bool fitsInt32(int64_t value) noexcept {
  return value >= std::numeric_limits<int32_t>::min() &&
         value <= std::numeric_limits<int32_t>::max();
}

[[nodiscard]] std::optional<int64_t>
parseXmlInt64(const pugi::xml_attribute &attr) noexcept {
  if (!attr) {
    return std::nullopt;
  }
  return IO::parseInteger<int64_t>(attr.value());
}

[[nodiscard]] std::optional<Domain::Position>
parseSpawnCenter(const pugi::xml_node &spawn_node) noexcept {
  const auto cx = parseXmlInt64(spawn_node.attribute("centerx"));
  const auto cy = parseXmlInt64(spawn_node.attribute("centery"));
  const auto cz = parseXmlInt64(spawn_node.attribute("centerz"));
  const auto radius = parseXmlInt64(spawn_node.attribute("radius"));
  if (!cx || !cy || !cz || !radius || *radius < 1 || !fitsInt32(*cx) ||
      !fitsInt32(*cy) || *cx <= 0 || *cy <= 0 || *cz < 0 || *cz > 15) {
    return std::nullopt;
  }
  return Domain::Position{static_cast<int32_t>(*cx), static_cast<int32_t>(*cy),
                          static_cast<int16_t>(*cz)};
}

[[nodiscard]] std::optional<Domain::Position>
parseCreaturePos(const pugi::xml_node &creature_node,
                 const Domain::Position &center_pos) noexcept {
  const std::string_view tag = creature_node.name();
  if (!Utils::equalsIgnoreCaseAscii(tag, "monster") &&
      !Utils::equalsIgnoreCaseAscii(tag, "npc")) {
    return std::nullopt;
  }
  const std::string_view name = creature_node.attribute("name").value();
  if (name.empty()) {
    return std::nullopt;
  }
  const auto ox = parseXmlInt64(creature_node.attribute("x"));
  const auto oy = parseXmlInt64(creature_node.attribute("y"));
  if (!ox || !oy) {
    return std::nullopt;
  }
  int64_t cz = center_pos.z;
  if (const auto z_attr = creature_node.attribute("z")) {
    const auto parsed_z = parseXmlInt64(z_attr);
    if (!parsed_z) {
      return std::nullopt;
    }
    cz = *parsed_z;
  }
  const int64_t cx = static_cast<int64_t>(center_pos.x) + *ox;
  const int64_t cy = static_cast<int64_t>(center_pos.y) + *oy;
  if (!fitsInt32(cx) || !fitsInt32(cy) || cx <= 0 || cy <= 0 || cz < 0 ||
      cz > 15) {
    return std::nullopt;
  }
  return Domain::Position{static_cast<int32_t>(cx), static_cast<int32_t>(cy),
                          static_cast<int16_t>(cz)};
}

/**
 * Seeds `staging_map` with empty shell tiles at creature positions that exist
 * in `target_map` so IO::SpawnXmlReader preserves exact tile-existence checks
 * without cloning the target map, and captures conflict sets for SkipDuplicates.
 */
PreScanInfo seedStagingMapFromXml(const std::filesystem::path &path,
                                  const Domain::ChunkedMap &target_map,
                                  MergeMode mode,
                                  Domain::ChunkedMap &staging_map) {
  PreScanInfo info;
  pugi::xml_document doc;
  std::string ignored_error;
  const pugi::xml_node root = IO::XmlUtils::loadXmlDocument(
      path, {"spawns", "monsters", "npcs"}, doc, ignored_error);
  if (!root) {
    return info;
  }

  const std::string_view root_name = root.name();
  const char *spawn_tag =
      (root_name == "monsters")
          ? "monster"
          : ((root_name == "npcs") ? "npc" : "spawn");

  for (const pugi::xml_node spawn_node : root.children(spawn_tag)) {
    const auto center_pos = parseSpawnCenter(spawn_node);
    if (!center_pos) {
      continue;
    }

    const Domain::Tile *existing_center = target_map.getTile(*center_pos);
    const bool spawn_conflicts =
        (mode == MergeMode::SkipDuplicates) && existing_center != nullptr &&
        existing_center->hasSpawn();
    if (spawn_conflicts) {
      info.skipped_spawn_centers.insert(*center_pos);
    }

    for (const pugi::xml_node creature_node : spawn_node.children()) {
      const auto creature_pos = parseCreaturePos(creature_node, *center_pos);
      if (!creature_pos) {
        continue;
      }
      if (target_map.getTile(*creature_pos) != nullptr) {
        staging_map.getOrCreateTile(*creature_pos);
      }
      if (spawn_conflicts) {
        info.conflicting_creature_positions.insert(*creature_pos);
      } else {
        info.active_creature_positions.insert(*creature_pos);
      }
    }
  }
  return info;
}

[[nodiscard]] bool mergeSpawnData(Domain::Spawn &existing,
                                  const Domain::Spawn &incoming) noexcept {
  const Domain::SpawnKind prev_kinds = existing.kinds;
  const int32_t prev_radius = existing.radius;
  const int32_t prev_npc_radius = existing.npc_radius;

  const bool had_monsters = existing.hasMonsters();
  const bool had_npcs = existing.hasNpcs();

  existing.kinds |= incoming.kinds;
  if (incoming.hasNpcs()) {
    const int32_t incoming_npc_radius = incoming.effectiveRadius(true);
    existing.npc_radius =
        had_npcs ? std::max(existing.npc_radius, incoming_npc_radius)
                 : incoming_npc_radius;
  }
  if (incoming.hasMonsters()) {
    const int32_t incoming_monster_radius = incoming.effectiveRadius(false);
    existing.radius =
        had_monsters ? std::max(existing.radius, incoming_monster_radius)
                     : incoming_monster_radius;
  } else if (!had_monsters) {
    existing.radius =
        existing.npc_radius > 0
            ? existing.npc_radius
            : std::max(existing.radius, incoming.radius);
  } else if (existing.radius == 0) {
    existing.radius = incoming.radius;
  }

  return existing.kinds != prev_kinds || existing.radius != prev_radius ||
         existing.npc_radius != prev_npc_radius;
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
  if (ct && creature.outfit.lookType == 0 && creature.outfit.lookItem == 0) {
    creature.setOutfit(ct->outfit);
  }
  for (const auto &alt : creature.alternatives) {
    if (!client_data->getCreatureType(alt.name, false)) {
      client_data->addMissingCreatureType(alt.name, false);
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

void clearExistingSpawnsAndCreatures(Domain::ChunkedMap &map,
                                     Domain::History::HistoryManager &history,
                                     ImportResult &result,
                                     PositionSet &affected_set) {
  std::vector<Domain::Position> positions_to_clear;
  map.forEachChunk([&positions_to_clear](const Domain::Chunk *chunk, int16_t) {
    if (!chunk || (!chunk->hasSpawns() && chunk->getCreatureCount() == 0)) {
      return;
    }
    chunk->forEachTile([&positions_to_clear](const Domain::Tile *tile) {
      if (tile && (tile->hasSpawn() || tile->hasCreature())) {
        positions_to_clear.push_back(tile->getPosition());
      }
    });
  });

  history.reserveTiles(positions_to_clear.size());
  for (const auto &pos : positions_to_clear) {
    Domain::Tile *tile = map.getTile(pos);
    if (!tile) {
      continue;
    }
    const bool has_spawn = tile->hasSpawn();
    const bool has_creature = tile->hasCreature();
    if (!has_spawn && !has_creature) {
      continue;
    }
    history.recordTileBefore(pos, tile);
    if (has_spawn) {
      tile->removeSpawn();
      ++result.spawns_removed;
    }
    if (has_creature) {
      const int entries =
          1 + static_cast<int>(tile->getCreature()->alternatives.size());
      tile->removeCreature();
      result.creatures_removed += entries;
    }
    recordAffectedPosition(pos, affected_set, result);
  }
}

void applyStagedSpawn(const Domain::Position &pos,
                      const Domain::Spawn &src_spawn,
                      MergeMode mode,
                      const PreScanInfo &pre_scan,
                      Domain::ChunkedMap &map,
                      Domain::History::HistoryManager &history,
                      ImportResult &result,
                      PositionSet &affected_set) {
  if (mode == MergeMode::SkipDuplicates &&
      pre_scan.skipped_spawn_centers.contains(pos)) {
    ++result.spawns_skipped;
    return;
  }

  Domain::Tile *existing_tile = map.getTile(pos);
  if (existing_tile && existing_tile->hasSpawn()) {
    if (mode == MergeMode::SkipDuplicates) {
      ++result.spawns_skipped;
      return;
    }
    Domain::Spawn merged = *existing_tile->getSpawn();
    if (!mergeSpawnData(merged, src_spawn)) {
      ++result.spawns_skipped;
      return;
    }
    history.recordTileBefore(pos, existing_tile);
    *existing_tile->getSpawn() = merged;
    if (Domain::Chunk *chunk = existing_tile->getParentChunk()) {
      chunk->invalidateSpawns();
    }
    existing_tile->markDirty();
    ++result.spawns_merged;
    recordAffectedPosition(pos, affected_set, result);
    return;
  }

  history.recordTileBefore(pos, existing_tile);
  Domain::Tile *dst_tile = existing_tile ? existing_tile : map.getOrCreateTile(pos);
  if (!dst_tile) {
    return;
  }
  dst_tile->setSpawn(std::make_unique<Domain::Spawn>(src_spawn));
  ++result.spawns_imported;
  recordAffectedPosition(pos, affected_set, result);
}

void applyStagedCreature(const Domain::Position &pos,
                         const Domain::Creature &src_creature,
                         MergeMode mode,
                         const PreScanInfo &pre_scan,
                         Domain::ChunkedMap &map,
                         Domain::History::HistoryManager &history,
                         Services::ClientDataService *client_data,
                         ImportResult &result,
                         PositionSet &affected_set) {
  const int entry_count =
      1 + static_cast<int>(src_creature.alternatives.size());

  if (mode == MergeMode::SkipDuplicates &&
      !pre_scan.active_creature_positions.contains(pos) &&
      pre_scan.conflicting_creature_positions.contains(pos)) {
    result.creatures_skipped += entry_count;
    return;
  }

  Domain::Tile *dst_tile = map.getTile(pos);
  if (!dst_tile) {
    result.creatures_skipped += entry_count;
    return;
  }

  if (dst_tile->hasCreature()) {
    Domain::Creature *existing = dst_tile->getCreature();
    if (mode == MergeMode::Merge && existing && !existing->is_npc &&
        !src_creature.is_npc) {
      history.recordTileBefore(pos, dst_tile);
      existing->alternatives.push_back(Domain::CreatureAlternative{
          src_creature.name, src_creature.weight, src_creature.spawn_time,
          src_creature.direction});
      for (const auto &alt : src_creature.alternatives) {
        existing->alternatives.push_back(alt);
      }
      stampCreatureOutfit(*existing, client_data);
      dst_tile->markDirty();
      result.creatures_imported += entry_count;
      recordAffectedPosition(pos, affected_set, result);
      return;
    }

    result.creatures_skipped += entry_count;
    return;
  }

  history.recordTileBefore(pos, dst_tile);
  auto creature = std::make_unique<Domain::Creature>(src_creature);
  creature->setPosition(pos);
  stampCreatureOutfit(*creature, client_data);
  dst_tile->setCreature(std::move(creature));
  result.creatures_imported += entry_count;
  recordAffectedPosition(pos, affected_set, result);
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

  Domain::ChunkedMap staging_map;
  const PreScanInfo pre_scan = seedStagingMapFromXml(
      options.source_path, map, options.merge_mode, staging_map);

  const auto read_result = IO::SpawnXmlReader::read(
      options.source_path, staging_map, IO::SpawnKindFilter::All);
  if (!read_result.success) {
    result.error = read_result.error;
    return result;
  }

  std::vector<const Domain::Tile *> staged_tiles;
  staging_map.forEachTile([&staged_tiles](const Domain::Tile *tile) {
    if (tile && (tile->hasSpawn() || tile->hasCreature())) {
      staged_tiles.push_back(tile);
    }
  });

  PositionSet affected_set;
  history.beginOperation(historyDescriptionFor(options.merge_mode),
                         Domain::History::ActionType::Spawn);
  history.reserveTiles(staged_tiles.size());

  if (options.merge_mode == MergeMode::ReplaceAll) {
    clearExistingSpawnsAndCreatures(map, history, result, affected_set);
  }

  for (const Domain::Tile *src_tile : staged_tiles) {
    const Domain::Position pos = src_tile->getPosition();
    if (const Domain::Spawn *src_spawn = src_tile->getSpawn()) {
      applyStagedSpawn(pos, *src_spawn, options.merge_mode, pre_scan, map,
                       history, result, affected_set);
    }
    if (const Domain::Creature *src_creature = src_tile->getCreature()) {
      applyStagedCreature(pos, *src_creature, options.merge_mode, pre_scan, map,
                          history, client_data, result, affected_set);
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

void ImportMonstersController::processResult(const Context &ctx) {
  if (!ctx.dialog) {
    return;
  }

  const auto dialog_result = ctx.dialog->render();
  if (dialog_result != UI::ImportMonstersDialog::Result::Confirmed) {
    return;
  }

  auto *session =
      ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
  if (!session || !session->getMap()) {
    spdlog::warn("[ImportMonstersController] Import aborted: no active map");
    showError("Cannot import spawns: no active map loaded.");
    return;
  }

  const auto &options = ctx.dialog->getOptions();
  const auto result = importSpawns(*session->getMap(),
                                   session->getHistoryManager(), options,
                                   ctx.client_data);
  const std::string message = formatSummaryMessage(result, options.merge_mode);

  if (!result.success) {
    showError(message);
    return;
  }

  if (result.hasMutations()) {
    if (options.merge_mode == MergeMode::ReplaceAll) {
      session->clearSelection();
    }
    session->notifyTilesMutated(result.affected_positions);
    if (ctx.rendering_manager) {
      if (auto *state =
              ctx.rendering_manager->getRenderState(session->getID())) {
        state->invalidateAll();
      }
    }
    showSuccess(message);
  } else {
    showInfo(message);
  }
}

} // namespace MapEditor::Presentation
