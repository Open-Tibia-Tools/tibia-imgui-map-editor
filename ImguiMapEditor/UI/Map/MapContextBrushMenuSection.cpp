#include "UI/Map/MapContextBrushMenuSection.h"

#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/House.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/EntityBrushResolver.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "UI/Helpers/RawItemFormatting.h"
#include "UI/Map/MapContextMenuHelpers.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Utils/BrushPreviewResolver.h"
#include "UI/Utils/MenuIconWidgets.h"
#include "UI/Utils/PreviewUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <imgui.h>
#include <optional>
#include <string>
#include <utility>

namespace MapEditor::UI {

namespace {

struct BrushOptionSpec {
  const char *label;
  const char *icon;
  Brushes::BrushPickMode mode;
};

constexpr std::array<BrushOptionSpec,
                     MapContextBrushMenuSection::kBrushOptionCount>
    kBrushOptions{{
        {"Select Creature", ICON_FA_DRAGON, Brushes::BrushPickMode::Creature},
        {"Select Spawn", ICON_FA_FIRE, Brushes::BrushPickMode::Spawn},
        {"Select RAW", ICON_FA_CUBE, Brushes::BrushPickMode::Raw},
        {"Select Wallbrush", ICON_FA_DUNGEON, Brushes::BrushPickMode::Wall},
        {"Select Wall Decoration", ICON_FA_PAINT_ROLLER,
         Brushes::BrushPickMode::WallDecoration},
        {"Select Carpetbrush", ICON_FA_RUG, Brushes::BrushPickMode::Carpet},
        {"Select Borderbrush", ICON_FA_BORDER_ALL,
         Brushes::BrushPickMode::Border},
        {"Select Tablebrush", ICON_FA_TABLE, Brushes::BrushPickMode::Table},
        {"Select Doodadbrush", ICON_FA_TREE, Brushes::BrushPickMode::Doodad},
        {"Select Doorbrush", ICON_FA_DOOR_CLOSED, Brushes::BrushPickMode::Door},
        {"Select Groundbrush", ICON_FA_LAYER_GROUP,
         Brushes::BrushPickMode::Ground},
        {"Select Collection", ICON_FA_BOXES_STACKED,
         Brushes::BrushPickMode::Collection},
        {"Select House", ICON_FA_HOUSE, Brushes::BrushPickMode::House},
        {"Select House Exit", ICON_FA_RIGHT_FROM_BRACKET,
         Brushes::BrushPickMode::HouseExit},
    }};

[[nodiscard]] Utils::MenuVisualIcon
makeTextureIcon(const Rendering::Texture *texture,
                const char *fallback_glyph) noexcept {
  if (!texture || !texture->isValid()) {
    return Utils::MenuVisualIcon::fromGlyph(fallback_glyph);
  }
  return Utils::MenuVisualIcon::fromTexture(
      Core::TextureHandle::fromUint(texture->id()),
      static_cast<float>(std::max<uint32_t>(1u, texture->getWidth())),
      static_cast<float>(std::max<uint32_t>(1u, texture->getHeight())),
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

[[nodiscard]] MapContextBrushMenuSection::BrushCandidateGroup
resolveCandidateGroup(const Brushes::BrushController &brush_controller,
                      const Domain::Tile &tile,
                      const Services::ClientDataService *client_data,
                      const Domain::Item *preferred_item,
                      Brushes::BrushPickMode mode) {
  const auto *registry = brush_controller.getBrushRegistry();
  auto resolved =
      Services::Properties::EntityBrushResolver::resolveTileBrushesForMode(
          tile, mode, preferred_item, registry, &brush_controller);
  MapContextBrushMenuSection::BrushCandidateGroup out;
  out.primaryIndex = resolved.primary_index;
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
    out.candidates.push_back(MapContextBrushMenuSection::BrushCandidate{
        .selection = std::move(sel), .name = std::move(display_name)});
  }
  return out;
}

} // namespace

void MapContextBrushMenuSection::invalidateCache() noexcept {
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

Utils::MenuVisualIcon MapContextBrushMenuSection::resolveCandidateIcon(
    const BrushCandidate &candidate, Brushes::BrushPickMode mode,
    const char *fallback_glyph, const BrushVisualIconContext &ctx) {
  const auto &sel = candidate.selection;
  const auto *client_data = ctx.document ? ctx.document->getClientData() : nullptr;

  if (mode == Brushes::BrushPickMode::Raw || sel.rawItemId.has_value()) {
    const uint16_t sid = sel.rawItemId.value_or(sel.previewItemId.value_or(0u));
    return resolveItemVisualIcon(sid, client_data, ctx.sprite_manager,
                                 ctx.technical_items, fallback_glyph);
  }

  if (mode == Brushes::BrushPickMode::Spawn) {
    const auto ind = sel.brush
                         ? Utils::resolveBrushIndicator(sel.brush, client_data,
                                                        ctx.technical_items)
                         : Core::TileIndicatorType::Spawn;
    return Utils::MenuVisualIcon::fromIndicator(
        ind != Core::TileIndicatorType::None ? ind
                                             : Core::TileIndicatorType::Spawn,
        fallback_glyph);
  }

  if (mode == Brushes::BrushPickMode::House) {
    bool is_guildhall = false;
    if (ctx.document && ctx.document->getMap() && sel.houseId.has_value()) {
      if (const auto *house = ctx.document->getMap()->getHouse(*sel.houseId)) {
        is_guildhall = house->is_guildhall;
      }
    }
    return Utils::MenuVisualIcon::fromIndicator(
        is_guildhall ? Core::TileIndicatorType::GuildHall
                     : Core::TileIndicatorType::House,
        fallback_glyph);
  }

  if (mode == Brushes::BrushPickMode::HouseExit) {
    return Utils::MenuVisualIcon::fromIndicator(
        Core::TileIndicatorType::HouseEntry, fallback_glyph);
  }

  auto resolveBrushFallback = [&]() -> std::optional<Utils::MenuVisualIcon> {
    if (!sel.brush) {
      return std::nullopt;
    }
    if (const auto ind = Utils::resolveBrushIndicator(sel.brush, client_data,
                                                      ctx.technical_items);
        ind != Core::TileIndicatorType::None) {
      return Utils::MenuVisualIcon::fromIndicator(ind, fallback_glyph);
    }
    const auto preview = Utils::ResolveBrushPreview(
        sel.brush, client_data, ctx.sprite_manager, false, 0);
    if (preview.texture && preview.texture->isValid()) {
      return makeTextureIcon(preview.texture, fallback_glyph);
    }
    return std::nullopt;
  };

  if (mode == Brushes::BrushPickMode::Door) {
    if (sel.previewItemId.has_value()) {
      if (auto item_icon = resolveItemVisualIcon(
              *sel.previewItemId, client_data, ctx.sprite_manager,
              ctx.technical_items, fallback_glyph);
          item_icon.hasCustomVisual()) {
        return item_icon;
      }
    }
    if (auto brush_icon = resolveBrushFallback(); brush_icon.has_value()) {
      return *brush_icon;
    }
    return Utils::MenuVisualIcon::fromGlyph(fallback_glyph);
  }

  // For multi-tile/aligned brushes (Doodad, Wall, Border, Carpet, Table,
  // Ground, Creature), prefer the brush's canonical tile/palette sprite or
  // unified TileIndicator badge; fall back to `previewItemId` only when the
  // brush has no texture.
  if (auto brush_icon = resolveBrushFallback(); brush_icon.has_value()) {
    return *brush_icon;
  }

  if (sel.previewItemId.has_value()) {
    if (auto item_icon = resolveItemVisualIcon(
            *sel.previewItemId, client_data, ctx.sprite_manager,
            ctx.technical_items, fallback_glyph);
        item_icon.hasCustomVisual()) {
      return item_icon;
    }
  }

  return Utils::MenuVisualIcon::fromGlyph(fallback_glyph);
}

void MapContextBrushMenuSection::renderCandidateSubmenu(
    const char *label, const char *category_icon, Brushes::BrushPickMode mode,
    const BrushCandidateGroup &group, const Core::IMapDocumentView *document,
    MapContextAction &out_action) {
  if (group.empty()) {
    return;
  }
  const size_t primary_idx = group.resolvedPrimaryIndex();
  const auto &primary_cand = group.candidates[primary_idx];
  const BrushVisualIconContext icon_ctx{.document = document,
                                        .sprite_manager = sprite_manager_,
                                        .technical_items = technical_items_};
  const auto header_icon =
      resolveCandidateIcon(primary_cand, mode, category_icon, icon_ctx);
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
    const auto icon = resolveCandidateIcon(cand, mode, category_icon, icon_ctx);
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

void MapContextBrushMenuSection::render(const RenderParams &params,
                                        MapContextAction &out_action) {
  if (!params.brush_controller || !params.current_tile ||
      !params.has_single_selection_context) {
    return;
  }

  const auto brush_context = buildBrushMenuContext(
      params.document, params.history, params.current_tile, params.position);
  const Domain::ChunkedMap *map =
      params.document ? params.document->getMap() : nullptr;
  const auto *client_data =
      params.document ? params.document->getClientData() : nullptr;
  const uint32_t map_rev = map ? map->getRevision() : 0u;
  const uint64_t map_epoch =
      params.document ? params.document->getMapMutationEpoch() : 0u;
  const auto *effective_registry =
      brush_registry_ ? brush_registry_
                      : params.brush_controller->getBrushRegistry();
  const uint64_t brush_epoch =
      effective_registry ? effective_registry->getMutationEpoch() : 0u;
  const auto sel_type_key = static_cast<uint8_t>(brush_context.selection_type);

  if (!candidates_cache_valid_ || candidates_cache_map_ != map ||
      candidates_cache_pos_ != params.position ||
      candidates_cache_tile_ != params.current_tile ||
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
          *params.brush_controller, *params.current_tile, client_data,
          preferred_item, option.mode);
    }
    candidates_cache_map_ = map;
    candidates_cache_pos_ = params.position;
    candidates_cache_tile_ = params.current_tile;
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
      const auto icon = resolveCandidateIcon(
          only_cand, option.mode, option.icon,
          {.document = params.document,
           .sprite_manager = sprite_manager_,
           .technical_items = technical_items_});
      if (Utils::menuItemWithIcon(option.label, icon)) {
        out_action = ContextActions::SelectBrushCandidateAction{
            .selection = only_cand.selection};
      }
    } else {
      renderCandidateSubmenu(option.label, option.icon, option.mode, group,
                             params.document, out_action);
    }
  }
}

} // namespace MapEditor::UI
