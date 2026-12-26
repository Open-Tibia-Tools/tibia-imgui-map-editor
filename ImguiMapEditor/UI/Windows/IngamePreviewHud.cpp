#include "UI/Windows/IngamePreviewHud.h"

#include "Core/Config.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Outfit.h"
#include "Domain/Tile.h"
#include "Rendering/Passes/IngamePreviewRenderer.h"
#include "Services/ClientDataService.h"
#include "Services/CreatureHudMetadata.h"
#include "Services/ViewSettings.h"
#include "UI/Core/Typography.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdlib>

namespace MapEditor::UI {
namespace {

constexpr int32_t kSpriteOverflowPadTiles = 2;
constexpr float kBaseFrustumCullMarginPx = 64.0f;
constexpr float kPlayerBarGap = 1.0f;

constexpr ImU32 kColBlack =
    IM_COL32(Core::CreatureHud::kBlack.r, Core::CreatureHud::kBlack.g,
             Core::CreatureHud::kBlack.b, Core::CreatureHud::kBlack.a);
constexpr ImU32 kColGreen =
    IM_COL32(Core::CreatureHud::kGreen.r, Core::CreatureHud::kGreen.g,
             Core::CreatureHud::kGreen.b, Core::CreatureHud::kGreen.a);
constexpr ImU32 kColCovered = IM_COL32(96, 96, 96, 255);
constexpr ImU32 kColMana = IM_COL32(0, 96, 255, 255);

void drawOutlinedText(ImDrawList *dl, ImFont *font, float font_size,
                      const ImVec2 &pos, ImU32 color, const char *begin,
                      const char *end, float outline_px) {
  for (const auto &[ox, oy] : Core::CreatureHud::kOutlineOffsets) {
    dl->AddText(font, font_size,
                ImVec2(pos.x + ox * outline_px, pos.y + oy * outline_px),
                kColBlack, begin, end);
  }
  dl->AddText(font, font_size, pos, color, begin, end);
}

void drawStatusMeter(ImDrawList *dl, const ImVec2 &pos, ImU32 fill_color,
                     float bar_w, float bar_h, float inset) {
  const ImVec2 end(pos.x + bar_w, pos.y + bar_h);
  dl->AddRectFilled(pos, end, kColBlack);
  dl->AddRectFilled(ImVec2(pos.x + inset, pos.y + inset),
                    ImVec2(end.x - inset, end.y - inset), fill_color);
}

} // namespace

IngamePreviewHud::IngamePreviewHud() {
  chunk_buffer_.reserve(Config::Performance::DEFAULT_VISIBLE_CHUNK_ESTIMATE);
  visible_creatures_.reserve(64);
}

void IngamePreviewHud::renderMapCreatures(
    ImDrawList *draw_list, const Domain::ChunkedMap &map,
    const Services::ClientDataService *client_data,
    const Services::ViewSettings &view_settings,
    const Domain::Position &cam_pos, const Rendering::FramebufferCrop &crop,
    const ViewportRect &viewport,
    const Rendering::IngamePreviewRenderer *preview_renderer) {
  if (!draw_list || viewport.width <= 0.0f || viewport.height <= 0.0f ||
      crop.src_w_px <= 0.0f || crop.src_h_px <= 0.0f) {
    return;
  }

  const float scale_x = viewport.width / crop.src_w_px;
  const float scale_y = viewport.height / crop.src_h_px;
  const float min_scale = std::min(scale_x, scale_y);

  // REDUX-WX In-Game Preview parity: render names & HP bars (no spawn timers),
  // isolated from editor show_as_minimap while respecting show_creatures and
  // show_creature_names.
  if (!Core::CreatureHud::shouldRenderCreatureHud(
          view_settings.show_creatures, view_settings.show_creature_names,
          /*show_creature_timers=*/false, /*show_as_minimap=*/false,
          min_scale)) {
    return;
  }

  const int32_t min_gx = -kSpriteOverflowPadTiles;
  const int32_t max_gx = crop.draw_w_tiles + kSpriteOverflowPadTiles - 1;
  const int32_t min_gy = -kSpriteOverflowPadTiles;
  const int32_t max_gy = crop.draw_h_tiles + kSpriteOverflowPadTiles - 1;

  const CollectParams params{
      .start_x = std::clamp<int32_t>(
          cam_pos.x + (min_gx - crop.virtual_center_x), 0,
          Config::Map::MAX_SIZE),
      .end_x = std::clamp<int32_t>(
          cam_pos.x + (max_gx - crop.virtual_center_x), 0,
          Config::Map::MAX_SIZE),
      .start_y = std::clamp<int32_t>(
          cam_pos.y + (min_gy - crop.virtual_center_y), 0,
          Config::Map::MAX_SIZE),
      .end_y = std::clamp<int32_t>(
          cam_pos.y + (max_gy - crop.virtual_center_y), 0,
          Config::Map::MAX_SIZE),
      .cam_pos = cam_pos,
      .scale_x = scale_x,
      .scale_y = scale_y,
      .src_x_px = crop.src_x_px,
      .src_y_px = crop.src_y_px,
      .virtual_center_x = crop.virtual_center_x,
      .virtual_center_y = crop.virtual_center_y,
      .viewport = viewport,
  };

  chunk_buffer_.clear();
  map.getVisibleChunks(params.start_x, params.start_y, params.end_x,
                       params.end_y, cam_pos.z, chunk_buffer_);
  const bool any_creatures = std::ranges::any_of(
      chunk_buffer_,
      [](const Domain::Chunk *c) { return c && c->getCreatureCount() > 0; });
  if (!any_creatures) {
    chunk_buffer_.clear();
    return;
  }

  Typography::ScopedFont hud_font(Typography::Role::Small,
                                  Typography::Weight::Bold);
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

  collectVisibleCreatures(map, client_data, preview_renderer, params, font,
                          font_size, font_ascent, ui_scale);
  if (!visible_creatures_.empty()) {
    submitBatchedCreatures(draw_list, font, font_size, outline_px, viewport);
  }

  // Retain capacity for zero-alloc reuse while never holding stale pointers.
  visible_creatures_.clear();
  chunk_buffer_.clear();
}

void IngamePreviewHud::collectVisibleCreatures(
    const Domain::ChunkedMap &map,
    const Services::ClientDataService *client_data,
    const Rendering::IngamePreviewRenderer *preview_renderer,
    const CollectParams &params, ImFont *font, float font_size,
    float font_ascent, float ui_scale) {
  visible_creatures_.clear();

  const float vp_right = params.viewport.min_x + params.viewport.width;
  const float vp_bottom = params.viewport.min_y + params.viewport.height;
  const float cull_scale =
      std::max(1.0f, std::max(params.scale_x, params.scale_y));

  for (const Domain::Chunk *chunk : chunk_buffer_) {
    if (!chunk || chunk->getCreatureCount() == 0) {
      continue;
    }
    chunk->forEachTile([&](const Domain::Tile *tile) {
      if (!tile || !tile->hasCreature()) {
        return;
      }
      const Domain::Position &pos = tile->getPosition();
      if (pos.z != params.cam_pos.z || pos.x < params.start_x ||
          pos.x > params.end_x || pos.y < params.start_y ||
          pos.y > params.end_y) {
        return;
      }
      const Domain::Creature *creature = tile->getCreature();
      if (!creature || creature->name.empty()) {
        return;
      }

      const float fbo_tile_x =
          static_cast<float>(params.virtual_center_x +
                             (pos.x - params.cam_pos.x)) *
          Core::CreatureHud::kTileSize;
      const float fbo_tile_y =
          static_cast<float>(params.virtual_center_y +
                             (pos.y - params.cam_pos.y)) *
          Core::CreatureHud::kTileSize;
      const float tile_screen_x = params.viewport.min_x +
                                  (fbo_tile_x - params.src_x_px) *
                                      params.scale_x;
      const float tile_screen_y = params.viewport.min_y +
                                  (fbo_tile_y - params.src_y_px) *
                                      params.scale_y;

      const Domain::Outfit outfit =
          Services::CreatureHud::resolveDisplayOutfit(*creature, client_data);
      const Services::CreatureHud::SpriteDisplacement disp =
          Services::CreatureHud::resolveSpriteDisplacement(outfit, client_data);

      const float max_disp =
          static_cast<float>(std::max(std::abs(disp.x), std::abs(disp.y)));
      const float margin = (kBaseFrustumCullMarginPx + max_disp) * cull_scale;
      if (tile_screen_x < params.viewport.min_x - margin ||
          tile_screen_x > vp_right + margin ||
          tile_screen_y < params.viewport.min_y - margin ||
          tile_screen_y > vp_bottom + margin) {
        return;
      }

      const float elev_px =
          Services::CreatureHud::computeTileElevationPx(*tile, client_data);
      const float offset_y_game = -static_cast<float>(disp.y) - 2.0f - elev_px;
      const float tile_screen_y_adj =
          tile_screen_y + offset_y_game * (params.scale_y - params.scale_x);
      const Core::CreatureHud::NameBarLayout layout =
          Core::CreatureHud::computeCreatureNameBarLayout(
              tile_screen_x, tile_screen_y_adj, params.scale_x, disp.x, disp.y,
              elev_px, elev_px, ui_scale);

      const char *begin = creature->name.data();
      const char *end = begin + creature->name.size();
      const ImVec2 text_sz =
          font->CalcTextSizeA(font_size, FLT_MAX, 0.0f, begin, end);
      const bool covered =
          preview_renderer &&
          preview_renderer->isTileCovered(map, pos.x, pos.y, pos.z);

      visible_creatures_.push_back(NameEntry{
          .text_begin = begin,
          .text_end = end,
          .text_x = std::round(layout.anchor_x - text_sz.x * 0.5f),
          .text_y = Core::CreatureHud::computeNameTextTopY(
              layout.bar_background.y, text_sz.y, font_ascent, ui_scale),
          .bar_bg = layout.bar_background,
          .bar_fill = layout.health_fill,
          .fill_color = covered ? kColCovered : kColGreen,
      });
    });
  }
}

void IngamePreviewHud::submitBatchedCreatures(
    ImDrawList *draw_list, ImFont *font, float font_size, float outline_px,
    const ViewportRect &viewport) const {
  draw_list->PushClipRect(
      ImVec2(viewport.min_x, viewport.min_y),
      ImVec2(viewport.min_x + viewport.width, viewport.min_y + viewport.height),
      true);

  // Pass 1: Health bar black outer borders (31x4 at 1x DPI).
  for (const NameEntry &entry : visible_creatures_) {
    draw_list->AddRectFilled(
        ImVec2(entry.bar_bg.x, entry.bar_bg.y),
        ImVec2(entry.bar_bg.x + entry.bar_bg.w,
               entry.bar_bg.y + entry.bar_bg.h),
        kColBlack);
  }

  // Pass 2: Health bar inner fills (29x2 #00BC00 at 1x DPI).
  for (const NameEntry &entry : visible_creatures_) {
    draw_list->AddRectFilled(
        ImVec2(entry.bar_fill.x, entry.bar_fill.y),
        ImVec2(entry.bar_fill.x + entry.bar_fill.w,
               entry.bar_fill.y + entry.bar_fill.h),
        entry.fill_color);
  }

  // Pass 3: 8-way #000000 text outlines.
  for (const NameEntry &entry : visible_creatures_) {
    for (const auto &[ox, oy] : Core::CreatureHud::kOutlineOffsets) {
      draw_list->AddText(
          font, font_size,
          ImVec2(entry.text_x + ox * outline_px, entry.text_y + oy * outline_px),
          kColBlack, entry.text_begin, entry.text_end);
    }
  }

  // Pass 4: #00BC00 foreground creature names.
  for (const NameEntry &entry : visible_creatures_) {
    draw_list->AddText(font, font_size, ImVec2(entry.text_x, entry.text_y),
                       entry.fill_color, entry.text_begin, entry.text_end);
  }

  draw_list->PopClipRect();
}

void IngamePreviewHud::renderLocalPlayer(
    ImDrawList *draw_list, const Domain::PreviewPlayerState &player,
    const Domain::ChunkedMap &map,
    const Services::ClientDataService *client_data,
    const Rendering::FramebufferCrop &crop, const ViewportRect &viewport,
    const Rendering::IngamePreviewRenderer *preview_renderer) const {
  if (!draw_list || (!player.show_nameplate && !player.show_bars) ||
      viewport.width <= 0.0f || viewport.height <= 0.0f) {
    return;
  }

  float anchor_x = 0.0f;
  float anchor_y = 0.0f;
  bool covered = false;
  const bool visible =
      preview_renderer
          ? preview_renderer->getPlayerHudAnchor(
                player, player.pos, crop, viewport.width, viewport.height,
                anchor_x, anchor_y, covered, map)
          : Rendering::IngamePreviewRenderer::computePlayerHudAnchor(
                player, player.pos, crop, viewport.width, viewport.height,
                client_data, anchor_x, anchor_y);
  if (!visible) {
    return;
  }

  const ImVec2 img_min(viewport.min_x, viewport.min_y);
  const ImVec2 img_max(viewport.min_x + viewport.width,
                       viewport.min_y + viewport.height);
  draw_list->PushClipRect(img_min, img_max, true);

  const ImU32 primary_col = covered ? kColCovered : kColGreen;
  const ImU32 mana_col = covered ? kColCovered : kColMana;
  const float ui_scale =
      Core::CreatureHud::sanitizeUiScale(ImGui::GetStyle().FontScaleDpi);
  const float bar_w = std::round(Core::CreatureHud::kBarWidth * ui_scale);
  const float bar_h = std::round(Core::CreatureHud::kBarHeight * ui_scale);
  const float bar_inset =
      std::max(1.0f, std::round(Core::CreatureHud::kHealthInset * ui_scale));
  const float bar_gap = std::max(1.0f, std::round(kPlayerBarGap * ui_scale));
  const float outline_px = std::max(1.0f, std::round(ui_scale));
  const float cx = viewport.min_x + anchor_x;
  const float head_anchor_y = viewport.min_y + anchor_y;
  float name_ref_y = head_anchor_y;

  if (player.show_bars) {
    const float bars_h = bar_h * 2.0f + bar_gap;
    const float bar_x =
        std::clamp(std::round(cx - bar_w * 0.5f), viewport.min_x + 1.0f,
                   std::max(viewport.min_x + 1.0f, img_max.x - bar_w - 1.0f));
    const float hp_y = std::clamp(
        std::round(head_anchor_y - 2.0f * ui_scale - bars_h),
        viewport.min_y + 1.0f,
        std::max(viewport.min_y + 1.0f, img_max.y - bars_h - 1.0f));
    drawStatusMeter(draw_list, ImVec2(bar_x, hp_y), primary_col, bar_w, bar_h,
                    bar_inset);
    drawStatusMeter(draw_list, ImVec2(bar_x, hp_y + bar_h + bar_gap), mana_col,
                    bar_w, bar_h, bar_inset);
    name_ref_y = hp_y;
  }

  if (player.show_nameplate && !player.nickname.empty()) {
    Typography::ScopedFont scoped_font(Typography::Role::Small,
                                       Typography::Weight::Bold);
    ImFont *font = ImGui::GetFont();
    if (font) {
      const float font_size = ImGui::GetFontSize();
      const ImFontBaked *baked = font->GetFontBaked(font_size);
      const float ascent =
          baked ? Core::CreatureHud::scaleFontAscent(baked->Ascent, baked->Size,
                                                     font_size)
                : 0.0f;
      const char *begin = player.nickname.data();
      const char *end = begin + player.nickname.size();
      const ImVec2 text_sz =
          font->CalcTextSizeA(font_size, FLT_MAX, 0.0f, begin, end);
      const float pad_x = std::max(2.0f, outline_px);
      const float name_x = std::clamp(
          std::round(cx - text_sz.x * 0.5f), viewport.min_x + pad_x,
          std::max(viewport.min_x + pad_x, img_max.x - text_sz.x - pad_x));
      const float desired_y = Core::CreatureHud::computeNameTextTopY(
          name_ref_y, text_sz.y, ascent, ui_scale);
      const float name_y = std::clamp(
          desired_y, viewport.min_y + outline_px,
          std::max(viewport.min_y + outline_px,
                   img_max.y - text_sz.y - outline_px));
      drawOutlinedText(draw_list, font, font_size, ImVec2(name_x, name_y),
                       primary_col, begin, end, outline_px);
    }
  }

  draw_list->PopClipRect();
}

} // namespace MapEditor::UI
