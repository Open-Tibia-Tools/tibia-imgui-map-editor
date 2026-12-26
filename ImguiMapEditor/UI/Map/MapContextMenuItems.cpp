#include "UI/Map/MapContextMenu.h"

#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Helpers/DoorResolveUtils.h"
#include "Brushes/Types/DoorBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/TileActionService.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "UI/Helpers/RawItemFormatting.h"
#include "UI/Map/MapContextMenuHelpers.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Utils/BrushPreviewResolver.h"
#include "UI/Utils/IconTextureCache.h"
#include "UI/Utils/MenuIconWidgets.h"
#include "UI/Utils/PreviewUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <imgui.h>
#include <optional>
#include <string>

namespace MapEditor::UI {

namespace {

struct BrushOptionSpec {
  const char *label;
  const char *icon;
  BrushPickMode mode;
};

constexpr std::array<BrushOptionSpec, MapContextMenu::kBrushOptionCount>
    kBrushOptions{{
        {"Select Creature", ICON_FA_DRAGON, BrushPickMode::Creature},
        {"Select Spawn", ICON_FA_FIRE, BrushPickMode::Spawn},
        {"Select RAW", ICON_FA_CUBE, BrushPickMode::Raw},
        {"Select Wallbrush", ICON_FA_DUNGEON, BrushPickMode::Wall},
        {"Select Wall Decoration", ICON_FA_PAINT_ROLLER,
         BrushPickMode::WallDecoration},
        {"Select Carpetbrush", ICON_FA_RUG, BrushPickMode::Carpet},
        {"Select Borderbrush", ICON_FA_BORDER_ALL, BrushPickMode::Border},
        {"Select Tablebrush", ICON_FA_TABLE, BrushPickMode::Table},
        {"Select Doodadbrush", ICON_FA_TREE, BrushPickMode::Doodad},
        {"Select Doorbrush", ICON_FA_DOOR_CLOSED, BrushPickMode::Door},
        {"Select Groundbrush", ICON_FA_LAYER_GROUP, BrushPickMode::Ground},
        {"Select Collection", ICON_FA_BOXES_STACKED, BrushPickMode::Collection},
        {"Select House", ICON_FA_HOUSE, BrushPickMode::House},
        {"Select House Exit", ICON_FA_RIGHT_FROM_BRACKET,
         BrushPickMode::HouseExit},
    }};

[[nodiscard]] const char *doorIconAssetName(Brushes::DoorType type) noexcept {
  switch (type) {
  case Brushes::DoorType::Normal:
    return "door_normal";
  case Brushes::DoorType::NormalAlt:
    return "door_normal_alt";
  case Brushes::DoorType::Locked:
    return "door_locked";
  case Brushes::DoorType::Quest:
    return "door_quest";
  case Brushes::DoorType::Magic:
    return "door_magic";
  case Brushes::DoorType::Archway:
    return "door_archway";
  case Brushes::DoorType::Window:
    return "window_normal";
  case Brushes::DoorType::HatchWindow:
    return "window_hatch";
  case Brushes::DoorType::Undefined:
    return nullptr;
  }
  return nullptr;
}

[[nodiscard]] Utils::MenuVisualIcon
makeTextureIcon(const Rendering::Texture *texture,
                const char *fallback_glyph) noexcept {
  if (!texture || !texture->isValid()) {
    return Utils::MenuVisualIcon::fromGlyph(fallback_glyph);
  }
  return Utils::MenuVisualIcon::fromTexture(
      static_cast<ImTextureID>(static_cast<uintptr_t>(texture->id())),
      static_cast<float>(std::max<uint32_t>(1u, texture->getWidth())),
      static_cast<float>(std::max<uint32_t>(1u, texture->getHeight())),
      fallback_glyph);
}

[[nodiscard]] Utils::MenuVisualIcon
makeCachedPngIcon(const IconTextureCache *icon_cache, const char *asset_name,
                  const char *fallback_glyph) {
  if (!icon_cache || !asset_name) {
    return Utils::MenuVisualIcon::fromGlyph(fallback_glyph);
  }
  const auto info = icon_cache->getIcon(asset_name);
  if (info.textureId == ImTextureID{}) {
    return Utils::MenuVisualIcon::fromGlyph(fallback_glyph);
  }
  return Utils::MenuVisualIcon::fromTexture(
      info.textureId, static_cast<float>(std::max<uint32_t>(1u, info.width)),
      static_cast<float>(std::max<uint32_t>(1u, info.height)), fallback_glyph);
}

[[nodiscard]] Utils::MenuVisualIcon resolveItemVisualIcon(
    uint16_t server_id, Services::ClientDataService *client_data,
    Services::SpriteManager *sprite_manager,
    const Services::TechnicalItemRegistry *tech_items,
    const char *fallback_glyph) {
  if (server_id == 0u || !client_data) {
    return Utils::MenuVisualIcon::fromGlyph(fallback_glyph);
  }
  const Domain::ItemType *item_type =
      client_data->getItemTypeByServerId(server_id);
  if (const auto ind =
          Utils::resolveItemIndicator(item_type, client_data, tech_items);
      ind != Core::TileIndicatorType::None) {
    return Utils::MenuVisualIcon::fromIndicator(ind, fallback_glyph);
  }
  if (sprite_manager && item_type) {
    if (auto *tex = Utils::GetItemPreview(*sprite_manager, item_type);
        tex && tex->isValid()) {
      return makeTextureIcon(tex, fallback_glyph);
    }
  }
  return Utils::MenuVisualIcon::fromGlyph(fallback_glyph);
}

[[nodiscard]] Utils::MenuVisualIcon resolveCandidateVisualIcon(
    const MapContextMenu::BrushCandidate &candidate, BrushPickMode mode,
    const char *fallback_glyph, const Core::IMapDocumentView *document,
    Services::SpriteManager *sprite_manager, const IconTextureCache *icon_cache,
    const Services::TechnicalItemRegistry *tech_items) {
  const auto &sel = candidate.selection;
  auto *client_data = document ? document->getClientData() : nullptr;

  if (mode == BrushPickMode::Raw || sel.rawItemId.has_value()) {
    const uint16_t sid = sel.rawItemId.value_or(sel.previewItemId.value_or(0u));
    return resolveItemVisualIcon(sid, client_data, sprite_manager, tech_items,
                                 fallback_glyph);
  }

  if (mode == BrushPickMode::Spawn) {
    if (auto png = makeCachedPngIcon(icon_cache, "place_spawn", fallback_glyph);
        png.hasCustomVisual()) {
      return png;
    }
    return Utils::MenuVisualIcon::fromIndicator(Core::TileIndicatorType::Spawn,
                                                fallback_glyph);
  }

  if (mode == BrushPickMode::House) {
    bool is_guildhall = false;
    if (document && document->getMap() && sel.houseId.has_value()) {
      if (const auto *house = document->getMap()->getHouse(*sel.houseId)) {
        is_guildhall = house->is_guildhall;
      }
    }
    return Utils::MenuVisualIcon::fromIndicator(
        is_guildhall ? Core::TileIndicatorType::GuildHall
                     : Core::TileIndicatorType::House,
        fallback_glyph);
  }

  if (mode == BrushPickMode::HouseExit) {
    return Utils::MenuVisualIcon::fromIndicator(
        Core::TileIndicatorType::HouseEntry, fallback_glyph);
  }

  if (mode == BrushPickMode::Door) {
    if (sel.previewItemId.has_value()) {
      if (auto item_icon = resolveItemVisualIcon(
              *sel.previewItemId, client_data, sprite_manager, tech_items,
              fallback_glyph);
          item_icon.hasCustomVisual()) {
        return item_icon;
      }
    }
    if (const auto *door_brush =
            Brushes::asBrush<Brushes::DoorBrush>(sel.brush)) {
      if (auto png = makeCachedPngIcon(
              icon_cache, doorIconAssetName(door_brush->getDoorType()),
              fallback_glyph);
          png.hasCustomVisual()) {
        return png;
      }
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
    if (auto item_icon = resolveItemVisualIcon(*sel.previewItemId, client_data,
                                               sprite_manager, tech_items,
                                               fallback_glyph);
        item_icon.hasCustomVisual()) {
      return item_icon;
    }
  }

  return Utils::MenuVisualIcon::fromGlyph(fallback_glyph);
}

[[nodiscard]] MapContextMenu::BrushCandidateGroup
resolveCandidateGroup(const Brushes::BrushController &brush_controller,
                      const Domain::Tile &tile,
                      const Services::ClientDataService *client_data,
                      const Domain::Item *preferred_item, BrushPickMode mode) {
  const auto *registry = brush_controller.getBrushRegistry();
  auto resolved =
      brush_controller.resolveBrushesFromTile(tile, mode, preferred_item);
  MapContextMenu::BrushCandidateGroup out;
  out.primaryIndex = resolved.primaryIndex;
  out.candidates.reserve(resolved.candidates.size());
  for (auto &sel : resolved.candidates) {
    std::string display_name;
    if (sel.rawItemId.has_value()) {
      const Domain::ItemType *item_type =
          client_data ? client_data->getItemTypeByServerId(*sel.rawItemId)
                      : nullptr;
      display_name = UI::formatRawDisplayName(*sel.rawItemId, item_type);
    } else if (sel.mode == Brushes::BrushPickMode::House ||
               sel.mode == Brushes::BrushPickMode::HouseExit) {
      display_name = sel.displayName;
    } else if (sel.brush) {
      const auto meta =
          UI::resolveBrushDisplayMeta(sel.brush, registry, client_data);
      display_name =
          meta.displayName.empty() ? sel.brush->getName() : meta.displayName;
    } else {
      display_name = sel.displayName;
    }
    out.candidates.push_back(MapContextMenu::BrushCandidate{
        .selection = std::move(sel), .name = std::move(display_name)});
  }
  return out;
}

[[nodiscard]] std::optional<bool>
queryDoorOpenState(const Domain::Tile *tile, const Domain::Item *item,
                   const Brushes::BrushController *brush_controller,
                   const Brushes::BrushRegistry *registry,
                   const Domain::Position &pos) {
  if (!tile || !item) {
    return std::nullopt;
  }
  if (brush_controller) {
    return brush_controller->getDoorOpenStateAt(pos, item);
  }
  if (!registry || item->getServerId() == 0u || item->getServerId() > 0xFFFFu) {
    return std::nullopt;
  }
  const auto resolved = Brushes::resolveDoorTarget(tile, registry, item);
  if (!resolved.wallBrush || resolved.item != item) {
    return std::nullopt;
  }
  if (const auto door = resolved.wallBrush->findDoorForItem(
          static_cast<uint16_t>(item->getServerId()))) {
    return door->isOpen;
  }
  return std::nullopt;
}

} // namespace

void MapContextMenu::renderItemActions(
    const RenderContext &ctx,
    const Services::Properties::ContextMenuTargetInfo &target_info,
    MapContextAction &out_action) {
  if (!has_single_selection_context_ || !current_tile_ || !ctx.document ||
      !ctx.document->getMap()) {
    return;
  }

  const Domain::ChunkedMap &map = *ctx.document->getMap();
  const auto *client_data = ctx.document->getClientData();
  const auto *item_store =
      client_data ? &client_data->getItemDefinitionStore() : nullptr;

  const auto *active_item =
      target_info.active_item
          ? target_info.active_item
          : getActiveItem(current_tile_,
                          getTopSelectedItem(ctx.history, current_tile_,
                                             position_));
  const auto *selected_item = selected_item_ ? selected_item_ : active_item;
  const auto *selected_type =
      selected_item
          ? (selected_item->getType()
                 ? selected_item->getType()
                 : (client_data ? client_data->getItemTypeByServerId(
                                      selected_item->getServerId())
                                : nullptr))
          : nullptr;

  const Services::Properties::PropertyTarget item_target{
      .kind = Services::Properties::PropertyTargetKind::Item,
      .pos = position_,
      .instance_id = selected_item ? selected_item->getInstanceId() : 0u,
  };

  const bool can_rotate =
      selected_item != nullptr &&
      (Services::Properties::TileActionService::planItemRotate(map, item_target,
                                                               item_store)
           .has_changes ||
       (ctx.brush_controller &&
        ctx.brush_controller->canRotateItemAt(position_, selected_item)));

  const auto *effective_registry =
      brush_registry_
          ? brush_registry_
          : (ctx.brush_controller ? ctx.brush_controller->getBrushRegistry()
                                  : nullptr);
  const auto door_state = queryDoorOpenState(
      current_tile_, selected_item, ctx.brush_controller, effective_registry,
      position_);
  const bool can_switch_door =
      selected_item != nullptr &&
      Services::Properties::TileActionService::planDoorSwitch(
          map, item_target, effective_registry, client_data)
          .has_changes;

  const bool has_name = selected_type && !selected_type->name.empty();
  const auto *destination =
      selected_item ? selected_item->getTeleportDestination() : nullptr;
  const bool has_spawn = current_tile_->hasSpawn();
  const bool has_creature = current_tile_->hasCreature();

  if (!selected_item && !has_spawn && !has_creature) {
    return;
  }

  if (selected_item &&
      Utils::menuItemWithIcon("Copy Server ID",
                              Utils::MenuVisualIcon::fromGlyph(ICON_FA_TAG))) {
    out_action = ContextActions::CopyTextAction{
        .text = std::to_string(selected_item->getServerId()),
        .toast_message = "Item ID copied to clipboard!"};
  }

  if (selected_item &&
      Utils::menuItemWithIcon(
          "Copy Item Client ID",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_ID_CARD))) {
    out_action = ContextActions::CopyTextAction{
        .text = std::to_string(selected_item->getClientId()),
        .toast_message = "Item client ID copied to clipboard!"};
  }

  if (selected_item && has_name &&
      Utils::menuItemWithIcon(
          "Copy Item Name",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_FILE_LINES))) {
    out_action = ContextActions::CopyTextAction{
        .text = selected_type->name,
        .toast_message = "Item name copied to clipboard!"};
  }

  const auto search_target = resolveContextSearchTarget(
      current_tile_, selected_item,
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

  if (can_rotate &&
      Utils::menuItemWithIcon(
          "Rotate Item",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_ROTATE_RIGHT))) {
    out_action = ContextActions::RotateItemAction{
        .pos = position_, .instance_id = selected_item->getInstanceId()};
  }

  if (has_creature &&
      Utils::menuItemWithIcon(
          "Rotate Creature",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_ROTATE_RIGHT))) {
    out_action = ContextActions::RotateCreatureAction{.pos = position_};
  }

  const char *door_action_label = "Switch Door";
  const char *door_action_icon = ICON_FA_DOOR_OPEN;
  if (door_state.has_value()) {
    door_action_label = *door_state ? "Close Door" : "Open Door";
    door_action_icon = *door_state ? ICON_FA_DOOR_CLOSED : ICON_FA_DOOR_OPEN;
  }

  if (Utils::menuItemWithIcon(
          door_action_label,
          Utils::MenuVisualIcon::fromGlyph(door_action_icon), nullptr, false,
          can_switch_door) &&
      selected_item) {
    out_action = ContextActions::SwitchDoorAction{
        .pos = position_, .instance_id = selected_item->getInstanceId()};
  }

  if (destination &&
      Utils::menuItemWithIcon(
          "Go To Destination",
          Utils::MenuVisualIcon::fromGlyph(
              ICON_FA_ARROW_UP_RIGHT_FROM_SQUARE))) {
    out_action = ContextActions::GoToPositionAction{.destination = *destination};
  }
}

void MapContextMenu::renderBrushCandidateSubmenu(
    const char *label, const char *category_icon, BrushPickMode mode,
    const BrushCandidateGroup &group, const Core::IMapDocumentView *document,
    MapContextAction &out_action) {
  if (group.empty()) {
    return;
  }
  const size_t primary_idx = group.resolvedPrimaryIndex();
  const auto &primary_cand = group.candidates[primary_idx];
  const auto header_icon = resolveCandidateVisualIcon(
      primary_cand, mode, category_icon, document, sprite_manager_,
      icon_texture_cache_, technical_items_);
  const auto res = Utils::beginClickableMenuWithIcon(
      label, header_icon, pressed_submenu_header_id_);

  if (res.headerClicked) {
    out_action = ContextActions::SelectBrushCandidateAction{
        .selection = primary_cand.selection};
    ImGui::CloseCurrentPopup();
    if (res.menuOpen) {
      ImGui::EndMenu();
    }
    return;
  }

  if (!res.menuOpen) {
    return;
  }

  for (size_t idx = 0; idx < group.candidates.size(); ++idx) {
    const auto &cand = group.candidates[idx];
    ImGui::PushID(static_cast<int>(idx));
    const auto icon = resolveCandidateVisualIcon(
        cand, mode, category_icon, document, sprite_manager_,
        icon_texture_cache_, technical_items_);
    const char *row_label =
        cand.name.empty() ? "(unnamed)" : cand.name.c_str();
    const bool is_primary = (idx == primary_idx);
    if (Utils::menuItemWithIcon(row_label, icon, nullptr, is_primary)) {
      out_action = ContextActions::SelectBrushCandidateAction{
          .selection = cand.selection};
    }
    ImGui::PopID();
  }
  ImGui::EndMenu();
}

void MapContextMenu::renderBrushSelectionActions(const RenderContext &ctx,
                                                 MapContextAction &out_action) {
  if (!ctx.brush_controller || !current_tile_ ||
      !has_single_selection_context_) {
    return;
  }

  const auto brush_context =
      buildBrushMenuContext(ctx.document, ctx.history, current_tile_, position_);
  const Domain::ChunkedMap *map = ctx.document ? ctx.document->getMap() : nullptr;
  const auto *client_data = ctx.document ? ctx.document->getClientData() : nullptr;
  const uint32_t map_rev = map ? map->getRevision() : 0u;
  const uint64_t map_epoch =
      ctx.document ? ctx.document->getMapMutationEpoch() : 0u;
  const auto *effective_registry =
      brush_registry_ ? brush_registry_
                      : ctx.brush_controller->getBrushRegistry();
  const uint64_t brush_epoch =
      effective_registry ? effective_registry->getMutationEpoch() : 0u;
  const auto sel_type_key = static_cast<uint8_t>(brush_context.selection_type);

  if (!candidates_cache_valid_ || candidates_cache_map_ != map ||
      candidates_cache_pos_ != position_ ||
      candidates_cache_tile_ != current_tile_ ||
      candidates_cache_item_ != brush_context.active_item ||
      candidates_cache_sel_type_ != sel_type_key ||
      candidates_cache_map_rev_ != map_rev ||
      candidates_cache_map_epoch_ != map_epoch ||
      candidates_cache_brush_epoch_ != brush_epoch) {
    for (size_t i = 0; i < kBrushOptions.size(); ++i) {
      const auto &option = kBrushOptions[i];
      if (!shouldOfferBrushOption(option.mode, brush_context)) {
        cached_candidates_[i].clear();
        continue;
      }
      const auto *preferred_item =
          getPreferredBrushItem(option.mode, brush_context);
      cached_candidates_[i] = resolveCandidateGroup(
          *ctx.brush_controller, *current_tile_, client_data, preferred_item,
          option.mode);
    }
    candidates_cache_map_ = map;
    candidates_cache_pos_ = position_;
    candidates_cache_tile_ = current_tile_;
    candidates_cache_item_ = brush_context.active_item;
    candidates_cache_sel_type_ = sel_type_key;
    candidates_cache_map_rev_ = map_rev;
    candidates_cache_map_epoch_ = map_epoch;
    candidates_cache_brush_epoch_ = brush_epoch;
    candidates_cache_valid_ = true;
  }

  for (size_t i = 0; i < kBrushOptions.size(); ++i) {
    const auto &option = kBrushOptions[i];
    const auto &group = cached_candidates_[i];
    if (group.empty()) {
      continue;
    }

    if (group.size() == 1u) {
      const auto &only_cand = group.candidates.front();
      const auto icon = resolveCandidateVisualIcon(
          only_cand, option.mode, option.icon, ctx.document, sprite_manager_,
          icon_texture_cache_, technical_items_);
      if (Utils::menuItemWithIcon(option.label, icon)) {
        out_action = ContextActions::SelectBrushCandidateAction{
            .selection = only_cand.selection};
      }
    } else {
      renderBrushCandidateSubmenu(option.label, option.icon, option.mode, group,
                                  ctx.document, out_action);
    }
  }
}

} // namespace MapEditor::UI
