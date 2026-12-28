#include "Presentation/Dialogs/EntityPropertyEditModel.h"

#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/PropertyApplier.h"
#include "Services/Properties/PropertyCapabilityResolver.h"
#include "Services/Properties/PropertyPlanner.h"
#include <format>
#include <utility>

namespace MapEditor::Presentation {

namespace {

using namespace Services::Properties;
using ContainerSessionActions::resolveItemStore;

[[nodiscard]] ItemPropertyCapabilities
resolveCaps(const Domain::Item &item, const Domain::Tile *tile,
            const Domain::ChunkedMap &map, const Services::ClientDataService *cd,
            const Brushes::BrushRegistry *brushes) {
  return PropertyCapabilityResolver::resolveItemCapabilities(
      item, tile, resolveItemStore(cd), map, brushes);
}

} // namespace

std::string_view
EntityPropertyEditModel::labelForKind(PropertyTargetKind kind) noexcept {
  switch (kind) {
  case PropertyTargetKind::Spawn:
    return "Spawn Properties";
  case PropertyTargetKind::Creature:
    return "Creature Properties";
  case PropertyTargetKind::Item:
    return "Item Properties";
  case PropertyTargetKind::None:
  default:
    return "Properties";
  }
}

std::string_view EntityPropertyEditModel::displayEntityLabel() const noexcept {
  return window_title_.empty() ? labelForKind(target_.kind)
                               : std::string_view(window_title_);
}

void EntityPropertyEditModel::reset() noexcept {
  container_session_.close();
  validation_.issues.clear();
  target_ = {};
  root_caps_ = active_item_caps_ = {};
  item_edit_ = {};
  creature_edit_ = {};
  spawn_edit_ = {};
  window_title_.clear();
  active_item_subtitle_.clear();
  has_user_edits_ = false;
}

bool EntityPropertyEditModel::loadTarget(
    const PropertyTarget &target, const Domain::ChunkedMap &map,
    const Services::ClientDataService *client_data,
    const Brushes::BrushRegistry *brushes) {
  reset();
  const Domain::Tile *tile = map.getTile(target.pos);
  if (!tile || !target.isValid()) return false;

  PropertyTarget effective_target = target;
  if (target.kind == PropertyTargetKind::Item) {
    if (!ContainerSessionActions::openSessionForTarget(
            container_session_, map, *tile, target, client_data, brushes,
            effective_target, root_caps_)) {
      return false;
    }
    window_title_ = std::string(
        PropertyCapabilityResolver::resolveModalDisplayTitle(root_caps_));
    if (container_session_.isOpen()) {
      syncActiveContainerItemState(map, client_data, brushes);
    } else {
      const Domain::Item *item =
          PropertyPlanner::findItemByInstanceId(*tile, target.instance_id);
      if (!item) return false;
      active_item_caps_ = root_caps_;
      item_edit_ = PropertyPlanner::readItemProperties(*item);
      active_item_subtitle_ = std::format(
          "Pos: {}, {}, {}", target.pos.x, target.pos.y, target.pos.z);
    }
  } else if (target.kind == PropertyTargetKind::Creature) {
    const Domain::Creature *creature =
        tile->findCreatureByInstanceId(target.instance_id);
    if (!creature) {
      return false;
    }
    creature_edit_ = PropertyPlanner::readCreatureProperties(*creature);
    window_title_ = creature->is_npc ? "NPC Properties" : "Creature Properties";
  } else if (target.kind == PropertyTargetKind::Spawn) {
    const Domain::Spawn *spawn = tile->getSpawn();
    if (!spawn || spawn->getInstanceId() != target.instance_id) return false;
    spawn_edit_ = PropertyPlanner::readSpawnProperties(map, *spawn);
    window_title_ = "Spawn Properties";
  } else {
    return false;
  }

  target_ = effective_target;
  has_user_edits_ = false;
  return true;
}

void EntityPropertyEditModel::syncActiveContainerItemState(
    const Domain::ChunkedMap &map, const Services::ClientDataService *cd,
    const Brushes::BrushRegistry *brushes) {
  const Domain::Item *active = container_session_.getActiveItem();
  if (!active) return;
  const Domain::Tile *tile = map.getTile(container_session_.getTilePosition());
  active_item_caps_ = resolveCaps(*active, tile, map, cd, brushes);
  item_edit_ = PropertyPlanner::readItemProperties(*active);
  active_item_subtitle_ = ContainerSessionActions::formatItemSubtitle(
      container_session_, container_session_.getActiveItemPath(), cd);
}

void EntityPropertyEditModel::refreshAfterContainerPick(
    const Domain::ChunkedMap *map, const Services::ClientDataService *cd,
    const Brushes::BrushRegistry *brushes) {
  has_user_edits_ = true;
  if (!map) return;
  if (const Domain::Item *active = container_session_.getActiveItem()) {
    const Domain::Tile *tile = map->getTile(container_session_.getTilePosition());
    active_item_caps_ = resolveCaps(*active, tile, *map, cd, brushes);
    active_item_subtitle_ = ContainerSessionActions::formatItemSubtitle(
        container_session_, container_session_.getActiveItemPath(), cd);
  }
}

void EntityPropertyEditModel::reloadContainerFromMap(
    const Domain::ChunkedMap &map, const Services::ClientDataService *cd,
    const Brushes::BrushRegistry *brushes) {
  if (!ContainerSessionActions::reloadSessionPreservingSelection(
          container_session_, map, target_, cd)) {
    return;
  }
  syncActiveContainerItemState(map, cd, brushes);
  has_user_edits_ = false;
  validation_.issues.clear();
}

void EntityPropertyEditModel::syncLiveNonContainer(
    const Domain::ChunkedMap &map, const Services::ClientDataService *cd,
    const Brushes::BrushRegistry *brushes) {
  const Domain::Tile *tile = map.getTile(target_.pos);
  if (target_.kind == PropertyTargetKind::Item) {
    if (container_session_.isOpen()) {
      if (const Domain::Item *active = container_session_.getActiveItem()) {
        active_item_caps_ = resolveCaps(*active, tile, map, cd, brushes);
      }
    } else if (const Domain::Item *live = PropertyPlanner::findItemByInstanceId(
                   map, target_.pos, target_.instance_id)) {
      active_item_caps_ = resolveCaps(*live, tile, map, cd, brushes);
      if (!has_user_edits_) {
        item_edit_ = PropertyPlanner::readItemProperties(*live);
      }
    }
  } else if (!has_user_edits_ && tile) {
    if (target_.kind == PropertyTargetKind::Creature) {
      if (const Domain::Creature *cr =
              tile->findCreatureByInstanceId(target_.instance_id)) {
        creature_edit_ = PropertyPlanner::readCreatureProperties(*cr);
      }
    } else if (target_.kind == PropertyTargetKind::Spawn && tile->getSpawn()) {
      spawn_edit_ = PropertyPlanner::readSpawnProperties(map, *tile->getSpawn());
    }
  }
}

void EntityPropertyEditModel::populateRenderContext(
    const Domain::ChunkedMap &map,
    UI::EntityPropertiesWindow::RenderContext &out) {
  const Domain::Tile *tile = map.getTile(target_.pos);
  out.kind = target_.kind;
  out.map = &map;
  out.tile_pos = target_.pos;
  out.item = (target_.kind == PropertyTargetKind::Item)
                 ? (container_session_.isOpen()
                        ? container_session_.getActiveItem()
                        : PropertyPlanner::findItemByInstanceId(
                              map, target_.pos, target_.instance_id))
                 : nullptr;
  out.item_edit = &item_edit_;
  out.item_caps = &active_item_caps_;
  out.creature = (target_.kind == PropertyTargetKind::Creature && tile)
                     ? tile->findCreatureByInstanceId(target_.instance_id)
                     : nullptr;
  out.creature_edit = &creature_edit_;
  out.spawn = (target_.kind == PropertyTargetKind::Spawn && tile)
                  ? tile->getSpawn()
                  : nullptr;
  out.spawn_edit = &spawn_edit_;
  out.container_session =
      container_session_.isOpen() ? &container_session_ : nullptr;
  out.window_title_override = window_title_;
  out.item_header_subtitle = active_item_subtitle_;
  out.validation = validation_.issues.empty() ? nullptr : &validation_;
}

bool EntityPropertyEditModel::hasUnsavedChanges(const Context &ctx) const {
  if (!ctx.map || !target_.isValid()) return false;
  const Domain::ChunkedMap &map = *ctx.map;
  if (target_.kind == PropertyTargetKind::Item) {
    if (container_session_.isOpen()) {
      if (container_session_.hasWorkingTreeChanges()) return true;
      if (!has_user_edits_) return false;
      const ContainerSessionActions::ContainerActionContext act_ctx{
          &map, ctx.client_data, ctx.brushes, ctx.validation_options,
          ctx.show_notifications};
      return ContainerSessionActions::hasActiveItemBufferChanges(
          container_session_, active_item_caps_, item_edit_, act_ctx);
    }
    if (!has_user_edits_) return false;
    const Domain::Tile *tile = map.getTile(target_.pos);
    const Domain::Item *live =
        tile ? PropertyPlanner::findItemByInstanceId(*tile, target_.instance_id)
             : nullptr;
    if (!live) return false;
    return PropertyPlanner::planItemEdit(map, target_, active_item_caps_,
                                         item_edit_,
                                         resolveItemStore(ctx.client_data))
               .has_changes ||
           PropertyValidator::validateItemEdit(
               map, tile, *live, active_item_caps_, item_edit_,
               ctx.validation_options)
               .hasErrors();
  }
  if (!has_user_edits_) return false;
  if (target_.kind == PropertyTargetKind::Creature) {
    return PropertyPlanner::planCreatureEdit(map, target_, creature_edit_)
               .has_changes ||
           PropertyValidator::validateCreatureEdit(creature_edit_).hasErrors();
  }
  if (target_.kind == PropertyTargetKind::Spawn) {
    return PropertyPlanner::planSpawnEdit(map, target_, spawn_edit_,
                                          ctx.max_spawn_radius)
               .has_changes ||
           PropertyValidator::validateSpawnEdit(spawn_edit_,
                                                ctx.max_spawn_radius)
               .hasErrors();
  }
  return false;
}

EntityPropertyEditModel::ValidateOutcome
EntityPropertyEditModel::validateForCommit(const Context &ctx) {
  validation_.issues.clear();
  if (!ctx.map) return {.target_missing = true};
  const Domain::ChunkedMap &map = *ctx.map;

  if (target_.kind == PropertyTargetKind::Item) {
    if (container_session_.isOpen()) {
      const ContainerSessionActions::ContainerActionContext act_ctx{
          &map, ctx.client_data, ctx.brushes, ctx.validation_options,
          ctx.show_notifications};
      if (!ContainerSessionActions::flushActiveItemEdit(
              container_session_, active_item_caps_, item_edit_, act_ctx,
              validation_)) {
        return {.has_errors = true};
      }
      auto tree_val = ContainerSessionActions::validateContainerTree(
          container_session_, act_ctx);
      validation_ = std::move(tree_val.validation);
      if (validation_.hasErrors()) {
        if (tree_val.first_error_path.has_value() &&
            container_session_.selectActiveItem(*tree_val.first_error_path)) {
          syncActiveContainerItemState(map, ctx.client_data, ctx.brushes);
        }
        return {.has_errors = true};
      }
    } else {
      const Domain::Tile *tile = map.getTile(target_.pos);
      const Domain::Item *item =
          tile ? PropertyPlanner::findItemByInstanceId(*tile, target_.instance_id)
               : nullptr;
      if (!item) return {.target_missing = true};
      validation_ = PropertyValidator::validateItemEdit(
          map, tile, *item, active_item_caps_, item_edit_,
          ctx.validation_options);
    }
  } else if (target_.kind == PropertyTargetKind::Creature) {
    validation_ = PropertyValidator::validateCreatureEdit(creature_edit_);
  } else if (target_.kind == PropertyTargetKind::Spawn) {
    validation_ =
        PropertyValidator::validateSpawnEdit(spawn_edit_, ctx.max_spawn_radius);
  }

  return {.has_errors = validation_.hasErrors()};
}

EntityPropertyEditModel::CommitOutcome EntityPropertyEditModel::commitToMap(
    Core::IMapDocumentView &document, Core::ISessionHistoryView &history,
    const Services::ClientDataService *client_data, int32_t max_spawn_radius) {
  CommitOutcome out{};
  Domain::ChunkedMap *map = document.getMap();
  if (!map) return out;

  if (target_.kind == PropertyTargetKind::Item) {
    if (container_session_.isOpen()) {
      out.apply_result = PropertyApplier::applyContainerSessionCommit(
          document, history, container_session_);
      out.success_message = "Container properties updated.";
    } else {
      out.apply_result = PropertyApplier::applyItemEdit(
          document, history,
          PropertyPlanner::planItemEdit(*map, target_, active_item_caps_,
                                        item_edit_,
                                        resolveItemStore(client_data)));
      out.success_message = "Item properties updated.";
    }
  } else if (target_.kind == PropertyTargetKind::Creature) {
    out.apply_result = PropertyApplier::applyCreatureEdit(
        document, history,
        PropertyPlanner::planCreatureEdit(*map, target_, creature_edit_));
    out.success_message = "Creature properties updated.";
  } else if (target_.kind == PropertyTargetKind::Spawn) {
    out.apply_result = PropertyApplier::applySpawnEdit(
        document, history,
        PropertyPlanner::planSpawnEdit(*map, target_, spawn_edit_,
                                       max_spawn_radius));
    out.success_message = "Spawn properties updated.";
  }
  return out;
}

} // namespace MapEditor::Presentation
