#include "OutfitOverlay.h"
#include "Core/Config.h"
#include "Rendering/Animation/CreatureAnimation.h"
#include "Rendering/Animation/ItemAnimation.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include "Utils/PatternCalculator.h"
#include <algorithm>
#include <array>
#include <cmath>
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

} // namespace

bool OutfitOverlay::render(ImDrawList *draw_list, const Domain::Outfit &outfit,
                           Services::ClientDataService *client_data,
                           Services::SpriteManager *sprite_manager,
                           OverlaySpriteCache *overlay_cache,
                           const glm::vec2 &screen_pos, float zoom,
                           uint8_t direction, int animation_frame, ImU32 tint,
                           bool animate, int64_t elapsed_ms) {
  if (!draw_list || !client_data || !sprite_manager) {
    return false;
  }

  // Support lookItem disguises
  if (outfit.lookType == 0 && outfit.lookItem > 0) {
    if (!overlay_cache) {
      return false;
    }
    const Domain::ItemType *item_type =
        client_data->getItemTypeByServerId(outfit.lookItem);
    if (!item_type) {
      item_type = client_data->getItemTypeByClientId(outfit.lookItem);
    }
    if (!item_type || item_type->sprite_ids.empty()) {
      return false;
    }
    const auto pat = Utils::calculateUiPattern(*item_type);
    const int frames = std::max<int>(1, item_type->frames);
    const int frame =
        (animate && frames > 1)
            ? ItemAnimation::getPhase(*item_type, elapsed_ms, 0, 0, 0)
            : 0;
    const size_t idx = Utils::SpriteUtils::getSpriteIndex(
        item_type, 0, 0, 0, pat.x, pat.y, pat.z, frame);
    if (idx >= item_type->sprite_ids.size() || item_type->sprite_ids[idx] == 0) {
      return false;
    }
    auto &tex = overlay_cache->getTextureOrPlaceholder(item_type->sprite_ids[idx]);
    const float tile_size = TILE_SIZE * zoom;
    const float w = static_cast<float>(tex.getWidth()) * zoom;
    const float h = static_cast<float>(tex.getHeight()) * zoom;
    const float ox = static_cast<float>(item_type->draw_offset_x) * zoom;
    const float oy = static_cast<float>(item_type->draw_offset_y) * zoom;
    const float dx = std::round(screen_pos.x + (tile_size - w) - ox);
    const float dy = std::round(screen_pos.y + (tile_size - h) - oy);
    draw_list->AddImage((ImTextureID)(intptr_t)tex.id(), ImVec2(dx, dy),
                        ImVec2(dx + w, dy + h), ImVec2(0, 0), ImVec2(1, 1),
                        tint);
    return true;
  }

  if (outfit.lookType == 0) {
    return false;
  }

  const IO::ClientItem *outfit_data =
      client_data->getOutfitData(outfit.lookType);
  if (!outfit_data) {
    return false;
  }

  bool use_walk = false;
  int frame = 0;
  if (animate) {
    const auto res = CreatureAnimation::resolveStandingFrame(
        *outfit_data, true, elapsed_ms);
    use_walk = res.use_walking_group;
    frame = res.frame;
  } else if (animation_frame > 0) {
    if (!outfit_data->walk_sprite_ids.empty() && outfit_data->walk_frames > 0) {
      use_walk = true;
      frame = animation_frame % outfit_data->walk_frames;
    } else {
      const int frames = std::max<int>(1, outfit_data->frames);
      frame = animation_frame % frames;
    }
  }

  const std::vector<uint32_t> &sprites =
      selectOutfitSprites(*outfit_data, use_walk);
  if (sprites.empty()) {
    return false;
  }

  const int pat_x = std::max<int>(
      1, use_walk ? outfit_data->walk_pattern_x : outfit_data->pattern_x);
  const int dir = ((static_cast<int>(direction) % pat_x) + pat_x) % pat_x;

  bool any_rendered = false;
  int mount_z = 0;
  if (outfit.lookMount > 0 && outfit_data->pattern_z > 1) {
    if (const IO::ClientItem *mount_data =
            client_data->getOutfitData(outfit.lookMount)) {
      bool mount_walk = false;
      int mount_frame = 0;
      if (animate) {
        const auto mres = CreatureAnimation::resolveStandingFrame(
            *mount_data, true, elapsed_ms);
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
            draw_list, mount_data, msprites, mount_walk, mdir, mount_frame, 0,
            0, static_cast<uint8_t>(outfit.lookMountHead),
            static_cast<uint8_t>(outfit.lookMountBody),
            static_cast<uint8_t>(outfit.lookMountLegs),
            static_cast<uint8_t>(outfit.lookMountFeet), sprite_manager,
            overlay_cache, screen_pos, zoom, tint);
        mount_z = 1;
      }
    }
  }

  any_rendered |= renderOutfitLayer(
      draw_list, outfit_data, sprites, use_walk, dir, frame, mount_z,
      outfit.lookAddons, static_cast<uint8_t>(outfit.lookHead),
      static_cast<uint8_t>(outfit.lookBody),
      static_cast<uint8_t>(outfit.lookLegs),
      static_cast<uint8_t>(outfit.lookFeet), sprite_manager, overlay_cache,
      screen_pos, zoom, tint);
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
      outfit_data->has_offset ? outfit_data->offset_x * zoom : 0.0f;
  const float offset_y =
      outfit_data->has_offset ? outfit_data->offset_y * zoom : 0.0f;
  const bool has_template = (layers >= 2);

  std::vector<int> y_order;
  y_order.push_back(0);
  for (int yp = 1; yp < pattern_y; ++yp) {
    if (yp - 1 < 31 && (addons & (1u << (yp - 1)))) {
      y_order.push_back(yp);
    }
  }
  if (y_order.size() > 2 && shouldReverseAddons(*outfit_data, dir)) {
    std::reverse(y_order.begin() + 1, y_order.end());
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

  for (int addon_y : y_order) {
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
        if (has_template) {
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

  for (int addon_y : y_order) {
    float y_off = 0.0f;
    for (int h = 0; h < height; ++h) {
      const float cell_se_y = se_y - y_off;
      float x_off = 0.0f;
      for (int w = 0; w < width; ++w) {
        const float cell_se_x = se_x - x_off;
        if (Rendering::Texture *texture =
                textures[static_cast<size_t>(addon_y) * cell_stride +
                         static_cast<size_t>(h) * width + w]) {
          const float tex_w = static_cast<float>(texture->getWidth()) * zoom;
          const float tex_h = static_cast<float>(texture->getHeight()) * zoom;
          draw_list->AddImage(
              (ImTextureID)(intptr_t)texture->id(),
              ImVec2(std::round(cell_se_x - tex_w),
                     std::round(cell_se_y - tex_h)),
              ImVec2(std::round(cell_se_x - tex_w) + tex_w,
                     std::round(cell_se_y - tex_h) + tex_h),
              ImVec2(0, 0), ImVec2(1, 1), tint);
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
