#include "OutfitOverlay.h"
#include "../../Core/OutfitColors.h"
#include "Core/Config.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <spdlog/spdlog.h>
#include <vector>

namespace MapEditor {
namespace Rendering {

bool OutfitOverlay::render(ImDrawList *draw_list, const Domain::Outfit &outfit,
                           Services::ClientDataService *client_data,
                           Services::SpriteManager *sprite_manager,
                           OverlaySpriteCache *overlay_cache,
                           const glm::vec2 &screen_pos, float zoom,
                           uint8_t direction, int animation_frame, ImU32 tint) {
  if (!draw_list || !client_data || !sprite_manager)
    return false;
  if (outfit.lookType == 0)
    return false;

  // Get outfit data from DAT
  const IO::ClientItem *outfit_data =
      client_data->getOutfitData(outfit.lookType);
  if (!outfit_data || outfit_data->sprite_ids.empty()) {
    return false;
  }

  // Get dimensions
  int width = std::max<int>(1, outfit_data->width);
  int height = std::max<int>(1, outfit_data->height);
  int layers = std::max<int>(1, outfit_data->layers);
  int pattern_x = std::max<int>(1, outfit_data->pattern_x); // directions
  int pattern_y = std::max<int>(1, outfit_data->pattern_y); // addons
  int pattern_z = std::max<int>(1, outfit_data->pattern_z); // mount (0/1)
  int frames = std::max<int>(1, outfit_data->frames);

  float tile_size = Config::Rendering::TILE_SIZE * zoom;

  // Apply displacement offset from DAT (center creature within tile)
  float offset_x =
      outfit_data->has_offset ? outfit_data->offset_x * zoom : 0.0f;
  float offset_y =
      outfit_data->has_offset ? outfit_data->offset_y * zoom : 0.0f;

  // Direction maps to pattern_x (0=S, 1=E, 2=N, 3=W in Tibia)
  int dir = 2 % pattern_x; // Default to South-facing
  if (direction < pattern_x) {
    dir = direction;
  }
  // Use animation_frame modulo available frames (clamp to valid range)
  int frame = (frames > 1) ? (animation_frame % frames) : 0;
  int mount_z = 0; // no mount

  // Check if outfit has template layer (layers >= 2)
  bool has_template = (layers >= 2);

  // Resolve all active addon/cell textures first so column widths & row heights
  // handle >32x32 sprites and multi-tile strides identically to CreatureRenderer.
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

  for (int addon_y = 0; addon_y < pattern_y; ++addon_y) {
    if (addon_y > 0 && !(outfit.lookAddons & (1 << (addon_y - 1)))) {
      continue;
    }

    for (int h = 0; h < height; ++h) {
      for (int w = 0; w < width; ++w) {
        uint32_t base_sprite_idx = Utils::SpriteUtils::getSpriteIndex(
            outfit_data, w, h, 0, dir, addon_y, mount_z, frame);

        if (base_sprite_idx >= outfit_data->sprite_ids.size()) {
          continue;
        }

        uint32_t base_sprite_id = outfit_data->sprite_ids[base_sprite_idx];
        if (base_sprite_id == 0)
          continue;

        Rendering::Texture *texture = nullptr;

        if (has_template) {
          uint32_t template_sprite_idx = Utils::SpriteUtils::getSpriteIndex(
              outfit_data, w, h, 1, dir, addon_y, mount_z, frame);
          uint32_t template_sprite_id = 0;
          if (template_sprite_idx < outfit_data->sprite_ids.size()) {
            template_sprite_id = outfit_data->sprite_ids[template_sprite_idx];
          }

          texture = sprite_manager->getCreatureSpriteService()
                        .getColorizedOutfitSprite(
                            base_sprite_id, template_sprite_id,
                            static_cast<uint8_t>(outfit.lookHead),
                            static_cast<uint8_t>(outfit.lookBody),
                            static_cast<uint8_t>(outfit.lookLegs),
                            static_cast<uint8_t>(outfit.lookFeet));
        }

        if (!texture && overlay_cache) {
          texture = &overlay_cache->getTextureOrPlaceholder(base_sprite_id);
        }

        if (!texture)
          continue;

        col_widths[w] =
            std::max(col_widths[w], static_cast<int>(texture->getWidth()));
        row_heights[h] =
            std::max(row_heights[h], static_cast<int>(texture->getHeight()));
        const size_t idx = static_cast<size_t>(addon_y) * cell_stride +
                           static_cast<size_t>(h) * width + w;
        textures[idx] = texture;
      }
    }
  }

  const float se_x = screen_pos.x + tile_size - offset_x;
  const float se_y = screen_pos.y + tile_size - offset_y;

  bool any_rendered = false;

  for (int addon_y = 0; addon_y < pattern_y; ++addon_y) {
    if (addon_y > 0 && !(outfit.lookAddons & (1 << (addon_y - 1)))) {
      continue;
    }

    float y_off = 0.0f;
    for (int h = 0; h < height; ++h) {
      const float cell_se_y = se_y - y_off;
      float x_off = 0.0f;
      for (int w = 0; w < width; ++w) {
        const float cell_se_x = se_x - x_off;
        const size_t idx = static_cast<size_t>(addon_y) * cell_stride +
                           static_cast<size_t>(h) * width + w;
        if (Rendering::Texture *texture = textures[idx]) {
          const float tex_w = static_cast<float>(texture->getWidth()) * zoom;
          const float tex_h = static_cast<float>(texture->getHeight()) * zoom;
          const float draw_x = std::round(cell_se_x - tex_w);
          const float draw_y = std::round(cell_se_y - tex_h);

          draw_list->AddImage(
              (ImTextureID)(intptr_t)texture->id(), ImVec2(draw_x, draw_y),
              ImVec2(draw_x + tex_w, draw_y + tex_h), ImVec2(0, 0),
              ImVec2(1, 1), // UV coords (full texture)
              tint          // Apply lighting tint
          );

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
                               float zoom) {
  if (!draw_list || name.empty())
    return;

  if (!draw_list || name.empty())
    return;

  // Zoom check removed - controlled by caller (SpawnLabelOverlay + LOD Policy)

  ImVec2 text_size = ImGui::CalcTextSize(name.c_str());

  // Position above the sprite
  ImVec2 text_pos(center.x - text_size.x / 2.0f,
                  center.y - sprite_height / 2.0f - text_size.y - 4.0f);

  // Background for readability
  float padding = 2.0f;
  draw_list->AddRectFilled(
      ImVec2(text_pos.x - padding, text_pos.y - 1),
      ImVec2(text_pos.x + text_size.x + padding, text_pos.y + text_size.y + 1),
      IM_COL32(0, 0, 0, 180),
      2.0f // Rounded corners
  );

  // Draw text
  draw_list->AddText(text_pos, Config::Colors::SPAWN_TEXT, name.c_str());
}

} // namespace Rendering
} // namespace MapEditor
