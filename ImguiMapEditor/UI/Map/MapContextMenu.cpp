#include "UI/Map/MapContextMenu.h"

#include "Brushes/BrushController.h"
#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/ClipboardService.h"
#include "Services/Properties/EntityBrushResolver.h"
#include "Services/Properties/TileActionService.h"
#include "Services/Selection/BulkSpawnOperations.h"
#include "Services/Selection/SelectionService.h"
#include "UI/Map/MapContextMenuHelpers.h"
#include "UI/Utils/MenuIconWidgets.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <imgui.h>
#include <optional>
#include <string>

namespace MapEditor::UI {

namespace {

struct ItemActionCapabilities {
  const Domain::Item *selected_item = nullptr;
  const Domain::ItemType *selected_type = nullptr;
  const Domain::Position *destination = nullptr;
  std::optional<bool> door_state;
  bool can_rotate = false;
  bool can_switch_door = false;
  bool has_name = false;
  bool has_spawn = false;
  bool has_creature = false;
};

[[nodiscard]] ItemActionCapabilities resolveItemActionCapabilities(
    const MapContextMenu::RenderContext &ctx,
    const Services::Properties::ContextMenuTargetInfo &target_info,
    const Domain::Tile *current_tile, const Domain::Item *selected_item_hint,
    const Domain::Position &position,
    const Brushes::BrushRegistry *configured_registry) {
  ItemActionCapabilities caps{};
  const Domain::ChunkedMap &map = *ctx.document->getMap();
  const auto *client_data = ctx.document->getClientData();
  const auto *item_store =
      client_data ? &client_data->getItemDefinitionStore() : nullptr;

  const auto *active_item =
      target_info.active_item
          ? target_info.active_item
          : getActiveItem(current_tile,
                          getTopSelectedItem(ctx.history, current_tile,
                                             position));
  caps.selected_item = selected_item_hint ? selected_item_hint : active_item;
  caps.selected_type =
      caps.selected_item
          ? (caps.selected_item->getType()
                 ? caps.selected_item->getType()
                 : (client_data ? client_data->getItemTypeByServerId(
                                      caps.selected_item->getServerId())
                                : nullptr))
          : nullptr;

  const Services::Properties::PropertyTarget item_target{
      .kind = Services::Properties::PropertyTargetKind::Item,
      .pos = position,
      .instance_id = caps.selected_item ? caps.selected_item->getInstanceId()
                                        : 0u,
  };

  caps.can_rotate =
      caps.selected_item != nullptr &&
      (Services::Properties::TileActionService::planItemRotate(map, item_target,
                                                               item_store)
           .has_changes ||
       (ctx.brush_controller &&
        ctx.brush_controller->canRotateItemAt(position, caps.selected_item)));

  const auto *effective_registry =
      configured_registry
          ? configured_registry
          : (ctx.brush_controller ? ctx.brush_controller->getBrushRegistry()
                                  : nullptr);
  caps.door_state =
      caps.selected_item
          ? Services::Properties::EntityBrushResolver::queryItemDoorOpenState(
                current_tile, *caps.selected_item, effective_registry,
                ctx.brush_controller, position)
          : std::nullopt;
  caps.can_switch_door =
      caps.selected_item != nullptr &&
      Services::Properties::TileActionService::planDoorSwitch(
          map, item_target, effective_registry, client_data)
          .has_changes;

  caps.has_name = caps.selected_type && !caps.selected_type->name.empty();
  caps.destination =
      caps.selected_item ? caps.selected_item->getTeleportDestination() : nullptr;
  caps.has_spawn = current_tile->hasSpawn();
  caps.has_creature = current_tile->hasCreature();
  return caps;
}

} // namespace

MapContextMenu::MapContextMenu() = default;

Utils::MenuVisualIcon MapContextMenu::resolveBrushCandidateIcon(
    const BrushCandidate &candidate, BrushPickMode mode,
    const char *fallback_glyph, const BrushVisualIconContext &ctx) {
  return MapContextBrushMenuSection::resolveCandidateIcon(
      candidate, mode, fallback_glyph, ctx);
}

void MapContextMenu::invalidateBulkSpawnCache() noexcept {
  bulk_spawn_cache_valid_ = false;
  bulk_spawn_cache_map_ = nullptr;
  bulk_spawn_cache_sel_rev_ = 0;
  bulk_spawn_cache_map_epoch_ = 0;
  bulk_spawn_cache_map_rev_ = 0;
  cached_has_selected_spawn_ = false;
  cached_has_selected_monster_ = false;
}

void MapContextMenu::refreshBulkSpawnCache(
    const Core::IMapDocumentView *document,
    const Core::ISessionHistoryView *history) noexcept {
  const Domain::ChunkedMap *map = document ? document->getMap() : nullptr;
  if (!map || !history) {
    invalidateBulkSpawnCache();
    return;
  }

  const auto &sel = history->getSelectionService();
  const uint64_t sel_rev = sel.getRevision();
  const uint64_t map_epoch = document->getMapMutationEpoch();
  const uint32_t map_rev = map->getRevision();
  if (bulk_spawn_cache_valid_ && bulk_spawn_cache_map_ == map &&
      bulk_spawn_cache_sel_rev_ == sel_rev &&
      bulk_spawn_cache_map_epoch_ == map_epoch &&
      bulk_spawn_cache_map_rev_ == map_rev) {
    return;
  }

  cached_has_selected_spawn_ =
      Services::Selection::BulkSpawnOperations::hasSelectedSpawn(*map, sel);
  cached_has_selected_monster_ =
      Services::Selection::BulkSpawnOperations::hasSelectedMonster(*map, sel);
  bulk_spawn_cache_map_ = map;
  bulk_spawn_cache_sel_rev_ = sel_rev;
  bulk_spawn_cache_map_epoch_ = map_epoch;
  bulk_spawn_cache_map_rev_ = map_rev;
  bulk_spawn_cache_valid_ = true;
}

void MapContextMenu::show(const Domain::Position &pos) {
  position_ = pos;
  is_open_ = true;
  brush_section_.resetPressedHeader();
  brush_section_.invalidateCache();
  invalidateBulkSpawnCache();
  ImGui::OpenPopup("MapContextMenu");
}

MapContextAction MapContextMenu::render(const RenderContext &ctx) {
  MapContextAction action{};
  if (!is_open_) {
    return action;
  }

  current_tile_ = nullptr;
  selected_item_ = nullptr;
  has_single_selection_context_ = false;
  Services::Properties::ContextMenuTargetInfo target_info{};

  if (ctx.document && ctx.document->getMap()) {
    const Domain::ChunkedMap &map = *ctx.document->getMap();
    const auto *client_data = ctx.document->getClientData();
    const auto *item_store =
        client_data ? &client_data->getItemDefinitionStore() : nullptr;
    const auto *selection =
        ctx.history ? &ctx.history->getSelectionService() : nullptr;

    current_tile_ = map.getTile(position_);
    selected_item_ =
        getSelectedContextItem(ctx.document, ctx.history, position_);

    if (selection) {
      const size_t selected_tile_count = selection->getUniqueTileCount();
      has_single_selection_context_ =
          selected_tile_count == 0u ||
          (selected_tile_count == 1u && selection->hasSelectionAt(position_));
    } else {
      has_single_selection_context_ = true;
    }

    const auto resolve_opts =
        Services::Properties::TargetResolveOptions::fromViewSettings(
            ctx.document->getViewSettings(), ctx.pixel_perfect_active,
            item_store);
    target_info = Services::Properties::PropertyTargetResolver::
        resolveContextMenuCapability(map, selection, position_, resolve_opts);
  }

  if (ImGui::BeginPopup("MapContextMenu")) {
    renderClipboardActions(ctx, action);
    renderItemActions(ctx, target_info, action);
    brush_section_.render(
        MapContextBrushMenuSection::RenderParams{
            .document = ctx.document,
            .history = ctx.history,
            .brush_controller = ctx.brush_controller,
            .current_tile = current_tile_,
            .position = position_,
            .has_single_selection_context = has_single_selection_context_,
        },
        action);
    renderTileActions(target_info, action);
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      brush_section_.resetPressedHeader();
    }
    ImGui::EndPopup();
  } else {
    is_open_ = false;
    brush_section_.resetPressedHeader();
    brush_section_.invalidateCache();
    invalidateBulkSpawnCache();
  }

  return action;
}

void MapContextMenu::renderClipboardActions(const RenderContext &ctx,
                                            MapContextAction &out_action) {
  const bool has_selection =
      ctx.history && !ctx.history->getSelectionService().isEmpty();
  const bool can_paste = ctx.clipboard && ctx.clipboard->canPaste();

  if (Utils::menuItemWithIcon(
          "Cut", Utils::MenuVisualIcon::fromGlyph(ICON_FA_SCISSORS), "Ctrl+X",
          false, has_selection)) {
    out_action = ContextActions::CutSelectionAction{};
  }

  if (Utils::menuItemWithIcon(
          "Copy", Utils::MenuVisualIcon::fromGlyph(ICON_FA_COPY), "Ctrl+C",
          false, has_selection)) {
    out_action = ContextActions::CopySelectionAction{};
  }

  const std::string pos_str = formatCopyPosition(position_);
  if (Utils::menuItemWithIcon(
          "Copy Position",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_LOCATION_DOT), nullptr,
          false, has_selection)) {
    out_action = ContextActions::CopyTextAction{
        .text = pos_str, .status_message = "Position copied to clipboard!"};
  }

  if (Utils::menuItemWithIcon(
          "Paste", Utils::MenuVisualIcon::fromGlyph(ICON_FA_PASTE), "Ctrl+V",
          false, can_paste)) {
    out_action = ContextActions::PasteClipboardAction{};
  }

  if (Utils::menuItemWithIcon(
          "Delete", Utils::MenuVisualIcon::fromGlyph(ICON_FA_TRASH), "Del",
          false, has_selection)) {
    out_action = ContextActions::DeleteSelectionAction{};
  }

  if (has_selection && ctx.allow_replace) {
    if (Utils::menuItemWithIcon(
            "Replace tiles...",
            Utils::MenuVisualIcon::fromGlyph(ICON_FA_ARROWS_ROTATE))) {
      out_action = ContextActions::ReplaceSelectedTilesAction{};
    }
  }

  if (has_selection && ctx.brush_controller) {
    const auto *brush = ctx.brush_controller->getEffectiveBrushForFill();
    if (brush && ctx.brush_controller->canFillBrush(brush)) {
      const std::string fill_label = "Fill Selection with " + brush->getName();
      if (Utils::menuItemWithIcon(
              fill_label.c_str(),
              Utils::MenuVisualIcon::fromGlyph(ICON_FA_FILL_DRIP))) {
        out_action = ContextActions::FillSelectionAction{};
      }
    }
  }

  if (has_selection) {
    refreshBulkSpawnCache(ctx.document, ctx.history);
    if (cached_has_selected_spawn_) {
      if (Utils::menuItemWithIcon(
              "Change spawn size...",
              Utils::MenuVisualIcon::fromGlyph(ICON_FA_FIRE))) {
        out_action = ContextActions::ChangeSpawnSizeAction{};
      }
      Utils::SetTooltipOnHover("Change radius of all selected spawns");
    }
    if (cached_has_selected_monster_) {
      if (Utils::menuItemWithIcon(
              "Change spawn timer...",
              Utils::MenuVisualIcon::fromGlyph(ICON_FA_CLOCK))) {
        out_action = ContextActions::ChangeSpawnTimerAction{};
      }
      Utils::SetTooltipOnHover("Change respawn timer of all selected monsters");
    }
  }

  if (has_selection || can_paste) {
    ImGui::Separator();
  }
}

void MapContextMenu::renderItemActions(
    const RenderContext &ctx,
    const Services::Properties::ContextMenuTargetInfo &target_info,
    MapContextAction &out_action) {
  if (!has_single_selection_context_ || !current_tile_ || !ctx.document ||
      !ctx.document->getMap()) {
    return;
  }

  const auto caps = resolveItemActionCapabilities(
      ctx, target_info, current_tile_, selected_item_, position_,
      brush_section_.getBrushRegistry());

  if (!caps.selected_item && !caps.has_spawn && !caps.has_creature) {
    return;
  }

  if (caps.selected_item &&
      Utils::menuItemWithIcon("Copy Server ID",
                              Utils::MenuVisualIcon::fromGlyph(ICON_FA_TAG))) {
    out_action = ContextActions::CopyTextAction{
        .text = std::to_string(caps.selected_item->getServerId()),
        .status_message = "Item ID copied to clipboard!"};
  }

  if (caps.selected_item &&
      Utils::menuItemWithIcon(
          "Copy Item Client ID",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_ID_CARD))) {
    out_action = ContextActions::CopyTextAction{
        .text = std::to_string(caps.selected_item->getClientId()),
        .status_message = "Item client ID copied to clipboard!"};
  }

  if (caps.selected_item && caps.has_name &&
      Utils::menuItemWithIcon(
          "Copy Item Name",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_FILE_LINES))) {
    out_action = ContextActions::CopyTextAction{
        .text = caps.selected_type->name,
        .status_message = "Item name copied to clipboard!"};
  }

  const auto search_target = resolveContextSearchTarget(
      current_tile_, caps.selected_item,
      getSelectionContextType(ctx.history, position_));

  if (ctx.allow_search && search_target.hasItem() &&
      Utils::menuItemWithIcon(
          "Find Item on Map",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_MAGNIFYING_GLASS_LOCATION))) {
    out_action = ContextActions::SearchItemOnMapAction{
        .server_id = search_target.item_server_id};
  }

  if (ctx.allow_search && search_target.hasCreature() &&
      Utils::menuItemWithIcon(
          "Find Creature on Map",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_MAGNIFYING_GLASS_LOCATION))) {
    out_action = ContextActions::SearchCreatureOnMapAction{
        .creature_name = std::string(search_target.creature_name)};
  }

  if (caps.can_rotate &&
      Utils::menuItemWithIcon(
          "Rotate Item",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_ROTATE_RIGHT))) {
    out_action = ContextActions::RotateItemAction{
        .pos = position_, .instance_id = caps.selected_item->getInstanceId()};
  }

  if (caps.has_creature &&
      Utils::menuItemWithIcon(
          "Rotate Creature",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_ROTATE_RIGHT))) {
    out_action = ContextActions::RotateCreatureAction{.pos = position_};
  }

  const char *door_action_label = "Switch Door";
  const char *door_action_icon = ICON_FA_DOOR_OPEN;
  if (caps.door_state.has_value()) {
    door_action_label = *caps.door_state ? "Close Door" : "Open Door";
    door_action_icon = *caps.door_state ? ICON_FA_DOOR_CLOSED : ICON_FA_DOOR_OPEN;
  }

  if (Utils::menuItemWithIcon(
          door_action_label,
          Utils::MenuVisualIcon::fromGlyph(door_action_icon), nullptr, false,
          caps.can_switch_door) &&
      caps.selected_item) {
    out_action = ContextActions::SwitchDoorAction{
        .pos = position_, .instance_id = caps.selected_item->getInstanceId()};
  }

  if (caps.destination &&
      Utils::menuItemWithIcon(
          "Go To Destination",
          Utils::MenuVisualIcon::fromGlyph(
              ICON_FA_ARROW_UP_RIGHT_FROM_SQUARE))) {
    out_action = ContextActions::GoToPositionAction{
        .destination = *caps.destination};
  }
}

void MapContextMenu::renderTileActions(
    const Services::Properties::ContextMenuTargetInfo &target_info,
    MapContextAction &out_action) {
  if (!has_single_selection_context_ || !current_tile_) {
    return;
  }

  ImGui::Separator();

  if (Utils::menuItemWithIcon(
          "Properties", Utils::MenuVisualIcon::fromGlyph(ICON_FA_GEAR), nullptr,
          false, target_info.can_open_properties)) {
    out_action = ContextActions::OpenPropertiesAction{
        .target = target_info.properties_target};
  }

  if (target_info.can_open_properties) {
    ImGui::Separator();
  }

  const uint64_t browse_item_id =
      target_info.active_item ? target_info.active_item->getInstanceId() : 0u;
  if (Utils::menuItemWithIcon(
          "Browse Field",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_MAGNIFYING_GLASS), nullptr,
          false, target_info.can_browse_field && current_tile_ != nullptr)) {
    out_action = ContextActions::BrowseFieldAction{
        .pos = position_, .initial_item_instance_id = browse_item_id};
  }

  const uint64_t inspect_entity_id =
      target_info.properties_target.isValid()
          ? target_info.properties_target.instance_id
          : browse_item_id;
  if (Utils::menuItemWithIcon(
          "Tile Properties", Utils::MenuVisualIcon::fromGlyph(ICON_FA_LIST),
          "Ctrl+B", false, current_tile_ != nullptr)) {
    out_action = ContextActions::TilePropertiesAction{
        .pos = position_, .initial_entity_instance_id = inspect_entity_id};
  }
}

} // namespace MapEditor::UI
