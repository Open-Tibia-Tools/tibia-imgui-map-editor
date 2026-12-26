#include "Presentation/Dialogs/EntityPropertiesController.h"

#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/Search/FindItemFilter.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Presentation/NotificationHelper.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/PropertyApplier.h"
#include "Services/Properties/PropertyCapabilityResolver.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/PropertyUniquenessIndex.h"
#include "Services/Properties/PropertyValidator.h"
#include "UI/Widgets/Properties/TeleportPreviewWidget.h"
#include <format>
#include <utility>
#include <variant>

namespace MapEditor::Presentation {

namespace {

using namespace Services::Properties;

[[nodiscard]] const Domain::ItemDefinitionStore *
resolveStore(const Services::ClientDataService *cd) noexcept {
  return cd ? &cd->getItemDefinitionStore() : nullptr;
}

[[nodiscard]] ItemPropertyCapabilities
resolveCaps(const Domain::Item &item, const Domain::Tile *tile,
            const Domain::ChunkedMap &map, const Services::ClientDataService *cd,
            const Brushes::BrushRegistry *brushes) {
  return PropertyCapabilityResolver::resolveItemCapabilities(
      item, tile, resolveStore(cd), map.getVersion(), brushes);
}

[[nodiscard]] bool
findSlotPathByInstanceId(const Domain::Item *node, uint64_t target_id,
                         ContainerPath &out) {
  if (!node || target_id == 0u) return false;
  if (node->getInstanceId() == target_id) return true;
  if (!node->isContainer()) return false;
  const auto &children = node->getContainerItems();
  for (size_t i = 0u; i < children.size(); ++i) {
    out.push_back(i);
    if (findSlotPathByInstanceId(children[i].get(), target_id, out)) {
      return true;
    }
    out.pop_back();
  }
  return false;
}

} // namespace

bool EntityPropertiesController::openForTarget(const PropertyTarget &target,
                                               const OpenContext &ctx) {
  if (!ctx.window || !ctx.map || !target.isValid()) return false;
  cancel(ctx.window, ctx.confirm_dialog, ctx.find_item_dialog);

  const Domain::Tile *tile = ctx.map->getTile(target.pos);
  if (!tile) return false;

  PropertyTarget effective_target = target;
  if (target.kind == PropertyTargetKind::Item) {
    const Domain::ItemDefinitionStore *store = resolveStore(ctx.client_data);
    if (target.isNestedContainerItem()) {
      const uint64_t root_id = target.container_path.front();
      const Domain::Item *root_item =
          PropertyPlanner::findItemByInstanceId(*tile, root_id);
      ContainerPath child_slot_path;
      if (!root_item ||
          !findSlotPathByInstanceId(root_item, target.instance_id,
                                    child_slot_path) ||
          child_slot_path.empty()) {
        return false;
      }
      root_caps_ =
          resolveCaps(*root_item, tile, *ctx.map, ctx.client_data, ctx.brushes);
      window_title_ = std::string(
          PropertyCapabilityResolver::resolveModalDisplayTitle(root_caps_));
      effective_target = PropertyTarget{
          .kind = PropertyTargetKind::Item,
          .pos = target.pos,
          .instance_id = root_id,
      };
      if (!container_session_.open(*ctx.map, effective_target, store)) {
        return false;
      }
      ContainerPath ancestor;
      for (size_t d = 0u; d + 1u < child_slot_path.size(); ++d) {
        ancestor.push_back(child_slot_path[d]);
        (void)container_session_.openNestedContainer(ancestor, store);
      }
      if (const Domain::Item *child =
              container_session_.getItemAt(child_slot_path);
          child && ContainerEditSession::isItemContainer(*child, store)) {
        (void)container_session_.openNestedContainer(child_slot_path, store);
      }
      (void)container_session_.selectActiveItem(child_slot_path);
      syncActiveContainerItemState(*ctx.map, ctx.client_data, ctx.brushes);
    } else {
      const Domain::Item *item =
          PropertyPlanner::findItemByInstanceId(*tile, target.instance_id);
      if (!item) return false;
      root_caps_ =
          resolveCaps(*item, tile, *ctx.map, ctx.client_data, ctx.brushes);
      window_title_ = std::string(
          PropertyCapabilityResolver::resolveModalDisplayTitle(root_caps_));
      if (root_caps_.is_container) {
        if (!container_session_.open(*ctx.map, target, store)) {
          return false;
        }
        syncActiveContainerItemState(*ctx.map, ctx.client_data, ctx.brushes);
      } else {
        active_item_caps_ = root_caps_;
        item_edit_ = PropertyPlanner::readItemProperties(*item);
        active_item_subtitle_ = std::format(
            "Pos: {}, {}, {}", target.pos.x, target.pos.y, target.pos.z);
      }
    }
  } else if (target.kind == PropertyTargetKind::Creature) {
    const Domain::Creature *creature = tile->getCreature();
    if (!creature || creature->getInstanceId() != target.instance_id) return false;
    creature_edit_ = PropertyPlanner::readCreatureProperties(*creature);
    window_title_ = "Creature Properties";
  } else if (target.kind == PropertyTargetKind::Spawn) {
    const Domain::Spawn *spawn = tile->getSpawn();
    if (!spawn || spawn->getInstanceId() != target.instance_id) return false;
    spawn_edit_ = PropertyPlanner::readSpawnProperties(*ctx.map, *spawn);
    window_title_ = "Spawn Properties";
  } else {
    return false;
  }

  target_ = effective_target;
  session_id_ = ctx.session_id;
  last_mutation_epoch_ = ctx.map_mutation_epoch;
  open_ = true;
  has_user_edits_ = picking_teleport_ = suppress_escape_this_frame_ = false;
  active_window_ = ctx.window;
  active_confirm_ = ctx.confirm_dialog;
  active_find_item_ = ctx.find_item_dialog;
  ctx.window->open();
  return true;
}

void EntityPropertiesController::cancel(
    UI::EntityPropertiesWindow *window, UI::ConfirmationDialog *confirm_dialog,
    UI::Dialogs::FindItemDialog *find_item_dialog) noexcept {
  if (auto *win = window ? window : active_window_) win->close();
  if (auto *dlg = confirm_dialog ? confirm_dialog : active_confirm_) dlg->reset();
  fallback_confirm_.reset();

  if (pending_container_pick_.has_value() || pending_direct_pick_.has_value()) {
    if (auto *find = find_item_dialog ? find_item_dialog : active_find_item_;
        find && find->isOpen()) {
      find->close();
    }
    pending_container_pick_.reset();
    pending_direct_pick_.reset();
  }

  container_session_.close();
  validation_.issues.clear();
  pending_warnings_.clear();
  pending_warning_index_ = 0u;
  pending_switch_target_.reset();
  target_ = {};
  root_caps_ = active_item_caps_ = {};
  item_edit_ = {};
  creature_edit_ = {};
  spawn_edit_ = {};
  window_title_.clear();
  active_item_subtitle_.clear();
  open_ = has_user_edits_ = picking_teleport_ = suppress_escape_this_frame_ = false;
  session_id_ = last_mutation_epoch_ = 0u;
  active_window_ = nullptr;
  active_confirm_ = nullptr;
  active_find_item_ = nullptr;
}

void EntityPropertiesController::cancelIfSession(
    SessionID session_id, UI::EntityPropertiesWindow *window,
    UI::ConfirmationDialog *confirm_dialog,
    UI::Dialogs::FindItemDialog *find_item_dialog) noexcept {
  if ((open_ && session_id_ == session_id) ||
      (pending_direct_pick_.has_value() &&
       pending_direct_pick_->session_id == session_id)) {
    cancel(window, confirm_dialog, find_item_dialog);
  }
}

void EntityPropertiesController::syncActiveContainerItemState(
    const Domain::ChunkedMap &map, const Services::ClientDataService *cd,
    const Brushes::BrushRegistry *brushes) {
  const Domain::Item *active_item = container_session_.getActiveItem();
  if (!active_item) return;
  const Domain::Tile *tile = map.getTile(container_session_.getTilePosition());
  active_item_caps_ = resolveCaps(*active_item, tile, map, cd, brushes);
  item_edit_ = PropertyPlanner::readItemProperties(*active_item);
  active_item_subtitle_ = ContainerSessionActions::formatItemSubtitle(
      container_session_, container_session_.getActiveItemPath(), cd);
}

bool EntityPropertiesController::syncWithMapEpoch(const ProcessContext &ctx) {
  const Domain::ChunkedMap *map = ctx.document ? ctx.document->getMap() : nullptr;
  if (!map) return false;
  const uint64_t cur_epoch = ctx.document->getMapMutationEpoch();
  if (cur_epoch == last_mutation_epoch_) return true;
  last_mutation_epoch_ = cur_epoch;

  if (!PropertyPlanner::isTargetAlive(*map, target_)) {
    if (ctx.show_notifications) showWarning("Target entity no longer exists on the map.", 2500);
    cancel(ctx.window, ctx.confirm_dialog, ctx.find_item_dialog);
    return false;
  }

  const Domain::Tile *tile = map->getTile(target_.pos);
  if (target_.kind == PropertyTargetKind::Item) {
    if (container_session_.isOpen()) {
      if (const Domain::Item *active = container_session_.getActiveItem()) {
        active_item_caps_ = resolveCaps(*active, tile, *map, ctx.client_data, ctx.brushes);
      }
    } else if (const Domain::Item *live = PropertyPlanner::findItemByInstanceId(
                   *map, target_.pos, target_.instance_id)) {
      active_item_caps_ = resolveCaps(*live, tile, *map, ctx.client_data, ctx.brushes);
      if (!has_user_edits_) item_edit_ = PropertyPlanner::readItemProperties(*live);
    }
  } else if (!has_user_edits_ && tile) {
    if (target_.kind == PropertyTargetKind::Creature && tile->getCreature()) {
      creature_edit_ = PropertyPlanner::readCreatureProperties(*tile->getCreature());
    } else if (target_.kind == PropertyTargetKind::Spawn && tile->getSpawn()) {
      spawn_edit_ = PropertyPlanner::readSpawnProperties(*map, *tile->getSpawn());
    }
  }
  return true;
}

void EntityPropertiesController::processFrame(const ProcessContext &ctx) {
  UI::ConfirmationDialog &confirm_dlg =
      ctx.confirm_dialog ? *ctx.confirm_dialog : fallback_confirm_;
  if (pending_direct_pick_.has_value()) {
    if (ctx.active_session_id != pending_direct_pick_->session_id ||
        (ctx.find_item_dialog && !ctx.find_item_dialog->isOpen())) {
      pending_direct_pick_.reset();
    }
  }
  if (!open_) {
    (void)confirm_dlg.render();
    return;
  }
  if (!ctx.window || !ctx.document || !ctx.document->getMap() ||
      ctx.active_session_id != session_id_) {
    cancel(ctx.window, ctx.confirm_dialog, ctx.find_item_dialog);
    (void)confirm_dlg.render();
    return;
  }

  active_window_ = ctx.window;
  active_confirm_ = ctx.confirm_dialog;
  active_find_item_ = ctx.find_item_dialog;
  if (!syncWithMapEpoch(ctx)) {
    (void)confirm_dlg.render();
    return;
  }
  if (pending_container_pick_.has_value() && ctx.find_item_dialog &&
      !ctx.find_item_dialog->isOpen()) {
    pending_container_pick_.reset();
  }

  const Domain::ChunkedMap *map = ctx.document->getMap();
  const Domain::Tile *tile = map->getTile(target_.pos);
  const Domain::Item *display_item =
      (target_.kind == PropertyTargetKind::Item)
          ? (container_session_.isOpen()
                 ? container_session_.getActiveItem()
                 : PropertyPlanner::findItemByInstanceId(*map, target_.pos, target_.instance_id))
          : nullptr;

  const bool suppress_esc = std::exchange(suppress_escape_this_frame_, false);
  const bool has_tp_provider =
      static_cast<bool>(ctx.teleport_preview_provider.acquire_game_preview) ||
      static_cast<bool>(ctx.teleport_preview_provider.acquire_minimap_preview);
  const bool modal_open = confirm_dlg.isOpen() || hasPendingWarning() ||
                          pending_switch_target_.has_value();
  const UI::EntityPropertiesWindow::RenderContext win_ctx{
      .kind = target_.kind, .map = map, .client_data = ctx.client_data,
      .sprite_manager = ctx.sprite_manager, .brushes = ctx.brushes,
      .brush_controller = ctx.brush_controller,
      .technical_items = ctx.technical_items,
      .app_settings = ctx.app_settings,
      .teleport_preview_provider =
          has_tp_provider ? &ctx.teleport_preview_provider : nullptr,
      .item = display_item,
      .item_edit = &item_edit_, .item_caps = &active_item_caps_,
      .creature = (target_.kind == PropertyTargetKind::Creature && tile) ? tile->getCreature() : nullptr,
      .creature_edit = &creature_edit_, .tile_pos = target_.pos,
      .spawn = (target_.kind == PropertyTargetKind::Spawn && tile) ? tile->getSpawn() : nullptr,
      .spawn_edit = &spawn_edit_, .max_spawn_radius = ctx.max_spawn_radius,
      .container_session = container_session_.isOpen() ? &container_session_ : nullptr,
      .window_title_override = window_title_, .item_header_subtitle = active_item_subtitle_,
      .validation = validation_.issues.empty() ? nullptr : &validation_,
      .teleport_picking_active = picking_teleport_,
      .suppress_escape_close = suppress_esc,
      .use_large_container_icons = ctx.app_settings ? ctx.app_settings->useLargeContainerIcons : true,
      .modal_popup_open = modal_open,
  };

  if (const auto action = ctx.window->render(win_ctx); action.hasAction()) {
    handleWindowAction(action, ctx);
  }
  if (isPickingTeleportDestination() &&
      UI::Properties::renderTeleportPickBanner(
          confirm_dlg.isOpen() || hasPendingWarning() ||
          pending_switch_target_.has_value())) {
    picking_teleport_ = false;
  }
  processConfirmationDialog(confirm_dlg, ctx);
}

void EntityPropertiesController::handleWindowAction(
    const UI::EntityPropertiesWindow::WindowAction &action,
    const ProcessContext &ctx) {
  if (!open_) return;
  if (action.edited) { has_user_edits_ = true; validation_.issues.clear(); }
  if (action.cancel_requested) {
    cancel(ctx.window, ctx.confirm_dialog, ctx.find_item_dialog);
    return;
  }
  if (action.pick_teleport_on_map) picking_teleport_ = !picking_teleport_;
  if (action.go_to_teleport && item_edit_.teleport_dest.has_value() && ctx.on_jump_to_pos) {
    ctx.on_jump_to_pos(*item_edit_.teleport_dest);
  }
  if (action.jump_to_pos.has_value() && ctx.on_jump_to_pos) {
    ctx.on_jump_to_pos(*action.jump_to_pos);
  }
  if (!std::holds_alternative<std::monostate>(action.context_action) &&
      ctx.on_context_action) {
    (void)ctx.on_context_action(action.context_action);
  }
  if (action.open_entity_properties.has_value()) {
    requestSwitchTarget(*action.open_entity_properties, ctx);
    return;
  }

  if (action.container_action.hasAction() && container_session_.isOpen() &&
      ctx.document && ctx.document->getMap()) {
    const Domain::ChunkedMap *map = ctx.document->getMap();
    const ContainerSessionActions::ContainerActionContext act_ctx{
        map, ctx.client_data, ctx.brushes, buildValidationOptions(ctx), ctx.show_notifications};
    const auto outcome = ContainerSessionActions::applyGridAction(
        container_session_, action.container_action, active_item_caps_, item_edit_,
        act_ctx, validation_);
    if (outcome.mutated_working_tree) has_user_edits_ = true;
    if (outcome.selection_changed) {
      picking_teleport_ = false;
      syncActiveContainerItemState(*map, ctx.client_data, ctx.brushes);
      if (ctx.window) ctx.window->requestInitialFieldFocus();
    }
    if (outcome.open_item_picker.has_value()) {
      pending_container_pick_ = *outcome.open_item_picker;
      if (ctx.find_item_dialog) {
        Domain::Search::FindItemOpenOptions opts{};
        opts.window_title = "Add Item to Container";
        opts.action_set = Domain::Search::FindItemActionSet::ConfirmOnly;
        opts.only_pickupables = true;
        opts.include_creatures = false;
        ctx.find_item_dialog->open(opts, ctx.app_settings);
      }
    }
  }
  if (action.commit_requested) submitCommit(ctx);
}

bool EntityPropertiesController::handleFindItemResult(
    const UI::Dialogs::FindItemDialogResult &result,
    const Services::ClientDataService *cd, const Domain::ChunkedMap *map,
    const Brushes::BrushRegistry *brushes, bool show_notifications) {
  if (!open_ || !pending_container_pick_.has_value() ||
      std::holds_alternative<std::monostate>(result)) {
    return false;
  }
  const auto pick = std::exchange(pending_container_pick_, std::nullopt);
  if (const auto *confirmed = std::get_if<UI::Dialogs::ConfirmItemAction>(&result)) {
    if (!confirmed->is_creature && confirmed->server_id > 0u &&
        confirmed->server_id <= 0xFFFFu && container_session_.isOpen()) {
      const uint16_t sid = static_cast<uint16_t>(confirmed->server_id);
      const Domain::ItemDefinitionStore *store = resolveStore(cd);
      if (!ContainerEditSession::canPlaceInContainer(sid, store)) {
        if (show_notifications) {
          showWarning("Only pickupable items can be placed inside a container.",
                      2500);
        }
      } else if (container_session_.addItem(pick->container_path, sid, store,
                                            pick->insert_index)) {
        has_user_edits_ = true;
        if (map) {
          if (const Domain::Item *active = container_session_.getActiveItem()) {
            const Domain::Tile *tile = map->getTile(container_session_.getTilePosition());
            active_item_caps_ = resolveCaps(*active, tile, *map, cd, brushes);
            active_item_subtitle_ = ContainerSessionActions::formatItemSubtitle(
                container_session_, container_session_.getActiveItemPath(), cd);
          }
        }
      } else if (show_notifications) {
        showWarning("Container is full.", 2000);
      }
    }
    return true;
  }
  return std::holds_alternative<UI::Dialogs::CancelledAction>(result);
}

bool EntityPropertiesController::handleFindItemResult(
    const UI::Dialogs::FindItemDialogResult &result,
    const ProcessContext &ctx) {
  if (std::holds_alternative<std::monostate>(result)) {
    return false;
  }
  if (pending_direct_pick_.has_value()) {
    const auto pick = std::exchange(pending_direct_pick_, std::nullopt);
    if (const auto *confirmed =
            std::get_if<UI::Dialogs::ConfirmItemAction>(&result)) {
      if (!confirmed->is_creature && confirmed->server_id > 0u &&
          confirmed->server_id <= 0xFFFFu && ctx.document && ctx.history &&
          ctx.document->getMap() && ctx.active_session_id == pick->session_id) {
        const auto res = PropertyApplier::addContainerItem(
            *ctx.document, *ctx.history, pick->pos,
            pick->container_instance_id,
            static_cast<uint16_t>(confirmed->server_id), pick->insert_index);
        if (res.applied && ctx.uniqueness_index &&
            ctx.uniqueness_index->isBuilt() && !res.mutated_positions.empty()) {
          ctx.uniqueness_index->onTilesMutated(*ctx.document->getMap(),
                                               res.mutated_positions);
        } else if (!res.applied && ctx.show_notifications) {
          showWarning(
              res.target_missing
                  ? "Target container no longer exists."
                  : (res.rejected_not_pickupable
                         ? "Only pickupable items can be placed inside a container."
                         : "Container is full."),
              2500);
        }
      }
      return true;
    }
    return std::holds_alternative<UI::Dialogs::CancelledAction>(result);
  }
  return handleFindItemResult(
      result, ctx.client_data,
      ctx.document ? ctx.document->getMap() : nullptr, ctx.brushes,
      ctx.show_notifications);
}

void EntityPropertiesController::requestDirectContainerItemPick(
    const DirectContainerPickRequest &req,
    UI::Dialogs::FindItemDialog *find_item_dialog,
    const Services::AppSettings *app_settings) {
  if (!find_item_dialog || !req.pos.isValid() ||
      req.container_instance_id == 0u) {
    return;
  }
  pending_container_pick_.reset();
  pending_direct_pick_ = req;
  active_find_item_ = find_item_dialog;
  Domain::Search::FindItemOpenOptions opts{};
  opts.window_title = "Add Item to Container";
  opts.action_set = Domain::Search::FindItemActionSet::ConfirmOnly;
  opts.only_pickupables = true;
  opts.include_creatures = false;
  find_item_dialog->open(opts, app_settings);
}

bool EntityPropertiesController::handleTeleportPickClick(
    const Domain::Position &pos, const Domain::ChunkedMap *map) {
  if (!isPickingTeleportDestination() ||
      target_.kind != PropertyTargetKind::Item || !active_item_caps_.is_teleport) {
    return false;
  }
  item_edit_.teleport_dest = pos;
  has_user_edits_ = true;
  picking_teleport_ = false;
  validation_.issues.clear();
  if (container_session_.isOpen()) {
    (void)container_session_.applyEditToItem(
        container_session_.getActiveItemPath(), active_item_caps_, item_edit_,
        map ? map->getWidth() : uint16_t{0}, map ? map->getHeight() : uint16_t{0});
  }
  if (active_window_) active_window_->requestFocus();
  return true;
}

ItemValidationOptions EntityPropertiesController::buildValidationOptions(
    const ProcessContext &ctx) const noexcept {
  return {.warn_duplicate_door_id =
              ctx.app_settings ? ctx.app_settings->warnDuplicateDoorId : true,
          .uniqueness_index = ctx.uniqueness_index};
}

void EntityPropertiesController::submitCommit(const ProcessContext &ctx) {
  if (!open_ || !ctx.document || !ctx.document->getMap()) return;
  const Domain::ChunkedMap &map = *ctx.document->getMap();
  if (ctx.uniqueness_index) ctx.uniqueness_index->ensureBuilt(map);

  picking_teleport_ = false;
  validation_.issues.clear();
  pending_warnings_.clear();
  pending_warning_index_ = 0u;

  if (target_.kind == PropertyTargetKind::Item) {
    const ItemValidationOptions val_opts = buildValidationOptions(ctx);
    if (container_session_.isOpen()) {
      const ContainerSessionActions::ContainerActionContext act_ctx{
          &map, ctx.client_data, ctx.brushes, val_opts, ctx.show_notifications};
      if (!ContainerSessionActions::flushActiveItemEdit(
              container_session_, active_item_caps_, item_edit_, act_ctx, validation_)) {
        return;
      }
      auto tree_val = ContainerSessionActions::validateContainerTree(container_session_, act_ctx);
      validation_ = std::move(tree_val.validation);
      if (validation_.hasErrors()) {
        if (tree_val.first_error_path.has_value() &&
            container_session_.selectActiveItem(*tree_val.first_error_path)) {
          syncActiveContainerItemState(map, ctx.client_data, ctx.brushes);
        }
        return;
      }
    } else {
      const Domain::Tile *tile = map.getTile(target_.pos);
      const Domain::Item *item =
          tile ? PropertyPlanner::findItemByInstanceId(*tile, target_.instance_id) : nullptr;
      if (!item) {
        if (ctx.show_notifications) showWarning("Target entity no longer exists on the map.", 2500);
        cancel(ctx.window, ctx.confirm_dialog, ctx.find_item_dialog);
        return;
      }
      validation_ = PropertyValidator::validateItemEdit(
          map, tile, *item, active_item_caps_, item_edit_, val_opts);
    }
  } else if (target_.kind == PropertyTargetKind::Creature) {
    validation_ = PropertyValidator::validateCreatureEdit(creature_edit_);
  } else if (target_.kind == PropertyTargetKind::Spawn) {
    validation_ = PropertyValidator::validateSpawnEdit(spawn_edit_, ctx.max_spawn_radius);
  }

  if (validation_.hasErrors()) return;
  for (const auto &issue : validation_.issues) {
    if (issue.isWarning()) pending_warnings_.push_back(issue);
  }
  validation_.issues.clear();
  if (!pending_warnings_.empty()) {
    showCurrentWarning(ctx.confirm_dialog ? *ctx.confirm_dialog : fallback_confirm_);
    return;
  }
  commitToMap(ctx);
}

void EntityPropertiesController::showCurrentWarning(UI::ConfirmationDialog &dlg) {
  if (pending_warning_index_ >= pending_warnings_.size()) return;
  const auto &issue = pending_warnings_[pending_warning_index_];
  const bool supports_jump =
      issue.conflict_pos.has_value() &&
      (issue.warning_kind == PropertyValidationIssue::WarningKind::DuplicateUniqueId ||
       issue.warning_kind == PropertyValidationIssue::WarningKind::DuplicateDoorId);
  const std::string extra =
      supports_jump ? std::string("Go To Conflict") : std::string{};
  dlg.show(issue.title, issue.message, issue.confirm_label, false, issue.cancel_label, extra);
}

void EntityPropertiesController::requestSwitchTarget(
    const PropertyTarget &next, const ProcessContext &ctx) {
  if (!open_ || !next.isValid() || !ctx.document || !ctx.document->getMap()) {
    return;
  }
  const Domain::ChunkedMap &map = *ctx.document->getMap();
  bool has_unsaved = false;
  if (target_.kind == PropertyTargetKind::Spawn) {
    const auto plan =
        PropertyPlanner::planSpawnEdit(map, target_, spawn_edit_, ctx.max_spawn_radius);
    const bool has_errors =
        PropertyValidator::validateSpawnEdit(spawn_edit_, ctx.max_spawn_radius)
            .hasErrors();
    has_unsaved = plan.has_changes || has_errors;
  }
  if (!has_unsaved) {
    openSwitchTarget(next, ctx);
    return;
  }
  pending_switch_target_ = next;
  UI::ConfirmationDialog &confirm_dlg =
      ctx.confirm_dialog ? *ctx.confirm_dialog : fallback_confirm_;
  confirm_dlg.show(
      "Unsaved Spawn Changes",
      "Spawn Properties has unsaved changes. Save before opening Creature Properties?",
      "Save & Open", false, "Cancel", "Discard & Open");
}

void EntityPropertiesController::openSwitchTarget(const PropertyTarget &next,
                                                  const ProcessContext &ctx) {
  if (!ctx.document || !ctx.document->getMap() || !ctx.window) {
    cancel(ctx.window, ctx.confirm_dialog, ctx.find_item_dialog);
    return;
  }
  const OpenContext open_ctx{
      .window = ctx.window,
      .confirm_dialog = ctx.confirm_dialog,
      .find_item_dialog = ctx.find_item_dialog,
      .map = ctx.document->getMap(),
      .client_data = ctx.client_data,
      .brushes = ctx.brushes,
      .uniqueness_index = ctx.uniqueness_index,
      .session_id = session_id_,
      .map_mutation_epoch = ctx.document->getMapMutationEpoch(),
      .show_notifications = ctx.show_notifications,
  };
  if (!openForTarget(next, open_ctx)) {
    if (ctx.show_notifications) {
      showWarning("Target entity no longer exists on the map.", 2500);
    }
    cancel(ctx.window, ctx.confirm_dialog, ctx.find_item_dialog);
  }
}

void EntityPropertiesController::processConfirmationDialog(
    UI::ConfirmationDialog &dlg, const ProcessContext &ctx) {
  const auto res = dlg.render();
  if (res == UI::ConfirmationDialog::Result::None) return;

  if (pending_switch_target_.has_value()) {
    const PropertyTarget switch_target =
        *std::exchange(pending_switch_target_, std::nullopt);
    if (res == UI::ConfirmationDialog::Result::Confirmed) {
      if (!ctx.document || !ctx.history || !ctx.document->getMap()) {
        cancel(ctx.window, ctx.confirm_dialog, ctx.find_item_dialog);
        return;
      }
      validation_ =
          PropertyValidator::validateSpawnEdit(spawn_edit_, ctx.max_spawn_radius);
      if (validation_.hasErrors()) {
        return;
      }
      Domain::ChunkedMap &map = *ctx.document->getMap();
      const auto apply_res = PropertyApplier::applySpawnEdit(
          *ctx.document, *ctx.history,
          PropertyPlanner::planSpawnEdit(map, target_, spawn_edit_,
                                         ctx.max_spawn_radius));
      if (apply_res.applied && ctx.uniqueness_index &&
          ctx.uniqueness_index->isBuilt() &&
          !apply_res.mutated_positions.empty()) {
        ctx.uniqueness_index->onTilesMutated(map, apply_res.mutated_positions);
      }
      if (ctx.show_notifications && apply_res.applied) {
        showSuccess("Spawn properties updated.", 2000);
      }
      openSwitchTarget(switch_target, ctx);
    } else if (res == UI::ConfirmationDialog::Result::ExtraAction) {
      openSwitchTarget(switch_target, ctx);
    }
    return;
  }

  if (!hasPendingWarning()) return;

  const PropertyValidationIssue current = pending_warnings_[pending_warning_index_];
  if (res == UI::ConfirmationDialog::Result::Confirmed) {
    if (++pending_warning_index_ < pending_warnings_.size()) showCurrentWarning(dlg);
    else { pending_warnings_.clear(); pending_warning_index_ = 0u; commitToMap(ctx); }
    return;
  }
  pending_warnings_.clear();
  pending_warning_index_ = 0u;
  if (res == UI::ConfirmationDialog::Result::ExtraAction &&
      current.conflict_pos.has_value() && ctx.on_jump_to_pos) {
    ctx.on_jump_to_pos(*current.conflict_pos);
  }
}

void EntityPropertiesController::commitToMap(const ProcessContext &ctx) {
  if (!open_ || !ctx.document || !ctx.history || !ctx.document->getMap()) {
    cancel(ctx.window, ctx.confirm_dialog, ctx.find_item_dialog);
    return;
  }

  Domain::ChunkedMap &map = *ctx.document->getMap();
  PropertyApplyResult apply_res{};
  const char *success_msg = "Properties updated.";

  if (target_.kind == PropertyTargetKind::Item) {
    if (container_session_.isOpen()) {
      apply_res = PropertyApplier::applyContainerSessionCommit(
          *ctx.document, *ctx.history, container_session_);
      success_msg = "Container properties updated.";
    } else {
      apply_res = PropertyApplier::applyItemEdit(
          *ctx.document, *ctx.history,
          PropertyPlanner::planItemEdit(map, target_, active_item_caps_,
                                        item_edit_,
                                        resolveStore(ctx.client_data)));
      success_msg = "Item properties updated.";
    }
  } else if (target_.kind == PropertyTargetKind::Creature) {
    apply_res = PropertyApplier::applyCreatureEdit(
        *ctx.document, *ctx.history,
        PropertyPlanner::planCreatureEdit(map, target_, creature_edit_));
    success_msg = "Creature properties updated.";
  } else if (target_.kind == PropertyTargetKind::Spawn) {
    apply_res = PropertyApplier::applySpawnEdit(
        *ctx.document, *ctx.history,
        PropertyPlanner::planSpawnEdit(map, target_, spawn_edit_, ctx.max_spawn_radius));
    success_msg = "Spawn properties updated.";
  }

  if (apply_res.applied && ctx.uniqueness_index &&
      ctx.uniqueness_index->isBuilt() && !apply_res.mutated_positions.empty()) {
    ctx.uniqueness_index->onTilesMutated(map, apply_res.mutated_positions);
  }
  if (ctx.show_notifications) {
    if (apply_res.target_missing) showWarning("Target entity no longer exists on the map.", 2500);
    else if (apply_res.applied) showSuccess(success_msg, 2000);
  }
  cancel(ctx.window, ctx.confirm_dialog, ctx.find_item_dialog);
}

} // namespace MapEditor::Presentation
