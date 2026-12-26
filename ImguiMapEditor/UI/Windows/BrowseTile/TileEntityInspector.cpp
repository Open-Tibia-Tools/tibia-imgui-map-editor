#include "UI/Windows/BrowseTile/TileEntityInspector.h"

#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/ContainerEditSession.h"
#include "Services/Properties/PropertyApplier.h"
#include "Services/Properties/PropertyCapabilityResolver.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/PropertyTargetResolver.h"
#include "Services/Properties/PropertyUniquenessIndex.h"
#include "Services/Properties/PropertyValidator.h"
#include "Services/Selection/SelectionService.h"
#include "UI/Core/Theme.h"
#include "UI/Widgets/Properties/CreatureSpawnSections.h"
#include "UI/Widgets/Properties/ItemPropertySections.h"
#include <array>
#include <format>
#include <imgui.h>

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

void TileEntityInspector::notifyUser(const Context &ctx,
                                     Core::NotificationLevel level,
                                     std::string_view msg) const {
  if (ctx.on_notify && !msg.empty()) {
    ctx.on_notify(level, msg);
  }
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
  outfit_picker_.reset();
  container_clipboard_.clear();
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
  if (target_changed) {
    outfit_picker_.reset();
  }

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
    if (const Domain::Creature *creature = ctx.tile->getCreature()) {
      creature_edit_ = PropertyPlanner::readCreatureProperties(*creature);
    }
  } else if (target.kind == PropertyTargetKind::Spawn) {
    if (const Domain::Spawn *spawn = ctx.tile->getSpawn()) {
      spawn_edit_ = PropertyPlanner::readSpawnProperties(*ctx.map, *spawn);
    }
  }
}

void TileEntityInspector::render(const PropertyTarget &target,
                                 const Context &ctx) {
  if (!ctx.tile || !target.isValid()) {
    ImGui::Spacing();
    ImGui::TextColored(SC::MutedText(), "Select an item, creature, or spawn.");
    return;
  }

  if (target.kind == PropertyTargetKind::Item) {
    const Domain::Item *item = PropertyPlanner::findItemByInstanceId(
        *ctx.tile, target.instance_id);
    if (!item) {
      return;
    }

    const Properties::ItemSectionContext item_ctx{
        .map = ctx.map,
        .client_data = ctx.client_data,
        .sprite_manager = ctx.sprite_manager,
        .technical_items = ctx.technical_items,
        .app_settings = ctx.app_settings,
        .outfit_picker_widget = &outfit_picker_,
        .teleport_preview_provider = ctx.teleport_preview_provider,
        .validation = validation_.issues.empty() ? nullptr : &validation_,
        .show_header = true,
        .show_inline_container = true,
        .compact_layout = true,
        .use_large_container_icons =
            ctx.app_settings ? ctx.app_settings->useLargeContainerIcons : true,
        .teleport_picking_active = false,
        .container_has_clipboard = !container_clipboard_.empty(),
        .initial_focus = Properties::ItemInitialFocus::None,
        .header_subtitle = {},
        .id_scope = "BrowseTileItemProps",
    };

    const auto res = Properties::renderItemPropertySections(
        *item, item_edit_, item_caps_,
        Properties::PropertyCommitMode::CommitOnDeactivate, item_ctx);

    if (res.go_to_teleport && item_edit_.teleport_dest.has_value() &&
        ctx.on_jump_to_pos) {
      ctx.on_jump_to_pos(*item_edit_.teleport_dest);
    }
    if (res.pick_teleport_on_map && ctx.on_pick_teleport_on_map) {
      ctx.on_pick_teleport_on_map(target);
    }
    if (res.committed) {
      commitItemEdit(target, ctx);
    }
    if (res.container_action.hasAction()) {
      handleInlineContainerAction(*item, res.container_action, ctx);
    }
  } else if (target.kind == PropertyTargetKind::Creature) {
    const Domain::Creature *creature = ctx.tile->getCreature();
    if (!creature) {
      return;
    }
    const Properties::CreatureSectionContext cr_ctx{
        .client_data = ctx.client_data,
        .sprite_manager = ctx.sprite_manager,
        .app_settings = ctx.app_settings,
        .validation = validation_.issues.empty() ? nullptr : &validation_,
        .tile_pos = ctx.tile_pos,
        .show_header = true,
        .compact_layout = true,
        .id_scope = "BrowseTileCreatureProps",
    };
    const auto res = Properties::renderCreaturePropertySection(
        *creature, creature_edit_,
        Properties::PropertyCommitMode::CommitOnDeactivate, cr_ctx);
    if (res.committed) {
      commitCreatureEdit(target, ctx);
    }
  } else if (target.kind == PropertyTargetKind::Spawn) {
    const Domain::Spawn *spawn = ctx.tile->getSpawn();
    if (!spawn) {
      return;
    }
    const Properties::SpawnSectionContext sp_ctx{
        .map = ctx.map,
        .validation = validation_.issues.empty() ? nullptr : &validation_,
        .max_radius = ctx.max_spawn_radius,
        .show_header = true,
        .compact_layout = true,
        .id_scope = "BrowseTileSpawnProps",
    };
    const auto res = Properties::renderSpawnPropertySection(
        *spawn, spawn_edit_, Properties::PropertyCommitMode::CommitOnDeactivate,
        sp_ctx);
    if (res.committed) {
      commitSpawnEdit(target, ctx);
    }
  }
}

void TileEntityInspector::commitItemEdit(const PropertyTarget &target,
                                         const Context &ctx) {
  if (!ctx.map || !ctx.tile || !ctx.document || !ctx.history ||
      target.kind != PropertyTargetKind::Item) {
    return;
  }
  const Domain::Item *live =
      PropertyPlanner::findItemByInstanceId(*ctx.tile, target.instance_id);
  if (!live) {
    return;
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
    return;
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
}

void TileEntityInspector::commitCreatureEdit(const PropertyTarget &target,
                                             const Context &ctx) {
  if (!ctx.map || !ctx.document || !ctx.history ||
      target.kind != PropertyTargetKind::Creature) {
    return;
  }
  validation_ = PropertyValidator::validateCreatureEdit(creature_edit_);
  if (validation_.hasErrors()) {
    return;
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
}

void TileEntityInspector::commitSpawnEdit(const PropertyTarget &target,
                                          const Context &ctx) {
  if (!ctx.map || !ctx.document || !ctx.history ||
      target.kind != PropertyTargetKind::Spawn) {
    return;
  }
  validation_ =
      PropertyValidator::validateSpawnEdit(spawn_edit_, ctx.max_spawn_radius);
  if (validation_.hasErrors()) {
    return;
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
}

void TileEntityInspector::handleInlineContainerAction(
    const Domain::Item &container, const Properties::ContainerGridAction &act,
    const Context &ctx) {
  if (!ctx.map || !act.hasAction()) {
    return;
  }
  const uint64_t container_id = container.getInstanceId();
  const auto &children = container.getContainerItems();

  switch (act.kind) {
  case Properties::ContainerGridActionKind::None:
  case Properties::ContainerGridActionKind::FocusContainer:
  case Properties::ContainerGridActionKind::CloseContainerPanel:
  case Properties::ContainerGridActionKind::SelectSlot:
    return;

  case Properties::ContainerGridActionKind::EditSlot:
  case Properties::ContainerGridActionKind::OpenContainerSlot:
    if (act.slot_index < children.size() && children[act.slot_index] &&
        ctx.on_open_properties) {
      const PropertyTarget child_tgt =
          PropertyTargetResolver::resolveByInstanceId(
              *ctx.map, ctx.tile_pos, children[act.slot_index]->getInstanceId());
      if (child_tgt.isValid()) {
        ctx.on_open_properties(child_tgt);
      }
    }
    return;

  case Properties::ContainerGridActionKind::AddAtSlot:
    if (ctx.on_open_container_add) {
      const std::optional<size_t> insert_idx =
          (act.slot_index < children.size())
              ? std::optional<size_t>(act.slot_index)
              : std::nullopt;
      ctx.on_open_container_add(ctx.tile_pos, container_id, insert_idx);
    }
    return;

  case Properties::ContainerGridActionKind::RemoveSlot:
    if (ctx.on_remove_container_item) {
      (void)ctx.on_remove_container_item(ctx.tile_pos, container_id,
                                         act.slot_index);
    } else if (ctx.document && ctx.history) {
      (void)PropertyApplier::removeContainerItem(
          *ctx.document, *ctx.history, ctx.tile_pos, container_id,
          act.slot_index);
    }
    return;

  case Properties::ContainerGridActionKind::MoveSlot:
    if (ctx.document && ctx.history) {
      (void)PropertyApplier::moveContainerItem(
          *ctx.document, *ctx.history, ctx.tile_pos, container_id,
          act.src_slot_index, container_id, act.slot_index);
    }
    return;

  case Properties::ContainerGridActionKind::DropIntoContainerSlot:
    if (ctx.document && ctx.history && act.slot_index < children.size() &&
        children[act.slot_index]) {
      const uint64_t dst_id = children[act.slot_index]->getInstanceId();
      const size_t dst_end =
          children[act.slot_index]->getContainerItems().size();
      (void)PropertyApplier::moveContainerItem(
          *ctx.document, *ctx.history, ctx.tile_pos, container_id,
          act.src_slot_index, dst_id, dst_end);
    }
    return;

  case Properties::ContainerGridActionKind::CopyContents:
    container_clipboard_.clear();
    container_clipboard_.reserve(children.size());
    for (const auto &child : children) {
      if (child) {
        container_clipboard_.push_back(child->clone());
      }
    }
    notifyUser(ctx, Core::NotificationLevel::Info,
               std::format("Copied {} container item(s).",
                           container_clipboard_.size()));
    return;

  case Properties::ContainerGridActionKind::PasteContents: {
    if (!ctx.document || !ctx.history || container_clipboard_.empty()) {
      return;
    }
    Domain::Tile *tile = ctx.map->getTile(ctx.tile_pos);
    Domain::Item *mutable_cont =
        tile ? PropertyPlanner::findItemByInstanceIdMutable(*tile, container_id)
             : nullptr;
    if (!mutable_cont) return;
    const uint16_t cap = ContainerEditSession::resolveContainerCapacity(
        *mutable_cont, resolveStore(ctx.client_data));
    if (mutable_cont->getContainerItems().size() >= cap) {
      notifyUser(ctx, Core::NotificationLevel::Warning, "Container is full.");
      return;
    }
    auto &hist = ctx.history->getHistoryManager();
    hist.beginOperation("Paste container contents",
                        Domain::History::ActionType::Properties,
                        &ctx.history->getSelectionService());
    hist.recordTileBefore(ctx.tile_pos, tile);
    size_t pasted = 0u;
    for (const auto &src : container_clipboard_) {
      if (!src || mutable_cont->getContainerItems().size() >= cap) break;
      tile->addContainerItem(*mutable_cont, src->clone());
      ++pasted;
    }
    if (pasted > 0u) {
      tile->markDirty();
      ctx.map->markChanged();
      hist.endOperation(ctx.map, &ctx.history->getSelectionService());
      const std::array<Domain::Position, 1> pos_arr{ctx.tile_pos};
      ctx.document->notifyTilesMutated(pos_arr);
      if (ctx.uniqueness_index && ctx.uniqueness_index->isBuilt()) {
        ctx.uniqueness_index->onTilesMutated(*ctx.map, pos_arr);
      }
    } else {
      hist.cancelOperation();
    }
    return;
  }
  }
}

} // namespace MapEditor::UI::BrowseTile
