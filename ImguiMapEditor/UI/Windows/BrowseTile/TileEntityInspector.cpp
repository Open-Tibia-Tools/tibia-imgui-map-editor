#include "UI/Windows/BrowseTile/TileEntityInspector.h"

#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/PropertyCapabilityResolver.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/PropertyTargetResolver.h"
#include "UI/Core/Theme.h"
#include "UI/Widgets/Properties/CreatureSpawnSections.h"
#include "UI/Widgets/Properties/ItemPropertySections.h"
#include "UI/Widgets/Properties/SpawnCreaturesPanel.h"
#include <imgui.h>
#include <utility>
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

void TileEntityInspector::reset() noexcept {
  last_synced_target_ = {};
  last_map_epoch_ = 0u;
  last_map_rev_ = 0u;
  item_caps_ = {};
  item_edit_ = {};
  last_loaded_item_edit_ = {};
  creature_edit_ = {};
  last_loaded_creature_edit_ = {};
  spawn_edit_ = {};
  last_loaded_spawn_edit_ = {};
  validation_.issues.clear();
  batch_spawn_time_ = Config::Spawn::DEFAULT_SPAWN_TIME;
}

void TileEntityInspector::sync(const PropertyTarget &target, const Context &ctx,
                               bool force_reload) {
  const uint64_t epoch = ctx.map_mutation_epoch;
  const uint32_t rev = ctx.map ? ctx.map->getRevision() : 0u;
  const bool target_changed = (target != last_synced_target_);
  const bool map_mutated = (epoch != last_map_epoch_) || (rev != last_map_rev_);

  if (!force_reload && !target_changed && !map_mutated) {
    return;
  }

  last_synced_target_ = target;
  last_map_epoch_ = epoch;
  last_map_rev_ = rev;

  if (!ctx.map || !ctx.tile || !target.isValid()) {
    item_caps_ = {};
    item_edit_ = {};
    last_loaded_item_edit_ = {};
    creature_edit_ = {};
    last_loaded_creature_edit_ = {};
    spawn_edit_ = {};
    last_loaded_spawn_edit_ = {};
    validation_.issues.clear();
    return;
  }

  const bool must_reload = force_reload || target_changed;

  if (target.kind == PropertyTargetKind::Item) {
    if (const Domain::Item *item = PropertyPlanner::findItemByInstanceId(
            *ctx.tile, target.instance_id)) {
      const auto live_caps = PropertyCapabilityResolver::resolveItemCapabilities(
          *item, ctx.tile, resolveStore(ctx.client_data), *ctx.map,
          ctx.brushes);
      const auto live_edit = PropertyPlanner::readItemProperties(*item);
      const bool entity_changed =
          (live_edit != last_loaded_item_edit_) || (live_caps != item_caps_);
      if (must_reload || entity_changed) {
        item_caps_ = live_caps;
        item_edit_ = live_edit;
        last_loaded_item_edit_ = live_edit;
        validation_.issues.clear();
      }
    }
  } else if (target.kind == PropertyTargetKind::Creature) {
    if (must_reload) {
      item_caps_ = {};
    }
    if (const Domain::Creature *creature =
            ctx.tile->findCreatureByInstanceId(target.instance_id)) {
      const auto live_edit = PropertyPlanner::readCreatureProperties(*creature);
      if (must_reload || live_edit != last_loaded_creature_edit_) {
        creature_edit_ = live_edit;
        last_loaded_creature_edit_ = live_edit;
        validation_.issues.clear();
      }
    }
  } else if (target.kind == PropertyTargetKind::Spawn) {
    if (must_reload) {
      item_caps_ = {};
    }
    if (const Domain::Spawn *spawn = ctx.tile->getSpawn()) {
      const auto live_edit =
          PropertyPlanner::readSpawnProperties(*ctx.map, *spawn);
      if (must_reload || live_edit != last_loaded_spawn_edit_) {
        spawn_edit_ = live_edit;
        last_loaded_spawn_edit_ = live_edit;
        validation_.issues.clear();
      }
    }
  }
}

void TileEntityInspector::markSyncedAfterCommit(const PropertyTarget &target,
                                                const Context &ctx) {
  sync(target, ctx, true);
}

bool TileEntityInspector::hasUncommittedEdit(
    const PropertyTarget &target) const noexcept {
  if (!target.isValid() || target != last_synced_target_ ||
      validation_.hasErrors()) {
    return false;
  }
  switch (target.kind) {
  case PropertyTargetKind::Item:
    return item_edit_ != last_loaded_item_edit_;
  case PropertyTargetKind::Creature:
    return creature_edit_ != last_loaded_creature_edit_;
  case PropertyTargetKind::Spawn:
    return spawn_edit_ != last_loaded_spawn_edit_;
  case PropertyTargetKind::None:
  default:
    return false;
  }
}

TileEntityInspector::InspectorAction
TileEntityInspector::render(const PropertyTarget &target, const Context &ctx) {
  InspectorAction action{};
  if (!ctx.tile || !target.isValid()) {
    ImGui::Spacing();
    ImGui::TextColored(SC::MutedText(), "Select an item, creature, or spawn.");
    return action;
  }

  if (target.kind == PropertyTargetKind::Item) {
    const Domain::Item *item = PropertyPlanner::findItemByInstanceId(
        *ctx.tile, target.instance_id);
    if (!item) {
      return action;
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
        .can_pick_teleport = ctx.can_pick_teleport,
        .can_add_container_item = ctx.can_add_container_item,
        .initial_focus = Properties::ItemInitialFocus::None,
        .header_subtitle = {},
        .id_scope = "BrowseTileItemProps",
    };

    const auto res = Properties::renderItemPropertySections(
        *item, item_edit_, item_caps_,
        Properties::PropertyCommitMode::CommitOnDeactivate, item_ctx);

    action.commit_item = res.committed;
    if (res.pick_teleport_on_map) {
      action.pick_teleport_on_map = target;
    }
    if (res.go_to_teleport && item_edit_.teleport_dest.has_value()) {
      action.jump_to_pos = *item_edit_.teleport_dest;
    }
    if (res.add_container_item_requested) {
      action.open_container_add = std::pair{ctx.tile_pos, target.instance_id};
    }
    if (res.open_properties_instance_id.has_value() && ctx.map) {
      const PropertyTarget child_tgt =
          PropertyTargetResolver::resolveByInstanceId(
              *ctx.map, ctx.tile_pos, *res.open_properties_instance_id);
      if (child_tgt.isValid()) {
        action.open_properties = child_tgt;
      }
    }
  } else if (target.kind == PropertyTargetKind::Creature) {
    const Domain::Creature *creature =
        ctx.tile->findCreatureByInstanceId(target.instance_id);
    if (!creature) {
      return action;
    }
    const Properties::CreatureSectionContext cr_ctx{
        .map = ctx.map,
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
    action.commit_creature = res.committed;
  } else if (target.kind == PropertyTargetKind::Spawn) {
    const Domain::Spawn *spawn = ctx.tile->getSpawn();
    if (!spawn) {
      return action;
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
    action.commit_spawn |= res.committed;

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
    action.commit_spawn |= cr_res.committed;
    if (cr_res.delete_creature_target.has_value()) {
      action.delete_spawn_creature = cr_res.delete_creature_target;
    }
    if (cr_res.jump_to_pos.has_value()) {
      action.jump_to_pos = cr_res.jump_to_pos;
    }
    if (cr_res.open_creature_properties.has_value()) {
      action.open_properties = cr_res.open_creature_properties;
    }
    if (!std::holds_alternative<std::monostate>(cr_res.context_action)) {
      action.context_action = cr_res.context_action;
    }
  }
  return action;
}

} // namespace MapEditor::UI::BrowseTile
