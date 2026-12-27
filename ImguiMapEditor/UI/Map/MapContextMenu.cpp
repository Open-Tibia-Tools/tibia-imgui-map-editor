#include "UI/Map/MapContextMenu.h"

#include "Brushes/BrushController.h"
#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "Services/ClipboardService.h"
#include "Services/Selection/BulkSpawnOperations.h"
#include "Services/Selection/SelectionService.h"
#include "UI/Map/MapContextMenuHelpers.h"
#include "UI/Utils/MenuIconWidgets.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <imgui.h>
#include <string>

namespace MapEditor::UI {

MapContextMenu::MapContextMenu() = default;

void MapContextMenu::invalidateCandidatesCache() noexcept {
  for (auto &group : cached_candidates_) {
    group.clear();
  }
  candidates_cache_valid_ = false;
  candidates_cache_map_ = nullptr;
  candidates_cache_tile_ = nullptr;
  candidates_cache_item_ = nullptr;
  candidates_cache_sel_type_ = 0;
  candidates_cache_map_rev_ = 0;
  candidates_cache_map_epoch_ = 0;
  candidates_cache_brush_epoch_ = 0;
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
  pressed_submenu_header_id_ = 0;
  invalidateCandidatesCache();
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
    renderBrushSelectionActions(ctx, action);
    renderTileActions(target_info, action);
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      pressed_submenu_header_id_ = 0;
    }
    ImGui::EndPopup();
  } else {
    is_open_ = false;
    pressed_submenu_header_id_ = 0;
    invalidateCandidatesCache();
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
        .text = pos_str, .toast_message = "Position copied to clipboard!"};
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
