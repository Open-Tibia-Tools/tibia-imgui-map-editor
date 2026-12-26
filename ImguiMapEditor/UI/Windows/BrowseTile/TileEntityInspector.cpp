#include "UI/Windows/BrowseTile/TileEntityInspector.h"

#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/PropertyApplier.h"
#include "Services/Properties/PropertyCapabilityResolver.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/PropertyTargetResolver.h"
#include "Services/Properties/PropertyUniquenessIndex.h"
#include "Services/Properties/PropertyValidator.h"
#include "Services/Properties/TileActionService.h"
#include "UI/Core/Theme.h"
#include "UI/Widgets/Properties/CreatureSpawnSections.h"
#include "UI/Widgets/Properties/ItemPropertySections.h"
#include "UI/Widgets/Properties/SpawnCreaturesPanel.h"
#include <imgui.h>
#include <variant>

namespace MapEditor::UI::BrowseTile {

namespace {

namespace SC = SemanticColors;
using namespace Services::Properties;

[[nodiscard]] const Domain::ItemDefinitionStore *
resolveStore(const Services::ClientDataService *cd) noexcept {
  return cd ? &cd->getItemDefinitionStore() : nullptr;
}

} // namespace

uint64_t TileEntityInspector::currentMapEpoch(const Context &ctx) noexcept {
  return ctx.document ? ctx.document->getMapMutationEpoch() : 0u;
}

uint32_t TileEntityInspector::currentMapRevision(const Context &ctx) noexcept {
  return ctx.map ? ctx.map->getRevision() : 0u;
}

void TileEntityInspector::reset() noexcept {
  last_synced_target_ = {};
  last_map_epoch_ = 0u;
  last_map_rev_ = 0u;
  item_caps_ = {};
  item_edit_ = {};
  creature_edit_ = {};
  spawn_edit_ = {};
  validation_.issues.clear();
  batch_spawn_time_ = Config::Spawn::DEFAULT_SPAWN_TIME;
}

void TileEntityInspector::sync(const PropertyTarget &target, const Context &ctx,
                               bool force_reload) {
  const uint64_t epoch = currentMapEpoch(ctx);
  const uint32_t rev = currentMapRevision(ctx);
  const bool target_changed = (target != last_synced_target_);
  const bool map_mutated = (epoch != last_map_epoch_) || (rev != last_map_rev_);

  if (!force_reload && !target_changed && !map_mutated) {
    return;
  }

  last_synced_target_ = target;
  last_map_epoch_ = epoch;
  last_map_rev_ = rev;
  validation_.issues.clear();

  if (!ctx.map || !ctx.tile || !target.isValid()) {
    item_caps_ = {};
    item_edit_ = {};
    creature_edit_ = {};
    spawn_edit_ = {};
    return;
  }

  if (target.kind == PropertyTargetKind::Item) {
    if (const Domain::Item *item = PropertyPlanner::findItemByInstanceId(
            *ctx.tile, target.instance_id)) {
      item_caps_ = PropertyCapabilityResolver::resolveItemCapabilities(
          *item, ctx.tile, resolveStore(ctx.client_data), ctx.map->getVersion(),
          ctx.brushes);
      item_edit_ = PropertyPlanner::readItemProperties(*item);
    }
  } else if (target.kind == PropertyTargetKind::Creature) {
    item_caps_ = {};
    if (const Domain::Creature *creature = ctx.tile->getCreature()) {
      creature_edit_ = PropertyPlanner::readCreatureProperties(*creature);
    }
  } else if (target.kind == PropertyTargetKind::Spawn) {
    item_caps_ = {};
    if (const Domain::Spawn *spawn = ctx.tile->getSpawn()) {
      spawn_edit_ = PropertyPlanner::readSpawnProperties(*ctx.map, *spawn);
    }
  }
}

bool TileEntityInspector::render(const PropertyTarget &target,
                                 const Context &ctx) {
  if (!ctx.tile || !target.isValid()) {
    ImGui::Spacing();
    ImGui::TextColored(SC::MutedText(), "Select an item, creature, or spawn.");
    return false;
  }

  bool committed_to_map = false;
  if (target.kind == PropertyTargetKind::Item) {
    const Domain::Item *item = PropertyPlanner::findItemByInstanceId(
        *ctx.tile, target.instance_id);
    if (!item) {
      return false;
    }

    const Properties::ItemSectionContext item_ctx{
        .map = ctx.map,
        .client_data = ctx.client_data,
        .sprite_manager = ctx.sprite_manager,
        .technical_items = ctx.technical_items,
        .app_settings = ctx.app_settings,
        .validation = validation_.issues.empty() ? nullptr : &validation_,
        .show_header = false,
        .compact_layout = true,
        .teleport_picking_active = false,
        .can_pick_teleport = static_cast<bool>(ctx.on_pick_teleport_on_map),
        .can_add_container_item = static_cast<bool>(ctx.on_open_container_add),
        .initial_focus = Properties::ItemInitialFocus::None,
        .header_subtitle = {},
        .id_scope = "BrowseTileItemProps",
    };

    const auto res = Properties::renderItemPropertySections(
        *item, item_edit_, item_caps_,
        Properties::PropertyCommitMode::CommitOnDeactivate, item_ctx);

    if (res.committed) {
      committed_to_map = commitItemEdit(target, ctx);
    }
    if (res.pick_teleport_on_map && ctx.on_pick_teleport_on_map) {
      ctx.on_pick_teleport_on_map(target);
    }
    if (res.go_to_teleport && item_edit_.teleport_dest.has_value() &&
        ctx.on_jump_to_pos) {
      ctx.on_jump_to_pos(*item_edit_.teleport_dest);
    }
    if (res.add_container_item_requested && ctx.on_open_container_add) {
      ctx.on_open_container_add(ctx.tile_pos, target.instance_id);
    }
    if (res.open_properties_instance_id.has_value() && ctx.map &&
        ctx.on_open_properties) {
      const PropertyTarget child_tgt =
          PropertyTargetResolver::resolveByInstanceId(
              *ctx.map, ctx.tile_pos, *res.open_properties_instance_id);
      if (child_tgt.isValid()) {
        ctx.on_open_properties(child_tgt);
      }
    }
  } else if (target.kind == PropertyTargetKind::Creature) {
    const Domain::Creature *creature = ctx.tile->getCreature();
    if (!creature) {
      return false;
    }
    const Properties::CreatureSectionContext cr_ctx{
        .client_data = ctx.client_data,
        .sprite_manager = ctx.sprite_manager,
        .app_settings = ctx.app_settings,
        .validation = validation_.issues.empty() ? nullptr : &validation_,
        .tile_pos = ctx.tile_pos,
        .show_header = false,
        .compact_layout = true,
        .id_scope = "BrowseTileCreatureProps",
    };
    const auto res = Properties::renderCreaturePropertySection(
        *creature, creature_edit_,
        Properties::PropertyCommitMode::CommitOnDeactivate, cr_ctx);
    if (res.committed) {
      committed_to_map = commitCreatureEdit(target, ctx);
    }
  } else if (target.kind == PropertyTargetKind::Spawn) {
    const Domain::Spawn *spawn = ctx.tile->getSpawn();
    if (!spawn) {
      return false;
    }
    const Properties::SpawnSectionContext sp_ctx{
        .map = ctx.map,
        .validation = validation_.issues.empty() ? nullptr : &validation_,
        .max_radius = ctx.max_spawn_radius,
        .show_header = false,
        .compact_layout = true,
        .id_scope = "BrowseTileSpawnProps",
    };
    const auto res = Properties::renderSpawnPropertySection(
        *spawn, spawn_edit_, Properties::PropertyCommitMode::CommitOnDeactivate,
        sp_ctx);
    if (res.committed) {
      committed_to_map |= commitSpawnEdit(target, ctx);
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    const Properties::SpawnCreaturesPanelContext list_ctx{
        .map = ctx.map,
        .client_data = ctx.client_data,
        .sprite_manager = ctx.sprite_manager,
        .brushes = ctx.brushes,
        .brush_controller = ctx.brush_controller,
        .app_settings = ctx.app_settings,
        .compact_layout = true,
        .id_scope = "BrowseTileSpawnCreatures",
    };
    const auto cr_res = Properties::renderSpawnCreaturesPanel(
        spawn_edit_, batch_spawn_time_,
        Properties::PropertyCommitMode::CommitOnDeactivate, list_ctx);
    if (cr_res.committed) {
      committed_to_map |= commitSpawnEdit(target, ctx);
    }
    if (cr_res.delete_creature_target.has_value()) {
      committed_to_map |=
          deleteSpawnCreature(*cr_res.delete_creature_target, ctx);
    }
    if (cr_res.jump_to_pos.has_value() && ctx.on_jump_to_pos) {
      ctx.on_jump_to_pos(*cr_res.jump_to_pos);
    }
    if (cr_res.open_creature_properties.has_value() && ctx.on_open_properties) {
      ctx.on_open_properties(*cr_res.open_creature_properties);
    }
    if (!std::holds_alternative<std::monostate>(cr_res.context_action) &&
        ctx.on_context_action) {
      (void)ctx.on_context_action(cr_res.context_action);
    }
  }
  return committed_to_map;
}

bool TileEntityInspector::commitItemEdit(const PropertyTarget &target,
                                         const Context &ctx) {
  if (!ctx.map || !ctx.tile || !ctx.document || !ctx.history ||
      target.kind != PropertyTargetKind::Item) {
    return false;
  }
  const Domain::Item *live =
      PropertyPlanner::findItemByInstanceId(*ctx.tile, target.instance_id);
  if (!live) {
    return false;
  }

  if (ctx.uniqueness_index) {
    ctx.uniqueness_index->ensureBuilt(*ctx.map);
  }
  const ItemValidationOptions val_opts{
      .warn_duplicate_door_id =
          ctx.app_settings ? ctx.app_settings->warnDuplicateDoorId : true,
      .uniqueness_index = ctx.uniqueness_index,
  };
  validation_ = PropertyValidator::validateItemEdit(
      *ctx.map, ctx.tile, *live, item_caps_, item_edit_, val_opts);
  if (validation_.hasErrors()) {
    return false;
  }

  const auto plan = PropertyPlanner::planItemEdit(
      *ctx.map, target, item_caps_, item_edit_, resolveStore(ctx.client_data));
  const auto res =
      PropertyApplier::applyItemEdit(*ctx.document, *ctx.history, plan);
  if (res.applied) {
    if (ctx.uniqueness_index && ctx.uniqueness_index->isBuilt() &&
        !res.mutated_positions.empty()) {
      ctx.uniqueness_index->onTilesMutated(*ctx.map, res.mutated_positions);
    }
    last_map_epoch_ = currentMapEpoch(ctx);
    last_map_rev_ = currentMapRevision(ctx);
    if (const Domain::Item *updated = PropertyPlanner::findItemByInstanceId(
            *ctx.map, ctx.tile_pos, target.instance_id)) {
      item_caps_ = PropertyCapabilityResolver::resolveItemCapabilities(
          *updated, ctx.tile, resolveStore(ctx.client_data),
          ctx.map->getVersion(), ctx.brushes);
      item_edit_ = PropertyPlanner::readItemProperties(*updated);
    }
  }
  return res.applied;
}

bool TileEntityInspector::commitCreatureEdit(const PropertyTarget &target,
                                             const Context &ctx) {
  if (!ctx.map || !ctx.document || !ctx.history ||
      target.kind != PropertyTargetKind::Creature) {
    return false;
  }
  validation_ = PropertyValidator::validateCreatureEdit(creature_edit_);
  if (validation_.hasErrors()) {
    return false;
  }
  const auto plan =
      PropertyPlanner::planCreatureEdit(*ctx.map, target, creature_edit_);
  const auto res =
      PropertyApplier::applyCreatureEdit(*ctx.document, *ctx.history, plan);
  if (res.applied) {
    last_map_epoch_ = currentMapEpoch(ctx);
    last_map_rev_ = currentMapRevision(ctx);
    if (const Domain::Tile *t = ctx.map->getTile(ctx.tile_pos);
        t && t->getCreature()) {
      creature_edit_ = PropertyPlanner::readCreatureProperties(*t->getCreature());
    }
  }
  return res.applied;
}

bool TileEntityInspector::commitSpawnEdit(const PropertyTarget &target,
                                          const Context &ctx) {
  if (!ctx.map || !ctx.document || !ctx.history ||
      target.kind != PropertyTargetKind::Spawn) {
    return false;
  }
  validation_ =
      PropertyValidator::validateSpawnEdit(spawn_edit_, ctx.max_spawn_radius);
  if (validation_.hasErrors()) {
    return false;
  }
  const auto plan = PropertyPlanner::planSpawnEdit(*ctx.map, target, spawn_edit_,
                                                   ctx.max_spawn_radius);
  const auto res =
      PropertyApplier::applySpawnEdit(*ctx.document, *ctx.history, plan);
  if (res.applied) {
    last_map_epoch_ = currentMapEpoch(ctx);
    last_map_rev_ = currentMapRevision(ctx);
    if (const Domain::Tile *t = ctx.map->getTile(ctx.tile_pos);
        t && t->getSpawn()) {
      spawn_edit_ = PropertyPlanner::readSpawnProperties(*ctx.map, *t->getSpawn());
    }
  }
  return res.applied;
}

bool TileEntityInspector::deleteSpawnCreature(
    const PropertyTarget &creature_target, const Context &ctx) {
  if (!ctx.map || !ctx.document || !ctx.history ||
      creature_target.kind != PropertyTargetKind::Creature ||
      !creature_target.isValid()) {
    return false;
  }
  const auto plan =
      TileActionService::planTileEntityDelete(*ctx.map, creature_target);
  const auto res =
      TileActionService::applyTileEntityDelete(*ctx.document, *ctx.history, plan);
  if (res.applied) {
    if (ctx.uniqueness_index && ctx.uniqueness_index->isBuilt() &&
        !res.mutated_positions.empty()) {
      ctx.uniqueness_index->onTilesMutated(*ctx.map, res.mutated_positions);
    }
    last_map_epoch_ = currentMapEpoch(ctx);
    last_map_rev_ = currentMapRevision(ctx);
    if (const Domain::Tile *t = ctx.map->getTile(ctx.tile_pos);
        t && t->getSpawn()) {
      spawn_edit_ = PropertyPlanner::readSpawnProperties(*ctx.map, *t->getSpawn());
    }
  }
  return res.applied;
}

} // namespace MapEditor::UI::BrowseTile
