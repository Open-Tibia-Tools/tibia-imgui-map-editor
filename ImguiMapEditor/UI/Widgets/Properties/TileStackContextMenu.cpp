#include "UI/Widgets/Properties/TileStackContextMenu.h"

#include "Brushes/BrushController.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Spawn.h"
#include "Domain/Tile.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/EntityBrushResolver.h"
#include "Services/Properties/TileActionService.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "UI/Map/MapContextMenuHelpers.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Utils/BrushPreviewResolver.h"
#include "UI/Utils/MenuIconWidgets.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <format>
#include <imgui.h>
#include <string>
#include <utility>

namespace MapEditor::UI::Properties::TileStackContextMenu {

namespace {

using namespace Brushes;

[[nodiscard]] uint16_t safeServerId(const Domain::Item &item) noexcept {
  const uint32_t sid = item.getServerId();
  return (sid > 0u && sid <= 0xFFFFu) ? static_cast<uint16_t>(sid)
                                      : uint16_t{0};
}

[[nodiscard]] TileStackAction
makeRowAction(TileStackActionKind kind, const Domain::Item &item,
              size_t stack_index, bool is_ground) noexcept {
  return {.kind = kind,
          .item_instance_id = item.getInstanceId(),
          .stack_index = stack_index,
          .is_ground = is_ground,
          .server_id = safeServerId(item)};
}

[[nodiscard]] TileStackAction
makeContextAction(MapContextAction ctx_act, uint64_t instance_id = 0u,
                  size_t stack_index = 0u, bool is_ground = false,
                  uint16_t server_id = 0u) {
  return {.kind = TileStackActionKind::MapContext,
          .item_instance_id = instance_id,
          .stack_index = stack_index,
          .is_ground = is_ground,
          .server_id = server_id,
          .target_stack_index = 0u,
          .context_action = std::move(ctx_act)};
}

[[nodiscard]] Utils::MenuVisualIcon
makeTextureIcon(const Rendering::Texture *tex,
                const char *fallback_glyph) noexcept {
  if (!tex || !tex->isValid()) {
    return Utils::MenuVisualIcon::fromGlyph(fallback_glyph);
  }
  return Utils::MenuVisualIcon::fromTexture(
      Core::TextureHandle::fromUint(tex->id()),
      static_cast<float>(std::max<uint32_t>(1u, tex->getWidth())),
      static_cast<float>(std::max<uint32_t>(1u, tex->getHeight())),
      fallback_glyph);
}

[[nodiscard]] Utils::MenuVisualIcon resolveItemVisualIcon(
    uint16_t server_id, const Services::ClientDataService *client_data,
    Services::SpriteManager *sprite_manager,
    const Services::TechnicalItemRegistry *tech_items,
    const char *fallback_glyph) {
  if (server_id == 0u || !client_data) {
    return Utils::MenuVisualIcon::fromGlyph(fallback_glyph);
  }
  const Domain::ItemType *type = client_data->getItemTypeByServerId(server_id);
  if (const auto ind =
          Utils::resolveItemIndicator(type, client_data, tech_items);
      ind != Core::TileIndicatorType::None) {
    return Utils::MenuVisualIcon::fromIndicator(ind, fallback_glyph);
  }
  if (sprite_manager && type) {
    if (const auto *tex = Utils::GetItemPreview(*sprite_manager, type);
        tex && tex->isValid()) {
      return makeTextureIcon(tex, fallback_glyph);
    }
  }
  return Utils::MenuVisualIcon::fromGlyph(fallback_glyph);
}

[[nodiscard]] Utils::MenuVisualIcon resolveSelectionIcon(
    const ResolvedBrushSelection &sel, const char *fallback_glyph,
    const Services::ClientDataService *client_data,
    Services::SpriteManager *sprite_manager,
    const Services::TechnicalItemRegistry *tech_items) {
  if (sel.mode == BrushPickMode::Spawn) {
    const auto ind = sel.brush
                         ? Utils::resolveBrushIndicator(sel.brush, client_data,
                                                        tech_items)
                         : Core::TileIndicatorType::Spawn;
    return Utils::MenuVisualIcon::fromIndicator(
        ind != Core::TileIndicatorType::None ? ind
                                             : Core::TileIndicatorType::Spawn,
        fallback_glyph);
  }
  if (sel.mode == BrushPickMode::Door && sel.previewItemId.has_value()) {
    if (auto icon = resolveItemVisualIcon(*sel.previewItemId, client_data,
                                          sprite_manager, tech_items,
                                          fallback_glyph);
        icon.hasCustomVisual()) {
      return icon;
    }
  }
  if (sel.brush) {
    if (const auto ind =
            Utils::resolveBrushIndicator(sel.brush, client_data, tech_items);
        ind != Core::TileIndicatorType::None) {
      return Utils::MenuVisualIcon::fromIndicator(ind, fallback_glyph);
    }
    const auto preview = Utils::ResolveBrushPreview(
        sel.brush, client_data, sprite_manager, false, 0);
    if (preview.texture && preview.texture->isValid()) {
      return makeTextureIcon(preview.texture, fallback_glyph);
    }
  }
  if (sel.previewItemId.has_value()) {
    if (auto icon = resolveItemVisualIcon(*sel.previewItemId, client_data,
                                          sprite_manager, tech_items,
                                          fallback_glyph);
        icon.hasCustomVisual()) {
      return icon;
    }
  }
  return Utils::MenuVisualIcon::fromGlyph(fallback_glyph);
}

struct BrushGroupUiMeta {
  const char *label = nullptr;
  const char *icon = nullptr;
};

[[nodiscard]] constexpr BrushGroupUiMeta
resolveBrushGroupUiMeta(BrushPickMode mode) noexcept {
  switch (mode) {
  case BrushPickMode::Ground:
    return {"Select Ground Brush", ICON_FA_LAYER_GROUP};
  case BrushPickMode::Wall:
    return {"Select Wall Brush", ICON_FA_DUNGEON};
  case BrushPickMode::WallDecoration:
    return {"Select Wall Decoration", ICON_FA_PAINT_ROLLER};
  case BrushPickMode::Doodad:
    return {"Select Doodad Brush", ICON_FA_TREE};
  case BrushPickMode::Carpet:
    return {"Select Carpet Brush", ICON_FA_RUG};
  case BrushPickMode::Table:
    return {"Select Table Brush", ICON_FA_TABLE};
  case BrushPickMode::Border:
    return {"Select Border Brush", ICON_FA_BORDER_ALL};
  case BrushPickMode::Door:
    return {"Select Door Brush", ICON_FA_DOOR_CLOSED};
  default:
    return {nullptr, nullptr};
  }
}

[[nodiscard]] std::string formatBrushCandidateLabel(
    const ResolvedBrushSelection &sel, const BrushRegistry *reg,
    const Services::ClientDataService *client_data) {
  if (sel.brush) {
    const auto meta = UI::resolveBrushDisplayMeta(sel.brush, reg, client_data);
    return meta.displayName.empty() ? sel.brush->getName() : meta.displayName;
  }
  return sel.displayName;
}

void renderBrushGroupsSection(const Domain::Item &item, size_t stack_index,
                              bool is_ground, uint16_t sid,
                              const BrushRegistry *reg,
                              const TileStackRenderContext &ctx,
                              ImGuiID &pressed_submenu_header_id,
                              TileStackAction &action) {
  if (!ctx.tile) return;
  const auto groups =
      Services::Properties::EntityBrushResolver::resolveItemBrushGroups(
          *ctx.tile, item, is_ground, reg, ctx.brush_controller, false);
  for (const auto &group : groups) {
    const auto ui = resolveBrushGroupUiMeta(group.mode);
    if (!ui.label || group.empty()) continue;

    if (group.size() == 1u) {
      const auto &only = group.candidates.front();
      const auto icon = resolveSelectionIcon(
          only, ui.icon, ctx.client_data, ctx.sprite_manager,
          ctx.technical_items);
      if (Utils::menuItemWithIcon(ui.label, icon)) {
        action = makeContextAction(
            ContextActions::SelectBrushCandidateAction{.selection = only},
            item.getInstanceId(), stack_index, is_ground, sid);
      }
      continue;
    }

    const size_t primary_idx = group.resolvedPrimaryIndex();
    const auto &primary = group.candidates[primary_idx];
    const auto hdr_icon = resolveSelectionIcon(
        primary, ui.icon, ctx.client_data, ctx.sprite_manager,
        ctx.technical_items);
    const auto res = Utils::beginClickableMenuWithIcon(
        ui.label, hdr_icon, pressed_submenu_header_id);
    if (res.headerClicked) {
      action = makeContextAction(
          ContextActions::SelectBrushCandidateAction{.selection = primary},
          item.getInstanceId(), stack_index, is_ground, sid);
      ImGui::CloseCurrentPopup();
      if (res.menuOpen) ImGui::EndMenu();
    } else if (res.menuOpen) {
      for (size_t idx = 0; idx < group.candidates.size(); ++idx) {
        const auto &cand = group.candidates[idx];
        ImGui::PushID(static_cast<int>(idx));
        const auto c_icon = resolveSelectionIcon(
            cand, ui.icon, ctx.client_data, ctx.sprite_manager,
            ctx.technical_items);
        const std::string display_name =
            formatBrushCandidateLabel(cand, reg, ctx.client_data);
        const char *lbl =
            display_name.empty() ? "(unnamed)" : display_name.c_str();
        if (Utils::menuItemWithIcon(lbl, c_icon, nullptr, idx == primary_idx)) {
          action = makeContextAction(
              ContextActions::SelectBrushCandidateAction{.selection = cand},
              item.getInstanceId(), stack_index, is_ground, sid);
        }
        ImGui::PopID();
      }
      ImGui::EndMenu();
    }
  }
}

} // namespace

void renderItemRowContextMenu(const Domain::Item &item,
                              const Domain::ItemType *type, size_t stack_index,
                              const ItemRowContextMenuOptions &opts,
                              const TileStackRenderContext &ctx,
                              ImGuiID &pressed_submenu_header_id,
                              TileStackAction &action) {
  if (!ImGui::BeginPopupContextItem("##RowCtx")) return;

  const bool is_ground = opts.is_ground;
  const bool can_move_up = opts.can_move_up;
  const bool can_move_down = opts.can_move_down;

  const uint16_t sid = safeServerId(item);
  const uint32_t cid =
      item.getClientId() != 0u ? item.getClientId() : (type ? type->client_id : 0u);
  const BrushRegistry *reg =
      ctx.brushes ? ctx.brushes
                  : (ctx.brush_controller ? ctx.brush_controller->getBrushRegistry()
                                          : nullptr);
  const Domain::ItemDefinitionStore *store =
      ctx.client_data ? &ctx.client_data->getItemDefinitionStore() : nullptr;

  const Services::Properties::PropertyTarget item_target{
      .kind = Services::Properties::PropertyTargetKind::Item,
      .pos = ctx.tile_pos,
      .instance_id = item.getInstanceId(),
  };

  const bool can_rotate =
      ctx.map
          ? (Services::Properties::TileActionService::planItemRotate(
                 *ctx.map, item_target, store)
                 .has_changes ||
             (ctx.brush_controller &&
              ctx.brush_controller->canRotateItemAt(ctx.tile_pos, &item)))
          : (type != nullptr && type->rotateTo != 0u);
  const bool can_switch_door =
      ctx.map && Services::Properties::TileActionService::planDoorSwitch(
                     *ctx.map, item_target, reg, ctx.client_data)
                     .has_changes;
  const auto door_state =
      can_switch_door
          ? Services::Properties::EntityBrushResolver::queryItemDoorOpenState(
                ctx.tile, item, reg, ctx.brush_controller, ctx.tile_pos)
          : std::nullopt;
  const Domain::Position *dest = item.getTeleportDestination();
  const bool has_valid_dest = (dest != nullptr && dest->isValid());
  const bool can_raw = !item.isInvalidOtbmItem() && sid > 0u;
  const bool can_find = !item.isInvalidOtbmItem() && item.getServerId() > 0u;

  if (Utils::menuItemWithIcon(
          "Properties...", Utils::MenuVisualIcon::fromGlyph(ICON_FA_SLIDERS))) {
    action = makeRowAction(TileStackActionKind::OpenProperties, item,
                           stack_index, is_ground);
  }
  ImGui::Separator();

  const auto raw_icon = resolveItemVisualIcon(
      sid, ctx.client_data, ctx.sprite_manager, ctx.technical_items,
      ICON_FA_CUBE);
  if (Utils::menuItemWithIcon("Select RAW", raw_icon, nullptr, false,
                              can_raw)) {
    action = makeContextAction(
        ContextActions::SelectBrushCandidateAction{
            .selection = ResolvedBrushSelection{.mode = BrushPickMode::Raw,
                                                .displayName = "RAW Item",
                                                .rawItemId = sid,
                                                .previewItemId = sid}},
        item.getInstanceId(), stack_index, is_ground, sid);
  }

  renderBrushGroupsSection(item, stack_index, is_ground, sid, reg, ctx,
                           pressed_submenu_header_id, action);

  if (can_rotate || can_switch_door || has_valid_dest || can_find) {
    ImGui::Separator();
    if (can_rotate &&
        Utils::menuItemWithIcon(
            "Rotate Item",
            Utils::MenuVisualIcon::fromGlyph(ICON_FA_ROTATE_RIGHT))) {
      action = makeRowAction(TileStackActionKind::Rotate, item, stack_index,
                             is_ground);
    }
    if (can_switch_door) {
      const char *door_lbl =
          door_state.has_value() ? (*door_state ? "Close Door" : "Open Door")
                                 : "Switch Door";
      const char *door_ico =
          (door_state.has_value() && *door_state) ? ICON_FA_DOOR_CLOSED
                                                  : ICON_FA_DOOR_OPEN;
      if (Utils::menuItemWithIcon(
              door_lbl, Utils::MenuVisualIcon::fromGlyph(door_ico))) {
        action = makeRowAction(TileStackActionKind::SwitchDoor, item,
                               stack_index, is_ground);
      }
    }
    if (has_valid_dest &&
        Utils::menuItemWithIcon("Go To Destination",
                                Utils::MenuVisualIcon::fromGlyph(
                                    ICON_FA_ARROW_UP_RIGHT_FROM_SQUARE))) {
      action = makeContextAction(
          ContextActions::GoToPositionAction{.destination = *dest},
          item.getInstanceId(), stack_index, is_ground, sid);
    }
    if (can_find &&
        Utils::menuItemWithIcon("Find on Map...",
                                Utils::MenuVisualIcon::fromGlyph(
                                    ICON_FA_MAGNIFYING_GLASS_LOCATION))) {
      action = makeContextAction(
          ContextActions::SearchItemOnMapAction{.server_id = item.getServerId()},
          item.getInstanceId(), stack_index, is_ground, sid);
    }
  }

  const bool has_name = (type != nullptr && !type->name.empty());
  const bool has_sid = (item.getServerId() > 0u);
  const bool has_cid = (cid != 0u);
  const bool has_pos = ctx.tile_pos.isValid();
  if (has_name || has_sid || has_cid || has_pos) {
    ImGui::Separator();
    if (has_name &&
        Utils::menuItemWithIcon(
            "Copy Name",
            Utils::MenuVisualIcon::fromGlyph(ICON_FA_FILE_LINES))) {
      action = makeContextAction(
          ContextActions::CopyTextAction{
              .text = type->name,
              .status_message = "Item name copied to clipboard!"},
          item.getInstanceId(), stack_index, is_ground, sid);
    }
    if (has_sid &&
        Utils::menuItemWithIcon(
            "Copy Server ID", Utils::MenuVisualIcon::fromGlyph(ICON_FA_TAG))) {
      action = makeContextAction(
          ContextActions::CopyTextAction{
              .text = std::to_string(item.getServerId()),
              .status_message = "Item ID copied to clipboard!"},
          item.getInstanceId(), stack_index, is_ground, sid);
    }
    if (has_cid &&
        Utils::menuItemWithIcon(
            "Copy Client ID",
            Utils::MenuVisualIcon::fromGlyph(ICON_FA_ID_CARD))) {
      action = makeContextAction(
          ContextActions::CopyTextAction{
              .text = std::to_string(cid),
              .status_message = "Item client ID copied to clipboard!"},
          item.getInstanceId(), stack_index, is_ground, sid);
    }
    if (has_pos &&
        Utils::menuItemWithIcon(
            "Copy Position",
            Utils::MenuVisualIcon::fromGlyph(ICON_FA_LOCATION_DOT))) {
      action = makeContextAction(
          ContextActions::CopyTextAction{
              .text = formatCopyPosition(ctx.tile_pos),
              .status_message = "Position copied to clipboard!"},
          item.getInstanceId(), stack_index, is_ground, sid);
    }
  }

  ImGui::Separator();
  const char *ground_tip =
      is_ground ? "Ground items cannot be reordered" : nullptr;
  if (Utils::menuItemWithIcon("Move Up",
                              Utils::MenuVisualIcon::fromGlyph(ICON_FA_ARROW_UP),
                              nullptr, false, can_move_up)) {
    action = makeRowAction(TileStackActionKind::MoveUp, item, stack_index,
                           is_ground);
  }
  if (!can_move_up && ground_tip) {
    Utils::SetTooltipOnHover(ground_tip, ImGuiHoveredFlags_AllowWhenDisabled);
  }
  if (Utils::menuItemWithIcon(
          "Move Down", Utils::MenuVisualIcon::fromGlyph(ICON_FA_ARROW_DOWN),
          nullptr, false, can_move_down)) {
    action = makeRowAction(TileStackActionKind::MoveDown, item, stack_index,
                           is_ground);
  }
  if (!can_move_down && ground_tip) {
    Utils::SetTooltipOnHover(ground_tip, ImGuiHoveredFlags_AllowWhenDisabled);
  }
  if (Utils::menuItemWithIcon("Delete",
                              Utils::MenuVisualIcon::fromGlyph(ICON_FA_TRASH))) {
    action = makeRowAction(TileStackActionKind::Delete, item, stack_index,
                           is_ground);
  }

  if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
    pressed_submenu_header_id = 0;
  }
  ImGui::EndPopup();
}

void renderCreatureContextMenu(const Domain::Creature &creature,
                               const TileStackRenderContext &ctx,
                               TileStackAction &action) {
  if (!ImGui::BeginPopupContextItem("##CreatureRowCtx")) return;

  if (Utils::menuItemWithIcon(
          "Properties...", Utils::MenuVisualIcon::fromGlyph(ICON_FA_SLIDERS))) {
    action = TileStackAction{
        .kind = TileStackActionKind::OpenCreatureProperties,
        .item_instance_id = creature.getInstanceId(),
    };
  }

  const auto brush_sel =
      ctx.tile
          ? Services::Properties::EntityBrushResolver::
                resolveCreatureBrushSelection(*ctx.tile, creature, ctx.brushes,
                                              ctx.brush_controller)
          : std::nullopt;
  const auto brush_icon =
      brush_sel.has_value()
          ? resolveSelectionIcon(*brush_sel, ICON_FA_DRAGON, ctx.client_data,
                                 ctx.sprite_manager, ctx.technical_items)
          : Utils::MenuVisualIcon::fromGlyph(ICON_FA_DRAGON);
  if (Utils::menuItemWithIcon("Select Creature Brush", brush_icon, nullptr,
                              false, brush_sel.has_value()) &&
      brush_sel.has_value()) {
    action = makeContextAction(
        ContextActions::SelectBrushCandidateAction{.selection = *brush_sel},
        creature.getInstanceId());
  }
  if (!brush_sel.has_value()) {
    Utils::SetTooltipOnHover("No matching creature brush registered",
                             ImGuiHoveredFlags_AllowWhenDisabled);
  }

  ImGui::Separator();
  if (!creature.name.empty() &&
      Utils::menuItemWithIcon(
          "Copy Name", Utils::MenuVisualIcon::fromGlyph(ICON_FA_FILE_LINES))) {
    action = makeContextAction(
        ContextActions::CopyTextAction{
            .text = creature.name,
            .status_message = "Creature name copied to clipboard!"},
        creature.getInstanceId());
  }
  if (ctx.tile_pos.isValid() &&
      Utils::menuItemWithIcon(
          "Copy Position",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_LOCATION_DOT))) {
    action = makeContextAction(
        ContextActions::CopyTextAction{
            .text = formatCopyPosition(ctx.tile_pos),
            .status_message = "Position copied to clipboard!"},
        creature.getInstanceId());
  }

  ImGui::Separator();
  if (Utils::menuItemWithIcon(
          "Delete Creature", Utils::MenuVisualIcon::fromGlyph(ICON_FA_TRASH))) {
    action = TileStackAction{
        .kind = TileStackActionKind::DeleteCreature,
        .item_instance_id = creature.getInstanceId(),
    };
  }
  ImGui::EndPopup();
}

void renderSpawnContextMenu(const Domain::Spawn &spawn,
                            const TileStackRenderContext &ctx,
                            TileStackAction &action) {
  if (!ImGui::BeginPopupContextItem("##SpawnRowCtx")) return;

  if (Utils::menuItemWithIcon(
          "Properties...", Utils::MenuVisualIcon::fromGlyph(ICON_FA_SLIDERS))) {
    action = TileStackAction{
        .kind = TileStackActionKind::OpenSpawnProperties,
        .item_instance_id = spawn.getInstanceId(),
    };
  }

  const auto brush_sel =
      ctx.tile
          ? Services::Properties::EntityBrushResolver::
                resolveSpawnBrushSelection(*ctx.tile, ctx.brushes,
                                           ctx.brush_controller)
          : std::nullopt;
  const auto spawn_icon = Utils::MenuVisualIcon::fromIndicator(
      Core::TileIndicatorType::Spawn, ICON_FA_CROSSHAIRS);
  if (Utils::menuItemWithIcon("Select Spawn Brush", spawn_icon, nullptr, false,
                              brush_sel.has_value()) &&
      brush_sel.has_value()) {
    action = makeContextAction(
        ContextActions::SelectBrushCandidateAction{.selection = *brush_sel},
        spawn.getInstanceId());
  }
  if (!brush_sel.has_value()) {
    Utils::SetTooltipOnHover("Spawn brush unavailable",
                             ImGuiHoveredFlags_AllowWhenDisabled);
  }

  ImGui::Separator();
  if (ctx.tile_pos.isValid() &&
      Utils::menuItemWithIcon(
          "Copy Position",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_LOCATION_DOT))) {
    action = makeContextAction(
        ContextActions::CopyTextAction{
            .text = formatCopyPosition(ctx.tile_pos),
            .status_message = "Position copied to clipboard!"},
        spawn.getInstanceId());
  }

  ImGui::Separator();
  if (Utils::menuItemWithIcon(
          "Delete Spawn", Utils::MenuVisualIcon::fromGlyph(ICON_FA_TRASH))) {
    action = TileStackAction{
        .kind = TileStackActionKind::DeleteSpawn,
        .item_instance_id = spawn.getInstanceId(),
    };
  }
  ImGui::EndPopup();
}

void renderMarkerContextMenu(const char *name_status_subject,
                             const std::string &name,
                             const Domain::Position &tile_pos,
                             TileStackAction &action) {
  if (!ImGui::BeginPopupContextItem("##MarkerRowCtx")) return;
  if (!name.empty() &&
      Utils::menuItemWithIcon(
          "Copy Name", Utils::MenuVisualIcon::fromGlyph(ICON_FA_FILE_LINES))) {
    action = makeContextAction(ContextActions::CopyTextAction{
        .text = name,
        .status_message = std::format("{} name copied to clipboard!",
                                      name_status_subject)});
  }
  if (tile_pos.isValid() &&
      Utils::menuItemWithIcon(
          "Copy Position",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_LOCATION_DOT))) {
    action = makeContextAction(ContextActions::CopyTextAction{
        .text = formatCopyPosition(tile_pos),
        .status_message = "Position copied to clipboard!"});
  }
  ImGui::EndPopup();
}

} // namespace MapEditor::UI::Properties::TileStackContextMenu
