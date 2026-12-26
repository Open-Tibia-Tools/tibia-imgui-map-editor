#include "OutfitOverlay.h"
#include "Core/Config.h"
#include "Rendering/Animation/CreatureAnimation.h"
#include "Rendering/Animation/ItemAnimation.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include "Utils/PatternCalculator.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace MapEditor {
namespace Rendering {

namespace {

bool shouldReverseAddons(const IO::DatItemFragment &data, int dir) noexcept {
  switch (dir & 3) {
  case 0:
    return data.reverse_addons_north;
  case 1:
    return data.reverse_addons_east;
  case 2:
    return data.reverse_addons_south;
  case 3:
    return data.reverse_addons_west;
  }
  return false;
}

const std::vector<uint32_t> &
selectOutfitSprites(const IO::ClientItem &data, bool use_walking_group) noexcept {
  if (use_walking_group && !data.walk_sprite_ids.empty()) {
    return data.walk_sprite_ids;
  }
  if (data.has_frame_groups && !data.idle_sprite_ids.empty()) {
    return data.idle_sprite_ids;
  }
  return data.sprite_ids;
}

void emitEdgeSnappedTextureQuad(ImDrawList *draw_list, const Texture &tex,
                                float cell_se_x, float cell_se_y, float zoom,
                                ImU32 tint) {
  const float w = static_cast<float>(tex.getWidth()) * zoom;
  const float h = static_cast<float>(tex.getHeight()) * zoom;
  const float draw_x = std::floor(cell_se_x - w);
  const float draw_y = std::floor(cell_se_y - h);
  const float snapped_w = std::max(1.0f, std::floor(cell_se_x) - draw_x);
  const float snapped_h = std::max(1.0f, std::floor(cell_se_y) - draw_y);
  draw_list->AddImage(
      static_cast<ImTextureID>(static_cast<uintptr_t>(tex.id())),
      ImVec2(draw_x, draw_y), ImVec2(draw_x + snapped_w, draw_y + snapped_h),
      ImVec2(0, 0), ImVec2(1, 1), tint);
}

} // namespace

bool OutfitOverlay::render(const OutfitRenderParams &params) {
  if (!params.draw_list || !params.outfit || !params.client_data ||
      !(params.zoom > 0.0f) || !std::isfinite(params.zoom)) {
    return false;
  }

  const Domain::Outfit &outfit = *params.outfit;

  // Support lookItem disguises without requiring sprite_manager.
  if (outfit.lookType == 0 && outfit.lookItem > 0) {
    return renderLookItem(params, outfit.lookItem);
  }

  if (outfit.lookType == 0 ||
      (!params.sprite_manager && !params.overlay_cache)) {
    return false;
  }

  const IO::ClientItem *outfit_data =
      params.client_data->getOutfitData(outfit.lookType);
  if (!outfit_data) {
    return false;
  }

  bool use_walk = false;
  int frame = 0;
  if (params.animate_creatures) {
    const auto res = CreatureAnimation::resolveStandingFrame(
        *outfit_data, true, params.creature_elapsed_ms);
    use_walk = res.use_walking_group;
    frame = res.frame;
  } else if (params.animation_frame > 0) {
    if (!outfit_data->walk_sprite_ids.empty() && outfit_data->walk_frames > 0) {
      use_walk = true;
      frame = params.animation_frame % outfit_data->walk_frames;
    } else {
      const int frames = std::max<int>(1, outfit_data->frames);
      frame = params.animation_frame % frames;
    }
  }

  const std::vector<uint32_t> &sprites =
      selectOutfitSprites(*outfit_data, use_walk);
  if (sprites.empty()) {
    return false;
  }

  const int pat_x = std::max<int>(
      1, use_walk ? outfit_data->walk_pattern_x : outfit_data->pattern_x);
  const int pat_z = std::max<int>(
      1, use_walk ? outfit_data->walk_pattern_z : outfit_data->pattern_z);
  const int dir =
      ((static_cast<int>(params.direction) % pat_x) + pat_x) % pat_x;

  glm::vec2 draw_pos = params.screen_pos;
  bool any_rendered = false;
  int mount_z = 0;
  if (outfit.lookMount > 0 && pat_z > 1) {
    if (const IO::ClientItem *mount_data =
            params.client_data->getOutfitData(outfit.lookMount)) {
      const glm::vec2 mount_offset(
          mount_data->has_offset
              ? static_cast<float>(mount_data->offset_x) * params.zoom
              : 0.0f,
          mount_data->has_offset
              ? static_cast<float>(mount_data->offset_y) * params.zoom
              : 0.0f);
      const glm::vec2 outfit_offset(
          outfit_data->has_offset
              ? static_cast<float>(outfit_data->offset_x) * params.zoom
              : 0.0f,
          outfit_data->has_offset
              ? static_cast<float>(outfit_data->offset_y) * params.zoom
              : 0.0f);
      const MountedDrawOrigins origins = computeMountedDrawOrigins(
          params.screen_pos, mount_offset, outfit_offset);

      bool mount_walk = false;
      int mount_frame = 0;
      if (params.animate_creatures) {
        const auto mres = CreatureAnimation::resolveStandingFrame(
            *mount_data, true, params.creature_elapsed_ms);
        mount_walk = mres.use_walking_group;
        mount_frame = mres.frame;
      }
      const std::vector<uint32_t> &msprites =
          selectOutfitSprites(*mount_data, mount_walk);
      if (!msprites.empty()) {
        const int mp_x = std::max<int>(
            1, mount_walk ? mount_data->walk_pattern_x : mount_data->pattern_x);
        const int mdir = ((dir % mp_x) + mp_x) % mp_x;
        any_rendered |= renderOutfitLayer(
            params.draw_list, mount_data, msprites, mount_walk, mdir,
            mount_frame, 0, 0, static_cast<uint8_t>(outfit.lookMountHead),
            static_cast<uint8_t>(outfit.lookMountBody),
            static_cast<uint8_t>(outfit.lookMountLegs),
            static_cast<uint8_t>(outfit.lookMountFeet), params.sprite_manager,
            params.overlay_cache, origins.mount_origin, params.zoom,
            params.tint);
      }
      draw_pos = origins.rider_origin;
      mount_z = 1;
    }
  }

  any_rendered |= renderOutfitLayer(
      params.draw_list, outfit_data, sprites, use_walk, dir, frame, mount_z,
      outfit.lookAddons, static_cast<uint8_t>(outfit.lookHead),
      static_cast<uint8_t>(outfit.lookBody),
      static_cast<uint8_t>(outfit.lookLegs),
      static_cast<uint8_t>(outfit.lookFeet), params.sprite_manager,
      params.overlay_cache, draw_pos, params.zoom, params.tint);
  return any_rendered;
}

bool OutfitOverlay::renderLookItem(const OutfitRenderParams &params,
                                   uint16_t look_item) {
  if (!params.overlay_cache) {
    return false;
  }
  const Domain::ItemType *item_type =
      params.client_data->getItemTypeByServerId(look_item);
  if (!item_type) {
    item_type = params.client_data->getItemTypeByClientId(look_item);
  }
  if (!item_type || item_type->sprite_ids.empty()) {
    return false;
  }

  Presentation::PreviewItemPatternLayout layout;
  layout.width = std::max(1, static_cast<int>(item_type->width));
  layout.height = std::max(1, static_cast<int>(item_type->height));
  layout.layers = std::max(1, static_cast<int>(item_type->layers));
  const int pat_x = std::max(1, static_cast<int>(item_type->pattern_x));
  const int pat_y = std::max(1, static_cast<int>(item_type->pattern_y));
  const int pat_z = std::max(1, static_cast<int>(item_type->pattern_z));
  const int frames = std::max(1, static_cast<int>(item_type->frames));

  Utils::PatternCoord pat{};
  int frame = 0;
  if (params.world_pos.has_value()) {
    Utils::MapPatternContext pctx;
    pctx.tile_x = params.world_pos->x;
    pctx.tile_y = params.world_pos->y;
    pctx.tile_z = params.world_pos->z;
    pctx.has_subtype = false;
    pat = Utils::calculateMapPattern(*item_type, pctx);
    if (params.animate_items && frames > 1) {
      frame = ItemAnimation::getPhase(*item_type, params.item_elapsed_ms,
                                      params.world_pos->x, params.world_pos->y,
                                      params.world_pos->z);
    }
  } else {
    pat = Utils::calculateUiPattern(*item_type);
    if (params.animate_items && frames > 1) {
      frame = ItemAnimation::getPhase(*item_type, params.item_elapsed_ms, 0, 0,
                                      0);
    }
  }

  layout.patternOffset = static_cast<size_t>(
      ((((frame % frames) * pat_z + pat.z) * pat_y + pat.y) * pat_x + pat.x) *
      layout.layers);

  const float zoom = params.zoom;
  const float se_x = params.screen_pos.x + TILE_SIZE * zoom -
                     static_cast<float>(item_type->draw_offset_x) * zoom;
  const float se_y = params.screen_pos.y + TILE_SIZE * zoom -
                     static_cast<float>(item_type->draw_offset_y) * zoom;

  bool any_rendered = false;
  Presentation::layoutPreviewMultiCellItem(
      *item_type, layout, se_x, se_y, zoom, item_scratch_,
      [&](uint32_t sid, int &out_w, int &out_h) -> Texture * {
        auto &tex = params.overlay_cache->getTextureOrPlaceholder(sid);
        out_w = static_cast<int>(tex.getWidth());
        out_h = static_cast<int>(tex.getHeight());
        return &tex;
      },
      [&](Texture *tex, float cell_se_x, float cell_se_y) {
        emitEdgeSnappedTextureQuad(params.draw_list, *tex, cell_se_x, cell_se_y,
                                   zoom, params.tint);
        any_rendered = true;
      });
  return any_rendered;
}

bool OutfitOverlay::renderOutfitLayer(
    ImDrawList *draw_list, const IO::ClientItem *outfit_data,
    const std::vector<uint32_t> &sprites, bool use_walking_group, int dir,
    int frame, int z_pattern, uint16_t addons, uint8_t head, uint8_t body,
    uint8_t legs, uint8_t feet, Services::SpriteManager *sprite_manager,
    OverlaySpriteCache *overlay_cache, const glm::vec2 &screen_pos, float zoom,
    ImU32 tint) {
  const int width = std::max<int>(
      1, use_walking_group ? outfit_data->walk_width : outfit_data->width);
  const int height = std::max<int>(
      1, use_walking_group ? outfit_data->walk_height : outfit_data->height);
  const int layers = std::max<int>(
      1, use_walking_group ? outfit_data->walk_layers : outfit_data->layers);
  const int pattern_y = std::max<int>(
      1, use_walking_group ? outfit_data->walk_pattern_y
                           : outfit_data->pattern_y);

  const float tile_size = TILE_SIZE * zoom;
  const float offset_x =
      outfit_data->has_offset ? static_cast<float>(outfit_data->offset_x) * zoom
                              : 0.0f;
  const float offset_y =
      outfit_data->has_offset ? static_cast<float>(outfit_data->offset_y) * zoom
                              : 0.0f;
  const bool has_template = (layers >= 2);

  std::array<int, 32> y_order{};
  size_t y_order_count = 0;
  y_order[y_order_count++] = 0;
  for (int yp = 1; yp < pattern_y && y_order_count < y_order.size(); ++yp) {
    if (yp - 1 < 31 && (addons & (1u << (yp - 1)))) {
      y_order[y_order_count++] = yp;
    }
  }
  if (y_order_count > 2 && shouldReverseAddons(*outfit_data, dir)) {
    std::reverse(y_order.begin() + 1,
                 y_order.begin() + static_cast<std::ptrdiff_t>(y_order_count));
  }

  constexpr size_t STACK_SLOTS = 256;
  constexpr size_t STACK_AXES = 16;
  std::array<Rendering::Texture *, STACK_SLOTS> stack_textures{};
  std::vector<Rendering::Texture *> heap_textures;
  const size_t cell_stride = static_cast<size_t>(width) * height;
  const size_t total_slots = static_cast<size_t>(pattern_y) * cell_stride;
  Rendering::Texture **textures = stack_textures.data();
  if (total_slots > STACK_SLOTS) {
    heap_textures.assign(total_slots, nullptr);
    textures = heap_textures.data();
  }

  std::array<int, STACK_AXES> stack_col_w{};
  std::array<int, STACK_AXES> stack_row_h{};
  std::vector<int> heap_col_w;
  std::vector<int> heap_row_h;
  int *col_widths = stack_col_w.data();
  int *row_heights = stack_row_h.data();
  if (width > static_cast<int>(STACK_AXES)) {
    heap_col_w.assign(static_cast<size_t>(width), 32);
    col_widths = heap_col_w.data();
  } else {
    std::fill(stack_col_w.begin(), stack_col_w.begin() + width, 32);
  }
  if (height > static_cast<int>(STACK_AXES)) {
    heap_row_h.assign(static_cast<size_t>(height), 32);
    row_heights = heap_row_h.data();
  } else {
    std::fill(stack_row_h.begin(), stack_row_h.begin() + height, 32);
  }

  for (size_t yi = 0; yi < y_order_count; ++yi) {
    const int addon_y = y_order[yi];
    for (int h = 0; h < height; ++h) {
      for (int w = 0; w < width; ++w) {
        const uint32_t base_idx = Utils::SpriteUtils::getOutfitSpriteIndex(
            outfit_data, use_walking_group, w, h, 0, dir, addon_y, z_pattern,
            frame);
        if (base_idx >= sprites.size()) {
          continue;
        }
        const uint32_t base_id = sprites[base_idx];
        if (base_id == 0) {
          continue;
        }

        Rendering::Texture *texture = nullptr;
        if (has_template && sprite_manager) {
          const uint32_t tmpl_idx = Utils::SpriteUtils::getOutfitSpriteIndex(
              outfit_data, use_walking_group, w, h, 1, dir, addon_y, z_pattern,
              frame);
          const uint32_t tmpl_id =
              (tmpl_idx < sprites.size()) ? sprites[tmpl_idx] : 0u;
          texture =
              sprite_manager->getCreatureSpriteService().getColorizedOutfitSprite(
                  base_id, tmpl_id, head, body, legs, feet);
        }
        if (!texture && overlay_cache) {
          texture = &overlay_cache->getTextureOrPlaceholder(base_id);
        }
        if (!texture) {
          continue;
        }

        col_widths[w] =
            std::max(col_widths[w], static_cast<int>(texture->getWidth()));
        row_heights[h] =
            std::max(row_heights[h], static_cast<int>(texture->getHeight()));
        textures[static_cast<size_t>(addon_y) * cell_stride +
                 static_cast<size_t>(h) * width + w] = texture;
      }
    }
  }

  const float se_x = screen_pos.x + tile_size - offset_x;
  const float se_y = screen_pos.y + tile_size - offset_y;
  bool any_rendered = false;

  for (size_t yi = 0; yi < y_order_count; ++yi) {
    const int addon_y = y_order[yi];
    float y_off = 0.0f;
    for (int h = 0; h < height; ++h) {
      const float cell_se_y = se_y - y_off;
      float x_off = 0.0f;
      for (int w = 0; w < width; ++w) {
        const float cell_se_x = se_x - x_off;
        if (Rendering::Texture *texture =
                textures[static_cast<size_t>(addon_y) * cell_stride +
                         static_cast<size_t>(h) * width + w]) {
          emitEdgeSnappedTextureQuad(draw_list, *texture, cell_se_x, cell_se_y,
                                     zoom, tint);
          any_rendered = true;
        }
        x_off += static_cast<float>(col_widths[w]) * zoom;
      }
      y_off += static_cast<float>(row_heights[h]) * zoom;
    }
  }

  return any_rendered;
}

void OutfitOverlay::renderName(ImDrawList *draw_list, const std::string &name,
                               const glm::vec2 &center, float sprite_height,
                               float /*zoom*/) {
  if (!draw_list || name.empty()) {
    return;
  }

  ImVec2 text_size = ImGui::CalcTextSize(name.c_str());
  ImVec2 text_pos(center.x - text_size.x / 2.0f,
                  center.y - sprite_height / 2.0f - text_size.y - 4.0f);
  constexpr float padding = 2.0f;
  draw_list->AddRectFilled(
      ImVec2(text_pos.x - padding, text_pos.y - 1),
      ImVec2(text_pos.x + text_size.x + padding, text_pos.y + text_size.y + 1),
      IM_COL32(0, 0, 0, 180), 2.0f);
  draw_list->AddText(text_pos, Config::Colors::SPAWN_TEXT, name.c_str());
}

} // namespace Rendering
} // namespace MapEditor
