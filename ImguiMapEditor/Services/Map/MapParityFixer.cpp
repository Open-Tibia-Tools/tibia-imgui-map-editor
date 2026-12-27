#include "Services/Map/MapParityFixer.h"

#include "Core/BrushId.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/Map/ContainerCleanupUtils.h"
#include "Services/Map/MapCleanupService.h"
#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace MapEditor::Services {
namespace {

[[nodiscard]] const Domain::ItemType *
resolveItemType(const Domain::Item &item,
                const Domain::ItemDefinitionStore *catalog) noexcept {
  if (catalog) {
    if (const auto *type = catalog->getItemTypeByServerId(item.getServerId())) {
      return type;
    }
  }
  return item.getType();
}

size_t removeDeprecatedContainerChildren(
    Domain::Item &container, const Domain::ItemDefinitionStore *catalog) {
  return pruneContainerChildren(
      container, [catalog](const Domain::Item &child) noexcept {
        return MapCleanupService::isItemDeprecated(
            resolveItemType(child, catalog));
      });
}

bool itemTreeHasFluidToRemap(const Domain::Item &item,
                             const Domain::ItemDefinitionStore *catalog,
                             Domain::FluidMapping from_mapping,
                             Domain::FluidMapping to_mapping,
                             size_t depth = 0u) noexcept {
  if (depth >= kMaxContainerDepth) {
    return false;
  }
  const Domain::ItemType *type = resolveItemType(item, catalog);
  if (type && (type->isFluidContainer() || type->isSplash())) {
    const uint16_t subtype = item.getSubtype();
    if (subtype != Domain::LIQUID_NONE &&
        Domain::translateFluidId(subtype, from_mapping, to_mapping) != subtype) {
      return true;
    }
  }
  if (item.isContainer()) {
    for (const auto &child : item.getContainerItems()) {
      if (child && itemTreeHasFluidToRemap(*child, catalog, from_mapping,
                                           to_mapping, depth + 1u)) {
        return true;
      }
    }
  }
  return false;
}

size_t remapItemTreeFluids(Domain::Item &item,
                           const Domain::ItemDefinitionStore *catalog,
                           Domain::FluidMapping from_mapping,
                           Domain::FluidMapping to_mapping,
                           size_t depth = 0u) noexcept {
  if (depth >= kMaxContainerDepth) {
    return 0u;
  }
  size_t changed = 0u;
  const Domain::ItemType *type = resolveItemType(item, catalog);
  if (type && (type->isFluidContainer() || type->isSplash())) {
    const uint16_t subtype = item.getSubtype();
    if (subtype != Domain::LIQUID_NONE) {
      const uint16_t translated =
          Domain::translateFluidId(subtype, from_mapping, to_mapping);
      if (translated != subtype) {
        item.setSubtype(translated);
        ++changed;
      }
    }
  }
  if (item.isContainer()) {
    for (auto &child : item.mutableContainerItems()) {
      if (child) {
        changed += remapItemTreeFluids(*child, catalog, from_mapping,
                                       to_mapping, depth + 1u);
      }
    }
  }
  return changed;
}

struct FixPlan {
  std::unordered_set<uint32_t> zero_tile_houses;
  std::unordered_set<Domain::Position> clamp_spawntime_tiles;
  std::unordered_set<Domain::Position> drop_house_item_tiles;
  std::unordered_set<Domain::Position> deprecated_item_tiles;
  bool upgrade_header_items = false;
  bool disable_gzip = false;

  [[nodiscard]] bool empty() const noexcept {
    return zero_tile_houses.empty() && clamp_spawntime_tiles.empty() &&
           drop_house_item_tiles.empty() && deprecated_item_tiles.empty() &&
           !upgrade_header_items && !disable_gzip;
  }
};

void collectFixPlan(std::span<const ParityIssue> issues, FixPlan &plan) {
  for (const ParityIssue &issue : issues) {
    if (!issue.can_auto_fix) {
      continue;
    }
    switch (issue.rule) {
    case ParityRuleId::ZeroTileHouse:
      if (issue.entity_id != 0u) {
        plan.zero_tile_houses.insert(issue.entity_id);
      }
      break;
    case ParityRuleId::SpawnTimeBelowMinimum:
      if (issue.position.has_value()) {
        plan.clamp_spawntime_tiles.insert(*issue.position);
      }
      break;
    case ParityRuleId::HouseTileDroppedItem:
      if (issue.position.has_value()) {
        plan.drop_house_item_tiles.insert(*issue.position);
      }
      break;
    case ParityRuleId::DeprecatedItem:
      if (issue.position.has_value()) {
        plan.deprecated_item_tiles.insert(*issue.position);
      }
      break;
    case ParityRuleId::InvalidHeaderItemsVersion:
      plan.upgrade_header_items = true;
      break;
    case ParityRuleId::GzipUnsupportedOnTfs:
      plan.disable_gzip = true;
      break;
    default:
      break;
    }
  }
}

void appendUniquePosition(std::vector<Domain::Position> &out,
                          std::unordered_set<Domain::Position> &seen,
                          const Domain::Position &pos) {
  if (seen.insert(pos).second) {
    out.push_back(pos);
  }
}

void applyHouseAndSpawnFixes(
    Domain::ChunkedMap &map, const FixPlan &plan,
    const std::unordered_map<uint32_t, std::vector<Domain::Position>>
        &exit_tiles_by_house,
    int32_t min_spawn_sec, ParityFixResult &result,
    std::unordered_set<Domain::Position> &affected_seen) {
  // 1) Remove 0-tile houses and clear dangling exit references
  for (uint32_t house_id : plan.zero_tile_houses) {
    if (map.getHouse(house_id) == nullptr) {
      continue;
    }
    if (auto it = exit_tiles_by_house.find(house_id);
        it != exit_tiles_by_house.end()) {
      for (const auto &pos : it->second) {
        if (Domain::Tile *tile = map.getTile(pos)) {
          if (tile->removeHouseExitId(house_id)) {
            if (!tile->isHouseExit()) {
              tile->setHouseExitBrushId(Core::InvalidBrushId);
            }
            tile->markDirty();
            appendUniquePosition(result.affected_positions, affected_seen, pos);
          }
        }
      }
    }
    if (map.removeHouse(house_id)) {
      result.houses_removed++;
      result.issues_fixed++;
    }
  }

  // 2) Clamp creature spawntime to rules.min_spawn_time_sec
  for (const auto &pos : plan.clamp_spawntime_tiles) {
    Domain::Tile *tile = map.getTile(pos);
    Domain::Creature *creature = tile ? tile->getCreature() : nullptr;
    if (!creature) {
      continue;
    }
    bool tile_changed = false;
    if (creature->spawn_time < min_spawn_sec) {
      creature->spawn_time = min_spawn_sec;
      tile_changed = true;
      result.items_modified++;
    }
    for (auto &alt : creature->alternatives) {
      if (alt.spawn_time < min_spawn_sec) {
        alt.spawn_time = min_spawn_sec;
        tile_changed = true;
        result.items_modified++;
      }
    }
    if (tile_changed) {
      tile->markDirty();
      result.issues_fixed++;
      appendUniquePosition(result.affected_positions, affected_seen, pos);
    }
  }
}

void applyItemAndHeaderFixes(
    Domain::ChunkedMap &map, const Domain::ItemDefinitionStore *catalog,
    const Domain::EffectiveFormatRules &rules, const FixPlan &plan,
    ParityFixResult &result,
    std::unordered_set<Domain::Position> &affected_seen) {
  // 3) Remove server-dropped items on HOUSETILE (ground-slot and stacked)
  for (const auto &pos : plan.drop_house_item_tiles) {
    Domain::Tile *tile = map.getTile(pos);
    if (!tile || !tile->isHouseTile()) {
      continue;
    }
    size_t removed = 0u;
    if (tile->hasGround()) {
      const Domain::Item *ground = tile->getGround();
      if (ground && MapCleanupService::isItemDroppedOnHouseTile(
                        resolveItemType(*ground, catalog), rules.house_policy)) {
        tile->removeGround();
        ++removed;
      }
    }
    const auto &items = tile->getItems();
    for (size_t i = items.size(); i > 0u; --i) {
      const size_t idx = i - 1u;
      const Domain::Item *item = items[idx].get();
      if (item && MapCleanupService::isItemDroppedOnHouseTile(
                      resolveItemType(*item, catalog), rules.house_policy)) {
        tile->removeItem(idx);
        ++removed;
      }
    }
    if (removed > 0u) {
      tile->markDirty();
      result.items_modified += removed;
      result.issues_fixed++;
      appendUniquePosition(result.affected_positions, affected_seen, pos);
    }
  }

  // 4) Remove ItemGroup::Deprecated items (ground, stacked, containers)
  for (const auto &pos : plan.deprecated_item_tiles) {
    Domain::Tile *tile = map.getTile(pos);
    if (!tile) {
      continue;
    }
    size_t removed = 0u;
    if (tile->hasGround()) {
      Domain::Item *ground = tile->getGround();
      if (ground && MapCleanupService::isItemDeprecated(
                        resolveItemType(*ground, catalog))) {
        tile->removeGround();
        ++removed;
      } else if (ground && ground->isContainer()) {
        removed += removeDeprecatedContainerChildren(*ground, catalog);
      }
    }
    const auto &items = tile->getItems();
    for (size_t i = items.size(); i > 0u; --i) {
      const size_t idx = i - 1u;
      Domain::Item *item = tile->getItem(idx);
      if (!item) {
        continue;
      }
      if (MapCleanupService::isItemDeprecated(resolveItemType(*item, catalog))) {
        tile->removeItem(idx);
        ++removed;
      } else if (item->isContainer()) {
        removed += removeDeprecatedContainerChildren(*item, catalog);
      }
    }
    if (removed > 0u) {
      tile->markDirty();
      result.items_modified += removed;
      result.issues_fixed++;
      appendUniquePosition(result.affected_positions, affected_seen, pos);
    }
  }

  // 5) Upgrade header items_major/items_minor and OTBM version to defaults
  if (plan.upgrade_header_items) {
    auto ver = map.getVersion();
    const bool needs_items_upgrade =
        ver.items_major_version < rules.min_items_major ||
        (ver.items_major_version == rules.min_items_major &&
         ver.items_minor_version < rules.min_items_minor);
    const bool needs_otbm_upgrade =
        !rules.supportsOtbmVersion(map.getFormatProfile().otbm_version);
    if (needs_items_upgrade || needs_otbm_upgrade) {
      if (needs_items_upgrade) {
        ver.items_major_version = rules.default_items_major;
        ver.items_minor_version = rules.default_items_minor;
      }
      if (needs_otbm_upgrade) {
        ver.otbm_version = Domain::toRawOtbmVersion(rules.default_otbm_version);
      }
      map.setVersion(ver);
      result.map_properties_changed = true;
      result.issues_fixed++;
    }
  }

  // 6) Disable unsupported GZIP compression under TFS / SRV
  if (plan.disable_gzip && map.getFormatProfile().compress_gzip &&
      rules.warns_on_gzip_compression) {
    Domain::MapFormatProfile profile = map.getFormatProfile();
    profile.compress_gzip = false;
    map.setFormatProfile(profile);
    result.map_properties_changed = true;
    result.issues_fixed++;
  }
}

} // namespace

ParityFixResult MapParityFixer::fixIssue(
    Domain::ChunkedMap &map, const Domain::ItemDefinitionStore *catalog,
    const Domain::EffectiveFormatRules &rules, const ParityIssue &issue,
    Domain::History::HistoryManager *history) {
  const ParityIssue single[1] = {issue};
  return fixAllSafe(map, catalog, rules, single, history);
}

ParityFixResult MapParityFixer::fixAllSafe(
    Domain::ChunkedMap &map, const Domain::ItemDefinitionStore *catalog,
    const Domain::EffectiveFormatRules &rules,
    std::span<const ParityIssue> issues,
    Domain::History::HistoryManager *history) {
  ParityFixResult result;
  FixPlan plan;
  collectFixPlan(issues, plan);
  if (plan.empty()) {
    return result;
  }

  // Locate any house exit tiles referencing houses scheduled for removal so
  // their BEFORE snapshots are recorded alongside tile-level fixes.
  std::unordered_map<uint32_t, std::vector<Domain::Position>> exit_tiles_by_house;
  std::unordered_set<uint32_t> live_houses;
  if (!plan.zero_tile_houses.empty()) {
    map.forEachTile([&](const Domain::Tile *tile) {
      if (!tile) {
        return;
      }
      const uint32_t hid = tile->getHouseId();
      if (hid != 0u && plan.zero_tile_houses.contains(hid)) {
        live_houses.insert(hid);
      }
      if (tile->isHouseExit()) {
        for (uint32_t exit_id : tile->getHouseExitIds()) {
          if (plan.zero_tile_houses.contains(exit_id)) {
            exit_tiles_by_house[exit_id].push_back(tile->getPosition());
          }
        }
      }
    });
  }

  // Filter out any house that gained live tiles since the report was scanned.
  for (uint32_t live_id : live_houses) {
    plan.zero_tile_houses.erase(live_id);
  }

  std::unordered_set<Domain::Position> all_tile_positions;
  for (const auto &p : plan.clamp_spawntime_tiles) all_tile_positions.insert(p);
  for (const auto &p : plan.drop_house_item_tiles) all_tile_positions.insert(p);
  for (const auto &p : plan.deprecated_item_tiles) all_tile_positions.insert(p);
  for (uint32_t house_id : plan.zero_tile_houses) {
    if (auto it = exit_tiles_by_house.find(house_id);
        it != exit_tiles_by_house.end()) {
      for (const auto &pos : it->second) {
        all_tile_positions.insert(pos);
      }
    }
  }

  if (history) {
    const std::string desc =
        (issues.size() == 1u)
            ? std::string("Fix parity issue (") +
                  std::string(parityRuleLabel(issues[0].rule)) + ")"
            : std::string("Fix all safe parity issues");
    history->beginOperation(desc, Domain::History::ActionType::Properties,
                            nullptr);
    history->reserveTiles(all_tile_positions.size());
    for (const auto &pos : all_tile_positions) {
      history->recordTileBefore(pos, map.getTile(pos));
    }
    for (uint32_t house_id : plan.zero_tile_houses) {
      if (map.getHouse(house_id) != nullptr) {
        history->recordHouseBefore(&map, house_id);
      }
    }
    if (plan.upgrade_header_items || plan.disable_gzip) {
      history->recordMapPropertiesBefore(&map);
    }
  }

  std::unordered_set<Domain::Position> affected_seen;
  const int32_t min_spawn_sec = std::max<int32_t>(1, rules.min_spawn_time_sec);
  applyHouseAndSpawnFixes(map, plan, exit_tiles_by_house, min_spawn_sec, result,
                          affected_seen);
  applyItemAndHeaderFixes(map, catalog, rules, plan, result, affected_seen);

  if (result.anyChanged()) {
    map.markChanged();
    if (history) {
      history->endOperation(&map, nullptr);
    }
  } else if (history) {
    history->cancelOperation();
  }
  return result;
}

std::vector<Domain::Position> MapParityFixer::collectFluidRemapPositions(
    const Domain::ChunkedMap &map, const Domain::ItemDefinitionStore *catalog,
    Domain::FluidMapping from_mapping, Domain::FluidMapping to_mapping) {
  std::vector<Domain::Position> target_positions;
  if (from_mapping == to_mapping) {
    return target_positions;
  }

  map.forEachTile([&](const Domain::Tile *tile) {
    if (!tile) {
      return;
    }
    bool needs_remap = false;
    if (const Domain::Item *ground = tile->getGround()) {
      needs_remap = itemTreeHasFluidToRemap(*ground, catalog, from_mapping,
                                            to_mapping);
    }
    if (!needs_remap) {
      for (const auto &item : tile->getItems()) {
        if (item && itemTreeHasFluidToRemap(*item, catalog, from_mapping,
                                            to_mapping)) {
          needs_remap = true;
          break;
        }
      }
    }
    if (needs_remap) {
      target_positions.push_back(tile->getPosition());
    }
  });
  return target_positions;
}

size_t MapParityFixer::remapFluidsOnPositions(
    Domain::ChunkedMap &map, const Domain::ItemDefinitionStore *catalog,
    std::span<const Domain::Position> positions,
    Domain::FluidMapping from_mapping, Domain::FluidMapping to_mapping,
    std::vector<Domain::Position> *out_affected) {
  if (from_mapping == to_mapping || positions.empty()) {
    return 0u;
  }

  size_t total_changed = 0u;
  for (const auto &pos : positions) {
    Domain::Tile *tile = map.getTile(pos);
    if (!tile) {
      continue;
    }
    size_t changed_on_tile = 0u;
    if (Domain::Item *ground = tile->getGround()) {
      changed_on_tile +=
          remapItemTreeFluids(*ground, catalog, from_mapping, to_mapping);
    }
    for (auto &item : tile->getItems()) {
      if (item) {
        changed_on_tile +=
            remapItemTreeFluids(*item, catalog, from_mapping, to_mapping);
      }
    }
    if (changed_on_tile > 0u) {
      tile->markDirty();
      total_changed += changed_on_tile;
      if (out_affected) {
        out_affected->push_back(pos);
      }
    }
  }
  return total_changed;
}

ParityFixResult MapParityFixer::remapFluidSubtypes(
    Domain::ChunkedMap &map, const Domain::ItemDefinitionStore *catalog,
    Domain::FluidMapping from_mapping, Domain::FluidMapping to_mapping,
    Domain::History::HistoryManager *history) {
  ParityFixResult result;
  const std::vector<Domain::Position> target_positions =
      collectFluidRemapPositions(map, catalog, from_mapping, to_mapping);
  if (target_positions.empty()) {
    return result;
  }

  if (history) {
    history->beginOperation("Remap fluid subtypes",
                            Domain::History::ActionType::Properties, nullptr);
    history->reserveTiles(target_positions.size());
    for (const auto &pos : target_positions) {
      history->recordTileBefore(pos, map.getTile(pos));
    }
  }

  const size_t total_changed = remapFluidsOnPositions(
      map, catalog, target_positions, from_mapping, to_mapping,
      &result.affected_positions);
  result.items_modified = total_changed;
  result.issues_fixed = total_changed;

  if (result.anyChanged()) {
    map.markChanged();
    if (history) {
      history->endOperation(&map, nullptr);
    }
  } else if (history) {
    history->cancelOperation();
  }
  return result;
}

} // namespace MapEditor::Services
