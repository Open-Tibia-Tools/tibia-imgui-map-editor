#include "Presentation/MapContextActionDispatcher.h"

#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Core/Feedback/FeedbackHelpers.h"
#include "Core/ICanvasModeService.h"
#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Core/ISessionPasteView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/BrowseFieldController.h"
#include "Presentation/Dialogs/BulkSpawnDialogController.h"
#include "Presentation/Dialogs/EntityPropertiesController.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/ClipboardService.h"
#include "Services/Properties/PropertyApplier.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/TileActionService.h"
#include "Services/Selection/SelectionService.h"
#include "Services/ViewSettings.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "UI/Map/MapPanel.h"
#include "UI/Windows/BrowseTile/BrowseTileWindow.h"
#include "UI/Windows/PaletteWindowManager.h"
#include <format>
#include <imgui.h>
#include <type_traits>
#include <variant>

namespace MapEditor::Presentation {

namespace {

using namespace MapEditor::UI::ContextActions;
using namespace MapEditor::Services::Properties;

[[nodiscard]] const Domain::ItemDefinitionStore *
resolveItemStore(const MapContextActionDispatcher::Context &ctx) noexcept {
  const auto *cd =
      ctx.client_data ? ctx.client_data
                      : (ctx.document ? ctx.document->getClientData() : nullptr);
  return cd ? &cd->getItemDefinitionStore() : nullptr;
}

[[nodiscard]] const Brushes::BrushRegistry *
resolveBrushRegistry(const MapContextActionDispatcher::Context &ctx) noexcept {
  if (ctx.brush_registry) {
    return ctx.brush_registry;
  }
  return ctx.brush_controller ? ctx.brush_controller->getBrushRegistry()
                              : nullptr;
}

bool dispatchRotateItem(const RotateItemAction &act,
                        const MapContextActionDispatcher::Context &ctx) {
  if (!ctx.document || !ctx.history || !ctx.document->getMap()) {
    return false;
  }
  Domain::ChunkedMap &map = *ctx.document->getMap();
  const PropertyTarget target{
      .kind = PropertyTargetKind::Item,
      .pos = act.pos,
      .instance_id = act.instance_id,
  };
  const auto plan =
      TileActionService::planItemRotate(map, target, resolveItemStore(ctx));
  if (plan.has_changes) {
    return TileActionService::applyItemRotate(*ctx.document, *ctx.history, plan)
        .applied;
  }
  if (ctx.brush_controller) {
    const Domain::Item *live =
        PropertyPlanner::findItemByInstanceId(map, act.pos, act.instance_id);
    if (live && ctx.brush_controller->rotateItemAt(act.pos, live)) {
      return true;
    }
  }
  return false;
}

bool dispatchRotateCreature(const RotateCreatureAction &act,
                            const MapContextActionDispatcher::Context &ctx) {
  if (!ctx.document || !ctx.history || !ctx.document->getMap()) {
    return false;
  }
  Domain::ChunkedMap &map = *ctx.document->getMap();
  const Domain::Tile *tile = map.getTile(act.pos);
  const Domain::Creature *creature = tile ? tile->getCreature() : nullptr;
  if (!creature) {
    return false;
  }
  CreaturePropertyEdit edit = PropertyPlanner::readCreatureProperties(*creature);
  edit.direction = (((edit.direction % 4) + 4) + 1) % 4;
  const PropertyTarget target{
      .kind = PropertyTargetKind::Creature,
      .pos = act.pos,
      .instance_id = creature->getInstanceId(),
  };
  const auto plan = PropertyPlanner::planCreatureEdit(map, target, edit);
  return PropertyApplier::applyCreatureEdit(*ctx.document, *ctx.history, plan)
      .applied;
}

bool dispatchSwitchDoor(const SwitchDoorAction &act,
                        const MapContextActionDispatcher::Context &ctx) {
  if (!ctx.document || !ctx.history || !ctx.document->getMap()) {
    return false;
  }
  Domain::ChunkedMap &map = *ctx.document->getMap();
  const auto *cd =
      ctx.client_data ? ctx.client_data : ctx.document->getClientData();
  const Brushes::BrushRegistry *registry = resolveBrushRegistry(ctx);
  const bool prefer_locked =
      ctx.brush_controller && ctx.brush_controller->getBrushSettingsService() &&
      ctx.brush_controller->getBrushSettingsService()->getLockDoors();

  const PropertyTarget target{
      .kind = PropertyTargetKind::Item,
      .pos = act.pos,
      .instance_id = act.instance_id,
  };
  const auto plan = TileActionService::planDoorSwitch(
      map, target, registry, cd, prefer_locked);
  const auto res = TileActionService::applyDoorSwitch(
      *ctx.document, *ctx.history, plan, ctx.brush_registry,
      resolveItemStore(ctx));
  if (!res.applied) {
    Core::UserFeedback::postStatusOrLog(
        ctx.feedback, Core::UserFeedback::Severity::Warning, "MapContext",
        "Item is not a door.", ctx.show_notifications);
  }
  return res.applied;
}

bool dispatchSelectBrush(const SelectBrushCandidateAction &act,
                         const MapContextActionDispatcher::Context &ctx) {
  if (!ctx.brush_controller || !ctx.mode_coordinator) {
    return false;
  }
  if (!ctx.mode_coordinator->selectResolvedBrush(
          act.selection, Core::BrushActivationReason::ContextMenuPick)) {
    Core::UserFeedback::postStatusOrLog(
        ctx.feedback, Core::UserFeedback::Severity::Warning, "MapContext",
        "No matching brush found for this tile.", ctx.show_notifications);
    return false;
  }

  const auto *active = ctx.brush_controller->getCurrentBrush();
  if (!active) {
    return false;
  }
  if (ctx.palette_window_manager) {
    ctx.palette_window_manager->jumpToBrush("", "", active);
  }

  std::string label;
  if ((act.selection.mode == Brushes::BrushPickMode::House ||
       act.selection.mode == Brushes::BrushPickMode::HouseExit) &&
      !act.selection.displayName.empty()) {
    label = act.selection.displayName;
  } else {
    const auto *cd =
        ctx.client_data
            ? ctx.client_data
            : (ctx.document ? ctx.document->getClientData() : nullptr);
    const auto meta = UI::resolveBrushDisplayMeta(
        active, ctx.brush_controller->getBrushRegistry(), cd);
    label = meta.displayName.empty() ? active->getName() : meta.displayName;
  }
  if (!label.empty()) {
    Core::UserFeedback::postStatusOrLog(
        ctx.feedback, Core::UserFeedback::Severity::Info, "MapContext",
        std::format("Selected brush: {}", label), ctx.show_notifications);
  }
  return true;
}

} // namespace

bool MapContextActionDispatcher::dispatch(const UI::MapContextAction &action,
                                          const Context &ctx) {
  return std::visit(
      [&](const auto &act) -> bool {
        using T = std::decay_t<decltype(act)>;
        if constexpr (std::is_same_v<T, std::monostate>) {
          return false;
        } else if constexpr (std::is_same_v<T, CutSelectionAction>) {
          if (!ctx.clipboard || !ctx.document || !ctx.history) return false;
          const size_t count = ctx.clipboard->cut(*ctx.document, *ctx.history);
          Core::UserFeedback::postStatusOrLog(
              ctx.feedback, Core::UserFeedback::Severity::Info, "MapContext",
              std::format("Cut {} tile(s).", count), ctx.show_notifications);
          return true;
        } else if constexpr (std::is_same_v<T, CopySelectionAction>) {
          if (!ctx.clipboard || !ctx.document || !ctx.history) return false;
          const size_t count = ctx.clipboard->copy(*ctx.document, *ctx.history);
          Core::UserFeedback::postStatusOrLog(
              ctx.feedback, Core::UserFeedback::Severity::Info, "MapContext",
              std::format("Copied {} tile(s).", count), ctx.show_notifications);
          return true;
        } else if constexpr (std::is_same_v<T, PasteClipboardAction>) {
          if (!ctx.clipboard || !ctx.paste) return false;
          const size_t count = ctx.clipboard->paste(*ctx.paste);
          Core::UserFeedback::postStatusOrLog(
              ctx.feedback, Core::UserFeedback::Severity::Info, "MapContext",
              std::format("Pasted {} tile(s).", count), ctx.show_notifications);
          return true;
        } else if constexpr (std::is_same_v<T, DeleteSelectionAction>) {
          if (!ctx.history) return false;
          ctx.history->deleteSelection();
          Core::UserFeedback::postStatusOrLog(
              ctx.feedback, Core::UserFeedback::Severity::Info, "MapContext",
              "Deleted selection.", ctx.show_notifications);
          return true;
        } else if constexpr (std::is_same_v<T, CopyTextAction>) {
          if (ImGui::GetCurrentContext() != nullptr) {
            ImGui::SetClipboardText(act.text.c_str());
          }
          if (!act.status_message.empty()) {
            Core::UserFeedback::postStatusOrLog(
                ctx.feedback, Core::UserFeedback::Severity::Info, "MapContext",
                act.status_message, ctx.show_notifications);
          }
          return true;
        } else if constexpr (std::is_same_v<T, FillSelectionAction>) {
          if (!ctx.brush_controller || !ctx.history ||
              ctx.history->getSelectionService().isEmpty()) {
            return false;
          }
          const auto fill = ctx.brush_controller->applyFillToSelection(
              ctx.history->getSelectionService().getPositions());
          if (fill.applied && fill.capped) {
            Core::UserFeedback::postStatusOrLog(
                ctx.feedback, Core::UserFeedback::Severity::Warning,
                "MapContext",
                std::format("{} (safety limit reached)", fill.summary),
                ctx.show_notifications);
          } else if (fill.applied && !fill.summary.empty()) {
            Core::UserFeedback::postStatusOrLog(
                ctx.feedback, Core::UserFeedback::Severity::Success,
                "MapContext", fill.summary, ctx.show_notifications);
          }
          return fill.applied;
        } else if constexpr (std::is_same_v<T, ReplaceSelectedTilesAction>) {
          if (!ctx.on_replace_selected_tiles) return false;
          ctx.on_replace_selected_tiles();
          return true;
        } else if constexpr (std::is_same_v<T, ChangeSpawnSizeAction>) {
          if (!ctx.bulk_spawn_controller || !ctx.bulk_spawn_dialog ||
              !ctx.document || !ctx.document->getMap() || !ctx.history) {
            return false;
          }
          return ctx.bulk_spawn_controller->requestChangeSpawnSize({
                     .dialog = ctx.bulk_spawn_dialog,
                     .map = ctx.document->getMap(),
                     .selection = &ctx.history->getSelectionService(),
                     .session_id = ctx.session_id,
                     .show_notifications = ctx.show_notifications,
                     .feedback = ctx.feedback,
                 }) == BulkSpawnRequestStatus::OpenedDialog;
        } else if constexpr (std::is_same_v<T, ChangeSpawnTimerAction>) {
          if (!ctx.bulk_spawn_controller || !ctx.bulk_spawn_dialog ||
              !ctx.document || !ctx.document->getMap() || !ctx.history) {
            return false;
          }
          return ctx.bulk_spawn_controller->requestChangeSpawnTimer({
                     .dialog = ctx.bulk_spawn_dialog,
                     .map = ctx.document->getMap(),
                     .selection = &ctx.history->getSelectionService(),
                     .session_id = ctx.session_id,
                     .show_notifications = ctx.show_notifications,
                     .feedback = ctx.feedback,
                 }) == BulkSpawnRequestStatus::OpenedDialog;
        } else if constexpr (std::is_same_v<T, SearchItemOnMapAction>) {
          if (!ctx.on_search_item || act.server_id == 0u) return false;
          ctx.on_search_item(act.server_id);
          return true;
        } else if constexpr (std::is_same_v<T, SearchCreatureOnMapAction>) {
          if (!ctx.on_search_creature || act.creature_name.empty()) return false;
          ctx.on_search_creature(act.creature_name);
          return true;
        } else if constexpr (std::is_same_v<T, RotateItemAction>) {
          return dispatchRotateItem(act, ctx);
        } else if constexpr (std::is_same_v<T, RotateCreatureAction>) {
          return dispatchRotateCreature(act, ctx);
        } else if constexpr (std::is_same_v<T, SwitchDoorAction>) {
          return dispatchSwitchDoor(act, ctx);
        } else if constexpr (std::is_same_v<T, GoToPositionAction>) {
          if (ctx.on_jump_to_pos) {
            ctx.on_jump_to_pos(act.destination);
            return true;
          }
          if (ctx.map_panel) {
            ctx.map_panel->centerOnTile(act.destination);
            return true;
          }
          return false;
        } else if constexpr (std::is_same_v<T, SelectBrushCandidateAction>) {
          return dispatchSelectBrush(act, ctx);
        } else if constexpr (std::is_same_v<T, OpenPropertiesAction>) {
          if (!ctx.entity_properties_controller ||
              !ctx.entity_properties_window || !ctx.document ||
              !ctx.document->getMap()) {
            return false;
          }
          return ctx.entity_properties_controller->openForTarget(
              act.target,
              EntityPropertiesController::OpenContext{
                  .window = ctx.entity_properties_window,
                  .find_item_dialog = ctx.find_item_dialog,
                  .map = ctx.document->getMap(),
                  .client_data = ctx.client_data
                                     ? ctx.client_data
                                     : ctx.document->getClientData(),
                  .brushes = resolveBrushRegistry(ctx),
                  .uniqueness_index = ctx.uniqueness_index,
                  .session_id = ctx.session_id,
                  .map_mutation_epoch = ctx.document->getMapMutationEpoch(),
                  .show_notifications = ctx.show_notifications,
                  .document = ctx.document,
                  .history = ctx.history,
                  .feedback = ctx.feedback,
              });
        } else if constexpr (std::is_same_v<T, BrowseFieldAction>) {
          if (!ctx.browse_field_controller || !ctx.browse_field_dialog ||
              !ctx.document || !ctx.document->getMap()) {
            return false;
          }
          return ctx.browse_field_controller->openForTile(
              act.pos,
              BrowseFieldController::OpenContext{
                  .dialog = ctx.browse_field_dialog,
                  .map = ctx.document->getMap(),
                  .session_id = ctx.session_id,
                  .initial_item_instance_id = act.initial_item_instance_id,
              });
        } else if constexpr (std::is_same_v<T, TilePropertiesAction>) {
          if (ctx.view_settings) {
            ctx.view_settings->show_browse_tile = true;
          }
          if (ctx.browse_tile) {
            ctx.browse_tile->setVisible(true);
            ctx.browse_tile->requestFocus();
            if (act.initial_entity_instance_id != 0u) {
              ctx.browse_tile->selectEntityByInstanceId(
                  act.initial_entity_instance_id);
            }
          }
          return ctx.view_settings != nullptr || ctx.browse_tile != nullptr;
        }
        return false;
      },
      action);
}

} // namespace MapEditor::Presentation
