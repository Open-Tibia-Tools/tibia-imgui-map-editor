#include "Rendering/Tile/ChunkAnimationPatcher.h"
#include "IO/Readers/DatReaderBase.h"
#include "Rendering/Animation/CreatureAnimation.h"
#include "Rendering/Animation/ItemAnimation.h"
#include "Rendering/Resources/SpriteAtlasLUT.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/Visual/SpriteUtils.h"
#include <algorithm>

namespace MapEditor::Rendering {

bool updateChunkAnimatedPatches(ChunkSpriteCache &cache,
                                ChunkSpriteCache::CachedChunk *cached,
                                Services::SpriteManager &sprite_manager,
                                const AnimationTicks &anim_ticks,
                                bool patch_items, bool patch_creatures,
                                std::vector<uint32_t> &missing_sprites) {
  if (!cached) {
    return true;
  }

  bool any_missing = false;
  bool needs_rebake = false;

  if (patch_items) {
    for (auto &patch : cached->animated_patches) {
      const Domain::ItemType *t = patch.item_type;
      if (!t || t->sprite_ids.empty()) {
        continue;
      }
      const int frames = std::max<int>(1, t->frames);
      const int frame = ItemAnimation::getPhase(
          *t, anim_ticks.global_ms, patch.tile_x, patch.tile_y, patch.tile_z);
      const int pat_x = std::max<int>(1, t->pattern_x);
      const int pat_y = std::max<int>(1, t->pattern_y);
      const int pat_z = std::max<int>(1, t->pattern_z);
      const int layers = std::max<int>(1, t->layers);
      const int width = std::max<int>(1, t->width);
      const int height = std::max<int>(1, t->height);
      const size_t frame_stride =
          static_cast<size_t>(pat_z) * pat_y * pat_x * layers;
      size_t sprite_index = (static_cast<size_t>(frame % frames) * frame_stride +
                             patch.pattern_layer_base) *
                                static_cast<size_t>(height) * width +
                            patch.cell_index;
      if (sprite_index >= t->sprite_ids.size()) {
        sprite_index %= t->sprite_ids.size();
      }

      uint32_t new_id = t->sprite_ids[sprite_index];
      if (new_id > 0 && patch.sprite_id_offset > 0) {
        new_id += patch.sprite_id_offset;
      }

      if (new_id == 0) {
        if (patch.current_sprite_id != 0) {
          cache.queueSpriteIdPatch(cached, patch.local_instance_index,
                                   SpriteAtlasLUT::TRANSPARENT_LUT_ID);
          patch.current_sprite_id = 0;
        }
        continue;
      }

      if (new_id != patch.current_sprite_id) {
        const AtlasRegion *reg = sprite_manager.getSpriteRegion(new_id);
        if (reg) {
          if (static_cast<uint16_t>(reg->pixel_width) != patch.last_pixel_w ||
              static_cast<uint16_t>(reg->pixel_height) != patch.last_pixel_h) {
            needs_rebake = true;
          }
          cache.queueSpriteIdPatch(cached, patch.local_instance_index, new_id);
          patch.current_sprite_id = new_id;
          patch.last_pixel_w = static_cast<uint16_t>(reg->pixel_width);
          patch.last_pixel_h = static_cast<uint16_t>(reg->pixel_height);
        } else if (!sprite_manager.isFailed(new_id)) {
          missing_sprites.push_back(new_id);
          any_missing = true;
        }
      }
    }
  }

  if (patch_creatures) {
    for (auto &cp : cached->creature_animated_patches) {
      if (!cp.outfit_data || !cp.sprites || cp.sprites->empty()) {
        continue;
      }
      const ResolvedCreatureFrame res = CreatureAnimation::resolveStandingFrame(
          *cp.outfit_data, true, anim_ticks.creature_ms);
      if (res.use_walking_group != cp.use_walking_group) {
        needs_rebake = true;
        continue;
      }

      const uint32_t base_idx =
          Services::Visual::SpriteUtils::getOutfitSpriteIndex(
              cp.outfit_data, cp.use_walking_group, cp.cx, cp.cy, 0, cp.dir,
              cp.y_pattern, cp.z_pattern, res.frame);
      if (base_idx >= cp.sprites->size()) {
        continue;
      }
      const uint32_t base_id = (*cp.sprites)[base_idx];
      if (base_id == 0) {
        if (cp.current_lut_id != SpriteAtlasLUT::TRANSPARENT_LUT_ID) {
          cache.queueSpriteIdPatch(cached, cp.local_instance_index,
                                   SpriteAtlasLUT::TRANSPARENT_LUT_ID);
          cp.current_lut_id = SpriteAtlasLUT::TRANSPARENT_LUT_ID;
        }
        continue;
      }

      uint32_t template_id = 0;
      const int layers =
          cp.use_walking_group ? cp.outfit_data->walk_layers
                               : cp.outfit_data->layers;
      if (layers >= 2) {
        const uint32_t t_idx =
            Services::Visual::SpriteUtils::getOutfitSpriteIndex(
                cp.outfit_data, cp.use_walking_group, cp.cx, cp.cy, 1, cp.dir,
                cp.y_pattern, cp.z_pattern, res.frame);
        if (t_idx < cp.sprites->size()) {
          template_id = (*cp.sprites)[t_idx];
        }
      }

      const auto [region, lut_id] =
          sprite_manager.getCreatureSpriteService()
              .getColorizedOutfitRegionWithId(base_id, template_id, cp.head,
                                              cp.body, cp.legs, cp.feet);
      if (region) {
        if (static_cast<uint16_t>(region->pixel_width) != cp.last_pixel_w ||
            static_cast<uint16_t>(region->pixel_height) != cp.last_pixel_h) {
          needs_rebake = true;
        }
        if (lut_id != cp.current_lut_id) {
          cache.queueSpriteIdPatch(cached, cp.local_instance_index, lut_id);
          cp.current_lut_id = lut_id;
          cp.last_pixel_w = static_cast<uint16_t>(region->pixel_width);
          cp.last_pixel_h = static_cast<uint16_t>(region->pixel_height);
        }
      } else {
        if (!sprite_manager.isFailed(base_id)) {
          missing_sprites.push_back(base_id);
          any_missing = true;
        }
        if (template_id != 0 && !sprite_manager.isFailed(template_id)) {
          missing_sprites.push_back(template_id);
          any_missing = true;
        }
      }
    }
  }

  cached->has_pending_anim_sprites = any_missing;
  cached->atlas_sprite_count = sprite_manager.getAtlasSpriteCount();
  if (patch_items) {
    cached->last_anim_ms = anim_ticks.global_ms;
  }
  if (patch_creatures) {
    cached->last_creature_anim_ms = anim_ticks.creature_ms;
  }
  return !needs_rebake;
}

} // namespace MapEditor::Rendering
