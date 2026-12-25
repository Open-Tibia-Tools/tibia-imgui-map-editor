#include "MapContextMenu.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/DoorBrush.h"
#include "Core/IMapDocumentView.h"
#include "Core/INotificationSink.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/House.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Utils/BrushPreviewResolver.h"
#include "UI/Utils/IconTextureCache.h"
#include "UI/Utils/MenuIconWidgets.h"
#include "UI/Utils/PreviewUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <format>
#include <imgui.h>
#include <optional>
#include <string>
#include <string_view>

#include "MapContextMenuHelpers.h"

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

void showSelectedBrushToast(Core::INotificationSink *notification_sink,
                            std::string_view selected_brush) {
  if (selected_brush.empty()) {
    Core::notifyWarning(notification_sink,
                        "No matching brush found for this tile", 2500);
    return;
  }
  Core::notifySuccess(notification_sink,
                      std::format("Selected brush: {}", selected_brush), 2000);
}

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

[[nodiscard]] Utils::MenuVisualIcon makeTextureIcon(
    const Rendering::Texture *texture, const char *fallbackGlyph) noexcept {
  if (!texture || !texture->isValid()) {
    return Utils::MenuVisualIcon::fromGlyph(fallbackGlyph);
  }
  return Utils::MenuVisualIcon::fromTexture(
      static_cast<ImTextureID>(static_cast<uintptr_t>(texture->id())),
      static_cast<float>(std::max<uint32_t>(1u, texture->getWidth())),
      static_cast<float>(std::max<uint32_t>(1u, texture->getHeight())),
      fallbackGlyph);
}

[[nodiscard]] Utils::MenuVisualIcon makeCachedPngIcon(
    const IconTextureCache *iconCache, const char *assetName,
    const char *fallbackGlyph) {
  if (!iconCache || !assetName) {
    return Utils::MenuVisualIcon::fromGlyph(fallbackGlyph);
  }
  const auto info = iconCache->getIcon(assetName);
  if (info.textureId == ImTextureID{}) {
    return Utils::MenuVisualIcon::fromGlyph(fallbackGlyph);
  }
  return Utils::MenuVisualIcon::fromTexture(
      info.textureId, static_cast<float>(std::max<uint32_t>(1u, info.width)),
      static_cast<float>(std::max<uint32_t>(1u, info.height)), fallbackGlyph);
}

[[nodiscard]] Utils::MenuVisualIcon resolveItemVisualIcon(
    uint16_t serverId, Services::ClientDataService *clientData,
    Services::SpriteManager *spriteManager,
    const Services::TechnicalItemRegistry *techItems,
    const char *fallbackGlyph) {
  if (serverId == 0 || !clientData) {
    return Utils::MenuVisualIcon::fromGlyph(fallbackGlyph);
  }
  const Domain::ItemType *itemType =
      clientData->getItemTypeByServerId(serverId);
  if (const auto ind =
          Utils::resolveItemIndicator(itemType, clientData, techItems);
      ind != Core::TileIndicatorType::None) {
    return Utils::MenuVisualIcon::fromIndicator(ind, fallbackGlyph);
  }
  if (spriteManager && itemType) {
    if (auto *tex = Utils::GetItemPreview(*spriteManager, itemType);
        tex && tex->isValid()) {
      return makeTextureIcon(tex, fallbackGlyph);
    }
  }
  return Utils::MenuVisualIcon::fromGlyph(fallbackGlyph);
}

[[nodiscard]] Utils::MenuVisualIcon resolveCandidateVisualIcon(
    const MapContextMenu::BrushCandidate &candidate, BrushPickMode mode,
    const char *fallbackGlyph, const Core::IMapDocumentView *document,
    Services::SpriteManager *spriteManager, const IconTextureCache *iconCache,
    const Services::TechnicalItemRegistry *techItems) {
  const auto &sel = candidate.selection;
  auto *clientData = document ? document->getClientData() : nullptr;

  if (mode == BrushPickMode::Raw || sel.rawItemId.has_value()) {
    const uint16_t sid = sel.rawItemId.value_or(sel.previewItemId.value_or(0u));
    return resolveItemVisualIcon(sid, clientData, spriteManager, techItems,
                                 fallbackGlyph);
  }

  if (mode == BrushPickMode::Spawn) {
    if (auto png = makeCachedPngIcon(iconCache, "place_spawn", fallbackGlyph);
        png.hasCustomVisual()) {
      return png;
    }
    return Utils::MenuVisualIcon::fromIndicator(Core::TileIndicatorType::Spawn,
                                                fallbackGlyph);
  }

  if (mode == BrushPickMode::House) {
    bool isGuildhall = false;
    if (document && document->getMap() && sel.houseId.has_value()) {
      if (const auto *house = document->getMap()->getHouse(*sel.houseId)) {
        isGuildhall = house->is_guildhall;
      }
    }
    return Utils::MenuVisualIcon::fromIndicator(
        isGuildhall ? Core::TileIndicatorType::GuildHall
                    : Core::TileIndicatorType::House,
        fallbackGlyph);
  }

  if (mode == BrushPickMode::HouseExit) {
    return Utils::MenuVisualIcon::fromIndicator(
        Core::TileIndicatorType::HouseEntry, fallbackGlyph);
  }

  if (mode == BrushPickMode::Door) {
    if (sel.previewItemId.has_value()) {
      if (auto itemIcon = resolveItemVisualIcon(*sel.previewItemId, clientData,
                                                spriteManager, techItems,
                                                fallbackGlyph);
          itemIcon.hasCustomVisual()) {
        return itemIcon;
      }
    }
    if (const auto *doorBrush = Brushes::asBrush<Brushes::DoorBrush>(sel.brush)) {
      if (auto png = makeCachedPngIcon(
              iconCache, doorIconAssetName(doorBrush->getDoorType()),
              fallbackGlyph);
          png.hasCustomVisual()) {
        return png;
      }
    }
  }

  // For multi-tile/aligned brushes (Doodad, Wall, Border, Carpet, Table,
  // Ground, Creature), intentionally prefer the brush's canonical palette
  // preview over a single tile sub-piece (e.g. tiny border corner or composite
  // fragment); fall back to `previewItemId` only when the brush has no texture.
  if (sel.brush) {
    if (const auto ind =
            Utils::resolveBrushIndicator(sel.brush, clientData, techItems);
        ind != Core::TileIndicatorType::None) {
      return Utils::MenuVisualIcon::fromIndicator(ind, fallbackGlyph);
    }
    const auto preview =
        Utils::ResolveBrushPreview(sel.brush, clientData, spriteManager, false, 0);
    if (preview.texture && preview.texture->isValid()) {
      return makeTextureIcon(preview.texture, fallbackGlyph);
    }
  }

  if (sel.previewItemId.has_value()) {
    if (auto itemIcon = resolveItemVisualIcon(*sel.previewItemId, clientData,
                                              spriteManager, techItems,
                                              fallbackGlyph);
        itemIcon.hasCustomVisual()) {
      return itemIcon;
    }
  }

  return Utils::MenuVisualIcon::fromGlyph(fallbackGlyph);
}

} // namespace

void MapContextMenu::renderItemActions(
    Core::IMapDocumentView *document,
    const Core::ISessionHistoryView *history) {
  if (!has_single_selection_context_ || !current_tile_) {
    return;
  }

  const auto *active_item = getActiveItem(
      current_tile_, getTopSelectedItem(history, current_tile_, position_));
  const auto *selected_item = selected_item_ ? selected_item_ : active_item;
  Domain::Item *mutable_selected_item =
      getMutableActiveItem(document, position_, selected_item);
  const auto *client_data = document ? document->getClientData() : nullptr;
  const auto *selected_type =
      selected_item
          ? (selected_item->getType()
                 ? selected_item->getType()
                 : (client_data ? client_data->getItemTypeByServerId(
                                      selected_item->getServerId())
                                : nullptr))
          : nullptr;
  const bool can_rotate =
      selected_item &&
      ((can_rotate_item_callback_ &&
        can_rotate_item_callback_(position_, selected_item)) ||
       (selected_type && selected_type->rotateTo != 0));
  const auto door_state =
      door_state_callback_ ? door_state_callback_(position_, selected_item)
                           : std::nullopt;
  const bool can_switch_door =
      selected_item &&
      (can_switch_door_callback_ &&
       can_switch_door_callback_(position_, selected_item));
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
    copyTextToClipboard(std::to_string(selected_item->getServerId()),
                        "Item ID copied to clipboard!", notification_sink_);
  }

  if (selected_item &&
      Utils::menuItemWithIcon(
          "Copy Item Client ID",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_ID_CARD))) {
    copyTextToClipboard(std::to_string(selected_item->getClientId()),
                        "Item client ID copied to clipboard!",
                        notification_sink_);
  }

  if (selected_item && has_name &&
      Utils::menuItemWithIcon(
          "Copy Item Name",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_FILE_LINES))) {
    copyTextToClipboard(selected_type->name, "Item name copied to clipboard!",
                        notification_sink_);
  }

  const auto search_target = resolveContextSearchTarget(
      current_tile_, selected_item,
      getSelectionContextType(history, position_));

  if (search_target.hasItem() && search_item_on_map_callback_ &&
      Utils::menuItemWithIcon(
          "Find Item on Map",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_MAGNIFYING_GLASS_LOCATION))) {
    search_item_on_map_callback_(search_target.item_server_id);
  }

  if (search_target.hasCreature() && search_creature_on_map_callback_ &&
      Utils::menuItemWithIcon(
          "Find Creature on Map",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_MAGNIFYING_GLASS_LOCATION))) {
    search_creature_on_map_callback_(std::string(search_target.creature_name));
  }

  if (can_rotate &&
      Utils::menuItemWithIcon(
          "Rotate Item",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_ROTATE_RIGHT))) {
    const bool rotated =
        rotate_item_callback_ && rotate_item_callback_(position_, selected_item);
    if (!rotated && mutable_selected_item && selected_type &&
        selected_type->rotateTo != 0) {
      mutable_selected_item->setServerId(selected_type->rotateTo);
      if (document && document->getMap()) {
        if (auto *tile = document->getMap()->getTile(position_)) {
          tile->markDirty();
        }
      }
      if (document) {
        const std::array<Domain::Position, 1> mutated{position_};
        document->notifyTilesMutated(mutated);
      }
    }
  }

  if (has_creature && rotate_creature_callback_ &&
      Utils::menuItemWithIcon(
          "Rotate Creature",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_ROTATE_RIGHT))) {
    rotate_creature_callback_(position_);
  }

  const char *doorActionLabel = "Switch Door";
  const char *doorActionIcon = ICON_FA_DOOR_OPEN;
  if (door_state.has_value()) {
    doorActionLabel = *door_state ? "Close Door" : "Open Door";
    doorActionIcon = *door_state ? ICON_FA_DOOR_CLOSED : ICON_FA_DOOR_OPEN;
  }

  if (Utils::menuItemWithIcon(
          doorActionLabel, Utils::MenuVisualIcon::fromGlyph(doorActionIcon),
          nullptr, false, can_switch_door)) {
    if (!switch_door_callback_ ||
        !switch_door_callback_(position_, selected_item)) {
      Core::notifyWarning(notification_sink_, "Item is not a door", 2500);
    }
  }

  if (destination &&
      Utils::menuItemWithIcon(
          "Go To Destination",
          Utils::MenuVisualIcon::fromGlyph(ICON_FA_ARROW_UP_RIGHT_FROM_SQUARE))) {
    if (goto_callback_) {
      goto_callback_(*destination);
    }
  }
}

void MapContextMenu::renderBrushCandidateSubmenu(
    const char *label, const char *category_icon, BrushPickMode mode,
    const BrushCandidateGroup &group, const Core::IMapDocumentView *document) {
  if (group.empty()) {
    return;
  }
  const size_t primaryIdx = group.resolvedPrimaryIndex();
  const auto &primaryCand = group.candidates[primaryIdx];
  const auto headerIcon = resolveCandidateVisualIcon(
      primaryCand, mode, category_icon, document, sprite_manager_,
      icon_texture_cache_, technical_items_);
  const auto res = Utils::beginClickableMenuWithIcon(
      label, headerIcon, pressed_submenu_header_id_);

  if (res.headerClicked && select_brush_candidate_callback_) {
    showSelectedBrushToast(
        notification_sink_,
        select_brush_candidate_callback_(primaryCand.selection));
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
    const char *rowLabel = cand.name.empty() ? "(unnamed)" : cand.name.c_str();
    const bool isPrimary = (idx == primaryIdx);
    if (Utils::menuItemWithIcon(rowLabel, icon, nullptr, isPrimary) &&
        select_brush_candidate_callback_) {
      showSelectedBrushToast(notification_sink_,
                             select_brush_candidate_callback_(cand.selection));
    }
    ImGui::PopID();
  }
  ImGui::EndMenu();
}

void MapContextMenu::renderBrushSelectionActions(
    const Core::IMapDocumentView *document,
    const Core::ISessionHistoryView *history) {
  const bool callbacks_ready =
      static_cast<bool>(get_brush_candidates_callback_) &&
      static_cast<bool>(select_brush_candidate_callback_);
  if (!callbacks_ready || !current_tile_ || !has_single_selection_context_) {
    return;
  }

  const auto brush_context =
      buildBrushMenuContext(document, history, current_tile_, position_);
  const Domain::ChunkedMap *map = document ? document->getMap() : nullptr;
  const uint32_t map_rev = map ? map->getRevision() : 0u;
  const uint64_t map_epoch = document ? document->getMapMutationEpoch() : 0u;
  const uint64_t brush_epoch =
      brush_registry_ ? brush_registry_->getMutationEpoch() : 0u;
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
      const auto *preferredItem =
          getPreferredBrushItem(option.mode, brush_context);
      cached_candidates_[i] =
          get_brush_candidates_callback_(position_, preferredItem, option.mode);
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

    if (group.size() == 1) {
      const auto &onlyCand = group.candidates.front();
      const auto icon = resolveCandidateVisualIcon(
          onlyCand, option.mode, option.icon, document, sprite_manager_,
          icon_texture_cache_, technical_items_);
      if (Utils::menuItemWithIcon(option.label, icon)) {
        showSelectedBrushToast(
            notification_sink_,
            select_brush_candidate_callback_(onlyCand.selection));
      }
    } else {
      renderBrushCandidateSubmenu(option.label, option.icon, option.mode, group,
                                  document);
    }
  }
}

} // namespace MapEditor::UI
