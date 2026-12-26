#include "Presentation/Overlays/CreatureHudOverlay.h"

#include "Core/Config.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Outfit.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "IO/Loader/SourceFragments.h"
#include "Services/ClientDataService.h"
#include "Services/ViewSettings.h"
#include "UI/Core/Typography.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <glm/glm.hpp>
#include <string_view>

namespace MapEditor::Presentation {

namespace {

constexpr int32_t kViewportMarginTiles = 2;
constexpr float kBaseFrustumCullMarginPx = 64.0f;

} // namespace

CreatureHudOverlay::CreatureHudOverlay() {
  chunk_buffer_.reserve(Config::Performance::DEFAULT_VISIBLE_CHUNK_ESTIMATE);
  visible_names_.reserve(64);
  visible_timers_.reserve(64);
}

Domain::Outfit CreatureHudOverlay::resolveDisplayOutfit(
    const Domain::Creature &creature,
    const Services::ClientDataService *client_data) {
  if (!client_data) {
    return Domain::hasAppearance(creature.outfit)
               ? creature.outfit
               : Domain::kDefaultUnknownCreatureOutfit;
  }
  const bool effective_is_npc = resolveEffectiveIsNpc(creature, client_data);
  return client_data->resolveCreatureDisplayOutfit(
      creature.outfit, creature.name, effective_is_npc);
}

CreatureHudOverlay::SpriteDisplacement
CreatureHudOverlay::resolveSpriteDisplacement(
    const Domain::Outfit &outfit,
    const Services::ClientDataService *client_data) {
  if (!client_data || outfit.lookItem != 0) {
    return {0, 0};
  }
  if (outfit.lookMount != 0) {
    if (const IO::ClientItem *mount_data =
            client_data->getOutfitData(outfit.lookMount)) {
      return mount_data->has_offset
                 ? SpriteDisplacement{static_cast<int>(mount_data->offset_x),
                                      static_cast<int>(mount_data->offset_y)}
                 : SpriteDisplacement{0, 0};
    }
  }
  const IO::ClientItem *outfit_data =
      (outfit.lookType != 0) ? client_data->getOutfitData(outfit.lookType)
                             : nullptr;
  if (!outfit_data) {
    outfit_data = client_data->getOutfitData(
        Domain::kDefaultUnknownCreatureOutfit.lookType);
  }
  if (outfit_data && outfit_data->has_offset) {
    return {static_cast<int>(outfit_data->offset_x),
            static_cast<int>(outfit_data->offset_y)};
  }
  return {0, 0};
}

float CreatureHudOverlay::computeTileElevationPx(
    const Domain::Tile &tile, const Services::ClientDataService *client_data) {
  float elev = 0.0f;
  auto resolveType = [client_data](const Domain::Item *item) {
    const Domain::ItemType *type = item->getType();
    if (!type && client_data) {
      type = client_data->getItemTypeByServerId(item->getServerId());
    }
    return type;
  };

  if (const Domain::Item *ground = tile.getGround()) {
    if (const Domain::ItemType *type = resolveType(ground);
        type && type->hasElevation()) {
      elev = std::min(Config::Rendering::MAX_TILE_ELEVATION,
                      elev + static_cast<float>(type->elevation));
    }
  }
  for (const auto &item : tile.getItems()) {
    if (!item) {
      continue;
    }
    if (const Domain::ItemType *type = resolveType(item.get());
        type && !type->isOnTop() && type->hasElevation()) {
      elev = std::min(Config::Rendering::MAX_TILE_ELEVATION,
                      elev + static_cast<float>(type->elevation));
    }
  }
  return elev;
}

bool CreatureHudOverlay::resolveEffectiveIsNpc(
    const Domain::Creature &creature,
    const Services::ClientDataService *client_data) {
  if (creature.is_npc) {
    return true;
  }
  if (client_data && !client_data->getCreatureType(creature.name, false) &&
      client_data->getCreatureType(creature.name, true) != nullptr) {
    return true;
  }
  return false;
}

void CreatureHudOverlay::render(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const Domain::ChunkedMap *map,
    const Services::ClientDataService *client_data,
    const Services::ViewSettings &view_settings, int16_t floor) {
  if (!draw_list || !map) {
    return;
  }
  const float zoom = camera.getZoom();
  if (!Core::CreatureHud::shouldRenderCreatureHud(
          view_settings.show_creatures, view_settings.show_creature_names,
          view_settings.show_creature_timers, view_settings.show_as_minimap,
          zoom)) {
    return;
  }

  const glm::vec2 vp_pos = camera.getViewportPos();
  const glm::vec2 vp_size = camera.getViewportSize();
  if (vp_size.x <= 0.0f || vp_size.y <= 0.0f) {
    return;
  }

  const Domain::Position tl_pos = camera.screenToTile(vp_pos);
  const Domain::Position br_pos = camera.screenToTile(vp_pos + vp_size);
  const CollectBounds bounds{
      .start_x = std::clamp<int32_t>(
          std::min(tl_pos.x, br_pos.x) - kViewportMarginTiles, 0,
          Config::Map::MAX_SIZE),
      .end_x = std::clamp<int32_t>(
          std::max(tl_pos.x, br_pos.x) + kViewportMarginTiles, 0,
          Config::Map::MAX_SIZE),
      .start_y = std::clamp<int32_t>(
          std::min(tl_pos.y, br_pos.y) - kViewportMarginTiles, 0,
          Config::Map::MAX_SIZE),
      .end_y = std::clamp<int32_t>(
          std::max(tl_pos.y, br_pos.y) + kViewportMarginTiles, 0,
          Config::Map::MAX_SIZE),
      .vp_left = vp_pos.x,
      .vp_top = vp_pos.y,
      .vp_right = vp_pos.x + vp_size.x,
      .vp_bottom = vp_pos.y + vp_size.y,
      .floor = floor,
      .zoom = zoom,
      .show_names = view_settings.show_creature_names,
      .show_timers = view_settings.show_creature_timers,
  };

  chunk_buffer_.clear();
  map->getVisibleChunks(bounds.start_x, bounds.start_y, bounds.end_x,
                        bounds.end_y, floor, chunk_buffer_);
  const bool any_creatures = std::ranges::any_of(
      chunk_buffer_,
      [](const Domain::Chunk *c) { return c && c->getCreatureCount() > 0; });
  if (!any_creatures) {
    chunk_buffer_.clear();
    return;
  }

  UI::Typography::ScopedFont hud_font(UI::Typography::Role::Small,
                                      UI::Typography::Weight::Bold);
  ImFont *font = ImGui::GetFont();
  if (!font) {
    chunk_buffer_.clear();
    return;
  }
  const float font_size = ImGui::GetFontSize();
  const ImFontBaked *baked = font->GetFontBaked(font_size);
  const float font_ascent =
      baked ? Core::CreatureHud::scaleFontAscent(baked->Ascent, baked->Size,
                                                 font_size)
            : 0.0f;
  const float ui_scale =
      Core::CreatureHud::sanitizeUiScale(ImGui::GetStyle().FontScaleDpi);
  const float outline_px = std::max(1.0f, std::round(ui_scale));

  collectVisibleEntries(camera, client_data, bounds, font, font_size,
                        font_ascent, ui_scale);
  if (!visible_names_.empty() || !visible_timers_.empty()) {
    submitBatchedDrawCalls(draw_list, font, font_size, outline_px,
                           bounds.vp_left, bounds.vp_top, bounds.vp_right,
                           bounds.vp_bottom);
  }

  // Retain capacity for zero-alloc reuse while never holding stale pointers
  visible_names_.clear();
  visible_timers_.clear();
  chunk_buffer_.clear();
}

void CreatureHudOverlay::collectVisibleEntries(
    const Domain::ICoordinateTransformer &camera,
    const Services::ClientDataService *client_data, const CollectBounds &bounds,
    ImFont *font, float font_size, float font_ascent, float ui_scale) {
  visible_names_.clear();
  visible_timers_.clear();

  const float cull_scale = std::max(1.0f, bounds.zoom);

  for (const Domain::Chunk *chunk : chunk_buffer_) {
    if (!chunk || chunk->getCreatureCount() == 0) {
      continue;
    }
    chunk->forEachTile([&](const Domain::Tile *tile) {
      if (!tile || !tile->hasCreature()) {
        return;
      }
      const Domain::Position &pos = tile->getPosition();
      if (pos.z != bounds.floor || pos.x < bounds.start_x ||
          pos.x > bounds.end_x || pos.y < bounds.start_y ||
          pos.y > bounds.end_y) {
        return;
      }
      const Domain::Creature *creature = tile->getCreature();
      if (!creature) {
        return;
      }

      const glm::vec2 tile_screen = camera.tileToScreen(pos);
      SpriteDisplacement disp{};
      if (bounds.show_names) {
        const Domain::Outfit outfit =
            resolveDisplayOutfit(*creature, client_data);
        disp = resolveSpriteDisplacement(outfit, client_data);
      }

      const float max_disp = static_cast<float>(
          std::max(std::abs(disp.x), std::abs(disp.y)));
      const float margin =
          (kBaseFrustumCullMarginPx + max_disp) * cull_scale;
      if (tile_screen.x < bounds.vp_left - margin ||
          tile_screen.x > bounds.vp_right + margin ||
          tile_screen.y < bounds.vp_top - margin ||
          tile_screen.y > bounds.vp_bottom + margin) {
        return;
      }

      if (bounds.show_names && !creature->name.empty()) {
        const float elev_px = computeTileElevationPx(*tile, client_data);
        const Core::CreatureHud::NameBarLayout layout =
            Core::CreatureHud::computeCreatureNameBarLayout(
                tile_screen.x, tile_screen.y, bounds.zoom, disp.x, disp.y,
                elev_px, elev_px, ui_scale);
        const char *begin = creature->name.data();
        const char *end = begin + creature->name.size();
        const ImVec2 text_sz =
            font->CalcTextSizeA(font_size, FLT_MAX, 0.0f, begin, end);
        visible_names_.push_back(NameEntry{
            .text_begin = begin,
            .text_end = end,
            .text_x = std::round(layout.anchor_x - text_sz.x * 0.5f),
            .text_y = Core::CreatureHud::computeNameTextTopY(
                layout.bar_background.y, text_sz.y, font_ascent, ui_scale),
            .bar_bg = layout.bar_background,
            .bar_fill = layout.health_fill,
        });
      }

      if (bounds.show_timers) {
        const bool is_npc = resolveEffectiveIsNpc(*creature, client_data);
        if (Core::CreatureHud::shouldDisplayCreatureTimer(
                is_npc, creature->spawn_time)) {
          TimerEntry entry{};
          const std::string_view formatted =
              Core::CreatureHud::formatSpawnTimerInto(entry.text_buf,
                                                      creature->spawn_time);
          if (!formatted.empty()) {
            entry.text_len = static_cast<uint8_t>(formatted.size());
            const Core::CreatureHud::TimerLayout timer_layout =
                Core::CreatureHud::computeCreatureTimerLayout(
                    tile_screen.x, tile_screen.y, bounds.zoom, ui_scale);
            const char *begin = entry.text_buf.data();
            const char *end = begin + entry.text_len;
            const ImVec2 text_sz =
                font->CalcTextSizeA(font_size, FLT_MAX, 0.0f, begin, end);
            entry.text_x = std::round(timer_layout.right_x - text_sz.x);
            entry.text_y = Core::CreatureHud::computeTimerTextTopY(
                timer_layout.bottom_y, text_sz.y, font_ascent);
            visible_timers_.push_back(entry);
          }
        }
      }
    });
  }
}

void CreatureHudOverlay::submitBatchedDrawCalls(
    ImDrawList *draw_list, ImFont *font, float font_size, float outline_px,
    float vp_left, float vp_top, float vp_right, float vp_bottom) const {
  const ImU32 col_black =
      IM_COL32(Core::CreatureHud::kBlack.r, Core::CreatureHud::kBlack.g,
               Core::CreatureHud::kBlack.b, Core::CreatureHud::kBlack.a);
  const ImU32 col_green =
      IM_COL32(Core::CreatureHud::kGreen.r, Core::CreatureHud::kGreen.g,
               Core::CreatureHud::kGreen.b, Core::CreatureHud::kGreen.a);

  draw_list->PushClipRect(ImVec2(vp_left, vp_top), ImVec2(vp_right, vp_bottom),
                          true);

  // Pass 1: Health bar black outer borders (31x4 at 1x DPI)
  for (const NameEntry &entry : visible_names_) {
    draw_list->AddRectFilled(
        ImVec2(entry.bar_bg.x, entry.bar_bg.y),
        ImVec2(entry.bar_bg.x + entry.bar_bg.w,
               entry.bar_bg.y + entry.bar_bg.h),
        col_black);
  }

  // Pass 2: Health bar #00BC00 inner fills (29x2 at 1x DPI)
  for (const NameEntry &entry : visible_names_) {
    draw_list->AddRectFilled(
        ImVec2(entry.bar_fill.x, entry.bar_fill.y),
        ImVec2(entry.bar_fill.x + entry.bar_fill.w,
               entry.bar_fill.y + entry.bar_fill.h),
        col_green);
  }

  // Pass 3: 8-way #000000 outlines (names, then timers)
  for (const NameEntry &entry : visible_names_) {
    for (const auto &[ox, oy] : Core::CreatureHud::kOutlineOffsets) {
      draw_list->AddText(
          font, font_size,
          ImVec2(entry.text_x + ox * outline_px, entry.text_y + oy * outline_px),
          col_black, entry.text_begin, entry.text_end);
    }
  }
  for (const TimerEntry &entry : visible_timers_) {
    const char *begin = entry.text_buf.data();
    const char *end = begin + entry.text_len;
    for (const auto &[ox, oy] : Core::CreatureHud::kOutlineOffsets) {
      draw_list->AddText(
          font, font_size,
          ImVec2(entry.text_x + ox * outline_px, entry.text_y + oy * outline_px),
          col_black, begin, end);
    }
  }

  // Pass 4: #00BC00 foreground text (names, then timers)
  for (const NameEntry &entry : visible_names_) {
    draw_list->AddText(font, font_size, ImVec2(entry.text_x, entry.text_y),
                       col_green, entry.text_begin, entry.text_end);
  }
  for (const TimerEntry &entry : visible_timers_) {
    const char *begin = entry.text_buf.data();
    const char *end = begin + entry.text_len;
    draw_list->AddText(font, font_size, ImVec2(entry.text_x, entry.text_y),
                       col_green, begin, end);
  }

  draw_list->PopClipRect();
}

} // namespace MapEditor::Presentation
