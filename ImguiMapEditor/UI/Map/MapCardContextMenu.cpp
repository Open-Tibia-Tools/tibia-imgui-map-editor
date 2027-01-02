#include "UI/Map/MapCardContextMenu.h"

#include "Brushes/BrushController.h"
#include "Core/IMapDocumentView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/EntityBrushResolver.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/TileActionService.h"
#include "UI/Core/Typography.h"
#include "UI/Map/MapContextMenuHelpers.h"
#include "UI/Utils/MenuIconWidgets.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <format>
#include <imgui.h>
#include <optional>
#include <string>
#include <variant>

namespace MapEditor::UI {
namespace {

[[nodiscard]] const char *primaryEditLabel(
    Services::Properties::PropertyTargetKind kind) noexcept {
  switch (kind) {
  case Services::Properties::PropertyTargetKind::Item:
    return "Edit Item...";
  case Services::Properties::PropertyTargetKind::Creature:
    return "Edit Creature...";
  case Services::Properties::PropertyTargetKind::Spawn:
    return "Edit Spawn...";
  case Services::Properties::PropertyTargetKind::None:
    return "Edit Properties...";
  }
  return "Edit Properties...";
}

} // namespace

void MapCardContextMenu::show(const MapCardHitInfo &hit) {
  hit_ = hit;
  is_open_ = true;
  open_pending_ = true;
}

void MapCardContextMenu::close() noexcept {
  is_open_ = false;
  open_pending_ = false;
  hit_ = {};
}

MapContextAction MapCardContextMenu::render(const RenderContext &ctx) {
  MapContextAction action{};
  if (!is_open_) {
    return action;
  }

  if (open_pending_) {
    ImGui::OpenPopup(kPopupId);
    open_pending_ = false;
  }

  if (ImGui::BeginPopup(kPopupId)) {
    {
      Typography::ScopedFont body_font(Typography::Role::Body);
      renderHeader();
      if (hit_.interaction.hasPrimaryProperties()) {
        renderPrimaryCardActions(ctx, action);
      } else {
        renderMacroCardActions(ctx, action);
      }
    }
    ImGui::EndPopup();
    if (!std::holds_alternative<std::monostate>(action)) {
      close();
    }
  } else {
    close();
  }

  return action;
}

void MapCardContextMenu::renderHeader() const {
  std::string header;
  if (hit_.interaction.item_server_id != 0u) {
    const std::string_view name = hit_.interaction.copy_name.empty()
                                      ? std::string_view{"Item"}
                                      : std::string_view{hit_.interaction.copy_name};
    header = std::format("{} (#{})", name, hit_.interaction.item_server_id);
  } else if (!hit_.interaction.copy_name.empty()) {
    header = hit_.interaction.copy_name;
  }

  if (!header.empty()) {
    ImGui::PushStyleColor(ImGuiCol_Text,
                          ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextUnformatted(header.c_str());
    ImGui::PopStyleColor();
    ImGui::Separator();
  }
}

void MapCardContextMenu::renderPrimaryCardActions(
    const RenderContext &ctx, MapContextAction &out_action) const {
  const Domain::ChunkedMap *map =
      ctx.document ? ctx.document->getMap() : nullptr;
  const Domain::Tile *tile = map ? map->getTile(hit_.anchor) : nullptr;
  const auto *client_data =
      ctx.document ? ctx.document->getClientData() : nullptr;
  const auto *item_store =
      client_data ? &client_data->getItemDefinitionStore() : nullptr;
  const auto *brush_registry =
      ctx.brush_controller ? ctx.brush_controller->getBrushRegistry() : nullptr;

  const auto &target = hit_.interaction.properties_target;
  const bool is_item_target =
      target.kind == Services::Properties::PropertyTargetKind::Item;
  const Domain::Item *live_item =
      (tile && is_item_target)
          ? Services::Properties::PropertyPlanner::findItemByInstanceId(
                *tile, target.instance_id)
          : nullptr;
  const bool target_alive =
      is_item_target
          ? (live_item != nullptr)
          : (map != nullptr && target.isValid() &&
             Services::Properties::PropertyPlanner::isTargetAlive(*map,
                                                                  target));

  if (Utils::menuItemWithIcon(
          primaryEditLabel(target.kind),
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_PEN_TO_SQUARE),
          "Click", false, target_alive)) {
    out_action = ContextActions::OpenPropertiesAction{.target = target};
  }

  if (live_item && map && tile) {
    if (const Domain::Position *dest = live_item->getTeleportDestination();
        dest != nullptr && dest->isValid()) {
      if (Utils::menuItemWithIcon(
              "Go To Destination",
              Utils::MenuVisualIcon::fromGlyph(
                  ICON_FA_ARROW_UP_RIGHT_FROM_SQUARE))) {
        out_action = ContextActions::GoToPositionAction{.destination = *dest};
      }
    }

    const bool can_switch_door =
        Services::Properties::TileActionService::planDoorSwitch(
            *map, target, brush_registry, client_data)
            .has_changes;
    if (can_switch_door) {
      const std::optional<bool> door_state =
          Services::Properties::EntityBrushResolver::queryItemDoorOpenState(
              tile, *live_item, brush_registry, ctx.brush_controller,
              hit_.anchor);
      const char *door_label = "Switch Door";
      const char *door_icon = ICON_FA_DOOR_OPEN;
      if (door_state.has_value()) {
        door_label = *door_state ? "Close Door" : "Open Door";
        door_icon = *door_state ? ICON_FA_DOOR_CLOSED : ICON_FA_DOOR_OPEN;
      }
      if (Utils::menuItemWithIcon(door_label,
                                  Utils::MenuVisualIcon::fromGlyph(door_icon))) {
        out_action = ContextActions::SwitchDoorAction{
            .pos = hit_.anchor, .instance_id = target.instance_id};
      }
    }

    const bool can_rotate =
        Services::Properties::TileActionService::planItemRotate(*map, target,
                                                                item_store)
            .has_changes ||
        (ctx.brush_controller &&
         ctx.brush_controller->canRotateItemAt(hit_.anchor, live_item));
    if (can_rotate &&
        Utils::menuItemWithIcon(
            "Rotate Item",
            Utils::MenuVisualIcon::fromGlyph(ICON_FA_ROTATE_RIGHT))) {
      out_action = ContextActions::RotateItemAction{
          .pos = hit_.anchor, .instance_id = target.instance_id};
    }
  }

  ImGui::Separator();

  const uint64_t live_item_id = live_item ? live_item->getInstanceId() : 0u;
  if (Utils::menuItemWithIcon(
          "Browse Field",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_MAGNIFYING_GLASS), nullptr,
          false, tile != nullptr)) {
    out_action = ContextActions::BrowseFieldAction{
        .pos = hit_.anchor, .initial_item_instance_id = live_item_id};
  }

  if (Utils::menuItemWithIcon("Tile Properties",
                              Utils::MenuVisualIcon::fromGlyph(ICON_FA_LIST),
                              "Ctrl+B", false, tile != nullptr)) {
    out_action = ContextActions::TilePropertiesAction{
        .pos = hit_.anchor,
        .initial_entity_instance_id = target_alive ? target.instance_id : 0u};
  }

  if (ctx.allow_search && hit_.interaction.item_server_id != 0u &&
      Utils::menuItemWithIcon(
          "Find Item on Map",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_MAGNIFYING_GLASS_LOCATION))) {
    out_action = ContextActions::SearchItemOnMapAction{
        .server_id = hit_.interaction.item_server_id};
  }

  ImGui::Separator();

  if (!hit_.interaction.copy_name.empty() &&
      Utils::menuItemWithIcon(
          "Copy Item Name",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_FILE_LINES))) {
    out_action = ContextActions::CopyTextAction{
        .text = hit_.interaction.copy_name,
        .status_message = "Item name copied to clipboard!"};
  }

  if (hit_.interaction.item_server_id != 0u &&
      Utils::menuItemWithIcon("Copy Server ID",
                              Utils::MenuVisualIcon::fromGlyph(ICON_FA_TAG))) {
    out_action = ContextActions::CopyTextAction{
        .text = std::to_string(hit_.interaction.item_server_id),
        .status_message = "Item ID copied to clipboard!"};
  }

  if (Utils::menuItemWithIcon(
          "Copy Position",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_LOCATION_DOT))) {
    out_action = ContextActions::CopyTextAction{
        .text = formatCopyPosition(hit_.anchor),
        .status_message = "Position copied to clipboard!"};
  }
}

void MapCardContextMenu::renderMacroCardActions(
    const RenderContext &ctx, MapContextAction &out_action) const {
  const Domain::ChunkedMap *map =
      ctx.document ? ctx.document->getMap() : nullptr;
  const Domain::Tile *tile = map ? map->getTile(hit_.anchor) : nullptr;

  if (Utils::menuItemWithIcon(
          "Browse Field",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_MAGNIFYING_GLASS), nullptr,
          false, tile != nullptr)) {
    out_action = ContextActions::BrowseFieldAction{
        .pos = hit_.anchor, .initial_item_instance_id = 0u};
  }

  if (Utils::menuItemWithIcon("Tile Properties",
                              Utils::MenuVisualIcon::fromGlyph(ICON_FA_LIST),
                              "Ctrl+B", false, tile != nullptr)) {
    out_action = ContextActions::TilePropertiesAction{
        .pos = hit_.anchor, .initial_entity_instance_id = 0u};
  }

  ImGui::Separator();

  if (!hit_.interaction.copy_name.empty() &&
      Utils::menuItemWithIcon(
          "Copy Name",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_FILE_LINES))) {
    out_action = ContextActions::CopyTextAction{
        .text = hit_.interaction.copy_name,
        .status_message = "Name copied to clipboard!"};
  }

  if (Utils::menuItemWithIcon(
          "Copy Position",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_LOCATION_DOT))) {
    out_action = ContextActions::CopyTextAction{
        .text = formatCopyPosition(hit_.anchor),
        .status_message = "Position copied to clipboard!"};
  }
}

} // namespace MapEditor::UI
