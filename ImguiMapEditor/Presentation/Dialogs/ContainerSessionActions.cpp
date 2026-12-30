#include "Presentation/Dialogs/ContainerSessionActions.h"

#include "Core/Feedback/FeedbackHelpers.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/PropertyCapabilityResolver.h"
#include "Services/Properties/PropertyPlanner.h"
#include <algorithm>
#include <format>
#include <unordered_set>

namespace MapEditor::Presentation::ContainerSessionActions {

namespace {

using Services::Properties::ContainerEditSession;
using Services::Properties::ContainerPath;
using Services::Properties::ItemPropertyCapabilities;
using Services::Properties::ItemPropertyEdit;
using Services::Properties::PropertyCapabilityResolver::resolveItemCapabilities;
using Services::Properties::PropertyPlanner::readItemProperties;
using Services::Properties::PropertyValidationIssue;
using Services::Properties::ValidationResult;
using UI::Properties::ContainerGridActionKind;

[[nodiscard]] std::string
formatItemDisplayName(const Domain::Item &item,
                      const Services::ClientDataService *client_data) {
  const Domain::ItemType *type = item.getType();
  if (!type && client_data) {
    type = client_data->getItemTypeByServerId(item.getServerId());
  }
  return (type && !type->name.empty())
             ? type->name
             : std::format("Item #{}", item.getServerId());
}

[[nodiscard]] ContainerPath appendSlot(const ContainerPath &parent,
                                       size_t slot_idx) {
  ContainerPath child = parent;
  child.push_back(slot_idx);
  return child;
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

void validateNodeRecursive(const Domain::Item &item, const ContainerPath &path,
                           const Domain::ChunkedMap &map,
                           const Domain::Tile *tile,
                           const Domain::ItemDefinitionStore *store,
                           const ContainerActionContext &ctx,
                           std::unordered_set<uint16_t> &seen_tree_uids,
                           ContainerTreeValidationResult &out) {
  const ItemPropertyCapabilities caps =
      resolveItemCapabilities(item, tile, store, map, ctx.brushes);
  const ItemPropertyEdit edit = readItemProperties(item);
  const ValidationResult node_res = Services::Properties::PropertyValidator::
      validateItemEdit(map, tile, item, caps, edit, ctx.validation_options);

  bool has_uid_warning = false;
  for (const auto &issue : node_res.issues) {
    if (issue.isError() && !out.first_error_path.has_value()) {
      out.first_error_path = path;
    }
    if (issue.warning_kind ==
        PropertyValidationIssue::WarningKind::DuplicateUniqueId) {
      has_uid_warning = true;
    }
    out.validation.issues.push_back(issue);
  }

  // Catch duplicate UIDs assigned to two distinct items within the same
  // ContainerEditSession working tree (not yet committed to ChunkedMap).
  const uint16_t uid = item.getUniqueId();
  if (uid >= Services::Properties::kMinUniqueId) {
    const bool inserted = seen_tree_uids.insert(uid).second;
    if (!inserted && !has_uid_warning) {
      const Domain::Position pos =
          tile ? tile->getPosition() : Domain::Position{};
      out.validation.issues.push_back(PropertyValidationIssue{
          .severity = PropertyValidationIssue::Severity::Warning,
          .warning_kind =
              PropertyValidationIssue::WarningKind::DuplicateUniqueId,
          .field = "unique_id",
          .title = "Duplicate Unique ID",
          .message = std::format(
              "Unique ID {} is used by another item in this container. Save anyway?",
              uid),
          .confirm_label = "Save Anyway",
          .cancel_label = "Cancel",
          .conflict_pos = pos.isValid() ? std::optional<Domain::Position>(pos)
                                        : std::nullopt,
      });
    }
  }

  if (item.isContainer()) {
    const auto &children = item.getContainerItems();
    for (size_t i = 0; i < children.size(); ++i) {
      if (children[i]) {
        validateNodeRecursive(*children[i], appendSlot(path, i), map, tile,
                              store, ctx, seen_tree_uids, out);
      }
    }
  }
}

} // namespace

const Domain::ItemDefinitionStore *
resolveItemStore(const Services::ClientDataService *client_data) noexcept {
  return client_data ? &client_data->getItemDefinitionStore() : nullptr;
}

bool openSessionForTarget(
    ContainerEditSession &session, const Domain::ChunkedMap &map,
    const Domain::Tile &tile,
    const Services::Properties::PropertyTarget &target,
    const Services::ClientDataService *client_data,
    const Brushes::BrushRegistry *brushes,
    Services::Properties::PropertyTarget &out_root_target,
    ItemPropertyCapabilities &out_root_caps) {
  const Domain::ItemDefinitionStore *store = resolveItemStore(client_data);
  if (target.isNestedContainerItem()) {
    const uint64_t root_id = target.container_path.front();
    const Domain::Item *root_item =
        Services::Properties::PropertyPlanner::findItemByInstanceId(tile,
                                                                    root_id);
    ContainerPath child_slot_path;
    if (!root_item ||
        !findSlotPathByInstanceId(root_item, target.instance_id,
                                  child_slot_path) ||
        child_slot_path.empty()) {
      return false;
    }
    out_root_caps =
        resolveItemCapabilities(*root_item, &tile, store, map, brushes);
    out_root_target = Services::Properties::PropertyTarget{
        .kind = Services::Properties::PropertyTargetKind::Item,
        .pos = target.pos,
        .instance_id = root_id,
    };
    if (!session.open(map, out_root_target, store)) {
      return false;
    }
    ContainerPath ancestor;
    for (size_t d = 0u; d + 1u < child_slot_path.size(); ++d) {
      ancestor.push_back(child_slot_path[d]);
      (void)session.openNestedContainer(ancestor, store);
    }
    if (const Domain::Item *child = session.getItemAt(child_slot_path);
        child && ContainerEditSession::isItemContainer(*child, store)) {
      (void)session.openNestedContainer(child_slot_path, store);
    }
    (void)session.selectActiveItem(child_slot_path);
    return true;
  }

  const Domain::Item *item =
      Services::Properties::PropertyPlanner::findItemByInstanceId(
          tile, target.instance_id);
  if (!item) return false;
  out_root_caps = resolveItemCapabilities(*item, &tile, store, map, brushes);
  out_root_target = target;
  return !out_root_caps.is_container || session.open(map, target, store);
}

bool reloadSessionPreservingSelection(
    ContainerEditSession &session, const Domain::ChunkedMap &map,
    const Services::Properties::PropertyTarget &root_target,
    const Services::ClientDataService *client_data) {
  const ContainerPath prev_path = session.getActiveItemPath();
  if (!session.open(map, root_target, resolveItemStore(client_data))) {
    return false;
  }
  if (!prev_path.empty() && session.getItemAt(prev_path) != nullptr) {
    (void)session.selectActiveItem(prev_path);
  }
  return true;
}

bool hasActiveItemBufferChanges(const ContainerEditSession &session,
                                const ItemPropertyCapabilities &active_caps,
                                const ItemPropertyEdit &active_edit,
                                const ContainerActionContext &ctx) {
  if (!session.isOpen() || !ctx.map) return false;
  const Domain::Item *active = session.getActiveItem();
  if (!active) return false;
  const Domain::ItemDefinitionStore *store = resolveItemStore(ctx.client_data);
  if (Services::Properties::PropertyPlanner::planItemEditForItem(
          *active, active_caps, active_edit, ctx.map->getWidth(),
          ctx.map->getHeight(), store)
          .has_changes) {
    return true;
  }
  const Domain::Tile *tile = ctx.map->getTile(session.getTilePosition());
  Services::Properties::ItemValidationOptions opts = ctx.validation_options;
  opts.excluded_uid_instance_ids = session.collectOriginalInstanceIds();
  return Services::Properties::PropertyValidator::validateItemEdit(
             *ctx.map, tile, *active, active_caps, active_edit, opts)
      .hasErrors();
}

std::string formatItemSubtitle(const ContainerEditSession &session,
                               const ContainerPath &item_path,
                               const Services::ClientDataService *client_data) {
  if (item_path.empty()) {
    const Domain::Position &pos = session.getTilePosition();
    return std::format("Pos: {}, {}, {}", pos.x, pos.y, pos.z);
  }
  const ContainerPath parent_path(item_path.begin(), item_path.end() - 1);
  const Domain::Item *parent = session.getItemAt(parent_path);
  const std::string parent_name =
      parent ? formatItemDisplayName(*parent, client_data)
             : std::string("Container");
  return std::format("Inside: {} (Slot {})", parent_name,
                     item_path.back() + 1u);
}

bool flushActiveItemEdit(ContainerEditSession &session,
                         const ItemPropertyCapabilities &active_caps,
                         const ItemPropertyEdit &active_edit,
                         const ContainerActionContext &ctx,
                         ValidationResult &out_validation) {
  if (!session.isOpen() || !ctx.map) {
    return false;
  }
  const Domain::Item *active_item = session.getActiveItem();
  if (!active_item) {
    return false;
  }
  const Domain::Tile *tile = ctx.map->getTile(session.getTilePosition());
  Services::Properties::ItemValidationOptions val_opts = ctx.validation_options;
  val_opts.excluded_uid_instance_ids = session.collectOriginalInstanceIds();
  const ValidationResult val = Services::Properties::PropertyValidator::
      validateItemEdit(*ctx.map, tile, *active_item, active_caps, active_edit,
                       val_opts);
  if (val.hasErrors()) {
    out_validation = val;
    return false;
  }
  out_validation.issues.clear();
  (void)session.applyEditToItem(session.getActiveItemPath(), active_caps,
                                active_edit, ctx.map->getWidth(),
                                ctx.map->getHeight(),
                                resolveItemStore(ctx.client_data));
  return true;
}

ContainerActionOutcome applyGridAction(
    ContainerEditSession &session,
    const UI::Properties::ContainerGridAction &action,
    const ItemPropertyCapabilities &active_caps,
    const ItemPropertyEdit &active_edit, const ContainerActionContext &ctx,
    ValidationResult &out_validation) {
  ContainerActionOutcome outcome{};
  if (!session.isOpen() || !action.hasAction()) {
    return outcome;
  }

  const auto &open_containers = session.getOpenContainers();
  if (action.panel_index >= open_containers.size()) {
    return outcome;
  }

  const ContainerPath panel_path = open_containers[action.panel_index];
  const Domain::ItemDefinitionStore *store = resolveItemStore(ctx.client_data);
  const ContainerPath active_before = session.getActiveItemPath();

  auto tryFlushActive = [&]() -> bool {
    if (!flushActiveItemEdit(session, active_caps, active_edit, ctx,
                             out_validation)) {
      outcome.blocked_by_validation = true;
      return false;
    }
    return true;
  };

  switch (action.kind) {
  case ContainerGridActionKind::None:
    break;

  case ContainerGridActionKind::FocusContainer:
    if (panel_path == active_before) {
      break;
    }
    if (!tryFlushActive()) {
      return outcome;
    }
    if (session.selectActiveItem(panel_path)) {
      outcome.selection_changed = true;
    }
    break;

  case ContainerGridActionKind::CloseContainerPanel:
    if (!tryFlushActive()) {
      return outcome;
    }
    if (session.closeNestedContainer(panel_path)) {
      outcome.selection_changed = (session.getActiveItemPath() != active_before);
    }
    break;

  case ContainerGridActionKind::CopyContents: {
    if (!tryFlushActive()) {
      return outcome;
    }
    const size_t copied = session.copyContents(panel_path);
    if (copied > 0u) {
      Core::UserFeedback::postStatusOrLog(
          ctx.feedback, Core::UserFeedback::Severity::Info, "Container",
          std::format("Copied {} item(s) from container.", copied),
          ctx.show_notifications);
    }
    break;
  }

  case ContainerGridActionKind::PasteContents: {
    if (!tryFlushActive()) {
      return outcome;
    }
    size_t rejected_non_pickupable = 0u;
    const size_t pasted =
        session.pasteContents(panel_path, store, &rejected_non_pickupable);
    if (pasted > 0u) {
      outcome.mutated_working_tree = true;
      if (rejected_non_pickupable > 0u) {
        Core::UserFeedback::postStatusOrLog(
            ctx.feedback, Core::UserFeedback::Severity::Warning, "Container",
            "Only pickupable items can be placed inside a container.",
            ctx.show_notifications);
      } else {
        Core::UserFeedback::postStatusOrLog(
            ctx.feedback, Core::UserFeedback::Severity::Info, "Container",
            std::format("Pasted {} item(s) into container.", pasted),
            ctx.show_notifications);
      }
    } else if (rejected_non_pickupable > 0u) {
      Core::UserFeedback::postStatusOrLog(
          ctx.feedback, Core::UserFeedback::Severity::Warning, "Container",
          "Only pickupable items can be placed inside a container.",
          ctx.show_notifications);
    } else {
      Core::UserFeedback::postStatusOrLog(
          ctx.feedback, Core::UserFeedback::Severity::Warning, "Container",
          "Container is full.", ctx.show_notifications);
    }
    break;
  }

  case ContainerGridActionKind::SelectSlot:
  case ContainerGridActionKind::EditSlot: {
    const ContainerPath child_path = appendSlot(panel_path, action.slot_index);
    if (child_path == active_before) {
      break;
    }
    if (!tryFlushActive()) {
      return outcome;
    }
    if (session.selectActiveItem(child_path)) {
      outcome.selection_changed = true;
    }
    break;
  }

  case ContainerGridActionKind::OpenContainerSlot: {
    const ContainerPath child_path = appendSlot(panel_path, action.slot_index);
    if (child_path != active_before && !tryFlushActive()) {
      return outcome;
    }
    (void)session.openNestedContainer(child_path, store);
    if (session.selectActiveItem(child_path)) {
      outcome.selection_changed = (session.getActiveItemPath() != active_before);
    }
    break;
  }

  case ContainerGridActionKind::AddAtSlot: {
    if (!tryFlushActive()) {
      return outcome;
    }
    outcome.open_item_picker = PendingItemPickRequest{
        .container_path = panel_path,
        .insert_index = static_cast<size_t>(action.slot_index),
    };
    break;
  }

  case ContainerGridActionKind::RemoveSlot: {
    const ContainerPath removed_path = appendSlot(panel_path, action.slot_index);
    if (!ContainerEditSession::isAncestorOrEqual(removed_path, active_before) &&
        !tryFlushActive()) {
      return outcome;
    }
    if (session.removeItem(panel_path, static_cast<size_t>(action.slot_index))) {
      outcome.mutated_working_tree = true;
      outcome.selection_changed = true;
      out_validation.issues.clear();
    }
    break;
  }

  case ContainerGridActionKind::MoveSlot: {
    if (action.src_panel_index >= open_containers.size()) {
      break;
    }
    if (!tryFlushActive()) {
      return outcome;
    }
    const ContainerPath src_path = open_containers[action.src_panel_index];
    if (session.moveItem(src_path, static_cast<size_t>(action.src_slot_index),
                         panel_path, static_cast<size_t>(action.slot_index),
                         store)) {
      outcome.mutated_working_tree = true;
      outcome.selection_changed = true;
    } else {
      Core::UserFeedback::postStatusOrLog(
          ctx.feedback, Core::UserFeedback::Severity::Warning, "Container",
          "Cannot move item into that container slot.", ctx.show_notifications);
    }
    break;
  }

  case ContainerGridActionKind::DropIntoContainerSlot: {
    if (action.src_panel_index >= open_containers.size()) {
      break;
    }
    if (!tryFlushActive()) {
      return outcome;
    }
    const ContainerPath src_path = open_containers[action.src_panel_index];
    const ContainerPath dst_container_path =
        appendSlot(panel_path, static_cast<size_t>(action.slot_index));
    const Domain::Item *dst_cont = session.getItemAt(dst_container_path);
    const size_t append_idx =
        dst_cont ? dst_cont->getContainerItems().size() : 0u;
    if (session.moveItem(src_path, static_cast<size_t>(action.src_slot_index),
                         dst_container_path, append_idx, store)) {
      outcome.mutated_working_tree = true;
      outcome.selection_changed = true;
    } else {
      Core::UserFeedback::postStatusOrLog(
          ctx.feedback, Core::UserFeedback::Severity::Warning, "Container",
          "Cannot move item into that container.", ctx.show_notifications);
    }
    break;
  }
  }

  return outcome;
}

ContainerTreeValidationResult validateContainerTree(
    const ContainerEditSession &session, const ContainerActionContext &ctx) {
  ContainerTreeValidationResult res{};
  if (!session.isOpen() || !ctx.map) {
    return res;
  }
  const Domain::Item *root = session.getWorkingRoot();
  if (!root) {
    return res;
  }
  const Domain::Tile *tile = ctx.map->getTile(session.getTilePosition());
  const Domain::ItemDefinitionStore *store = resolveItemStore(ctx.client_data);
  ContainerActionContext tree_ctx = ctx;
  tree_ctx.validation_options.excluded_uid_instance_ids =
      session.collectOriginalInstanceIds();
  std::unordered_set<uint16_t> seen_tree_uids;
  validateNodeRecursive(*root, ContainerPath{}, *ctx.map, tile, store, tree_ctx,
                        seen_tree_uids, res);
  return res;
}

} // namespace MapEditor::Presentation::ContainerSessionActions
