#include "Presentation/Dialogs/ContainerSessionActions.h"

#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Presentation/NotificationHelper.h"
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

[[nodiscard]] const Domain::ItemDefinitionStore *
resolveStore(const Services::ClientDataService *client_data) noexcept {
  return client_data ? &client_data->getItemDefinitionStore() : nullptr;
}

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

[[nodiscard]] bool isAncestorOrEqual(const ContainerPath &prefix,
                                     const ContainerPath &path) noexcept {
  return prefix.size() <= path.size() &&
         std::equal(prefix.begin(), prefix.end(), path.begin());
}

[[nodiscard]] ContainerPath appendSlot(const ContainerPath &parent,
                                       size_t slot_idx) {
  ContainerPath child = parent;
  child.push_back(slot_idx);
  return child;
}

void validateNodeRecursive(const Domain::Item &item, const ContainerPath &path,
                           const Domain::ChunkedMap &map,
                           const Domain::Tile *tile,
                           const Domain::ItemDefinitionStore *store,
                           const ContainerActionContext &ctx,
                           std::unordered_set<uint16_t> &seen_tree_uids,
                           ContainerTreeValidationResult &out) {
  const ItemPropertyCapabilities caps = resolveItemCapabilities(
      item, tile, store, map.getVersion(), ctx.brushes);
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
  const ValidationResult val = Services::Properties::PropertyValidator::
      validateItemEdit(*ctx.map, tile, *active_item, active_caps, active_edit,
                       ctx.validation_options);
  if (val.hasErrors()) {
    out_validation = val;
    return false;
  }
  out_validation.issues.clear();
  (void)session.applyEditToItem(session.getActiveItemPath(), active_caps,
                                active_edit, ctx.map->getWidth(),
                                ctx.map->getHeight(),
                                resolveStore(ctx.client_data));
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
  const Domain::ItemDefinitionStore *store = resolveStore(ctx.client_data);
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
    if (ctx.show_notifications && copied > 0u) {
      showInfo(std::format("Copied {} item(s) from container.", copied), 2000);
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
      if (ctx.show_notifications) {
        if (rejected_non_pickupable > 0u) {
          showWarning("Only pickupable items can be placed inside a container.",
                      2500);
        } else {
          showInfo(std::format("Pasted {} item(s) into container.", pasted),
                   2000);
        }
      }
    } else if (ctx.show_notifications) {
      if (rejected_non_pickupable > 0u) {
        showWarning("Only pickupable items can be placed inside a container.",
                    2500);
      } else {
        showWarning("Container is full.", 2000);
      }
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
    if (!isAncestorOrEqual(removed_path, active_before) && !tryFlushActive()) {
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
    } else if (ctx.show_notifications) {
      showWarning("Cannot move item into that container slot.", 2000);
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
    } else if (ctx.show_notifications) {
      showWarning("Cannot move item into that container.", 2000);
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
  const Domain::ItemDefinitionStore *store = resolveStore(ctx.client_data);
  std::unordered_set<uint16_t> seen_tree_uids;
  validateNodeRecursive(*root, ContainerPath{}, *ctx.map, tile, store, ctx,
                        seen_tree_uids, res);
  return res;
}

} // namespace MapEditor::Presentation::ContainerSessionActions
