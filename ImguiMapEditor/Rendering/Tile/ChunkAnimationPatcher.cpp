#include "Rendering/Tile/ChunkAnimationPatcher.h"
#include "IO/Readers/DatReaderBase.h"
#include "Rendering/Animation/CreatureAnimation.h"
#include "Rendering/Animation/ItemAnimation.h"
#include "Rendering/Resources/SpriteAtlasLUT.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/Visual/SpriteUtils.h"
#include <algorithm>
#include <cmath>
#include <tuple>

namespace MapEditor::Rendering {

namespace {

[[nodiscard]] uint32_t resolveAnimatedItemSpriteId(const Domain::ItemType &t,
                                                   int frame,
                                                   uint16_t pattern_layer_base,
                                                   uint16_t cell_index,
                                                   uint32_t sprite_id_offset) noexcept {
  const int frames = std::max<int>(1, t.frames);
  const int pat_x = std::max<int>(1, t.pattern_x);
  const int pat_y = std::max<int>(1, t.pattern_y);
  const int pat_z = std::max<int>(1, t.pattern_z);
  const int layers = std::max<int>(1, t.layers);
  const int width = std::max<int>(1, t.width);
  const int height = std::max<int>(1, t.height);
  const size_t frame_stride =
      static_cast<size_t>(pat_z) * pat_y * pat_x * layers;
  size_t sprite_index =
      (static_cast<size_t>(frame % frames) * frame_stride +
       pattern_layer_base) *
          static_cast<size_t>(height) * width +
      cell_index;
  if (sprite_index >= t.sprite_ids.size()) {
    sprite_index %= t.sprite_ids.size();
  }

  uint32_t new_id = t.sprite_ids[sprite_index];
  if (new_id > 0 && sprite_id_offset > 0) {
    new_id += sprite_id_offset;
  }
  return new_id;
}

[[nodiscard]] auto makeSyncVariantKey(const AnimatedPatch &p) noexcept {
  return std::tuple{
      p.item_type,
      p.pattern_layer_base,
      p.cell_index,
      p.sprite_id_offset,
      p.current_sprite_id,
      p.last_pixel_w,
      p.last_pixel_h,
      p.single_cell_1x1,
  };
}

void queueItemTransitionForInstance(ChunkSpriteCache &cache,
                                    const ChunkSpriteCache::CachedChunk *cached,
                                    uint32_t local_instance_index,
                                    float anchor_x, float anchor_y,
                                    bool patch_rect, float dx_offset,
                                    float dy_offset, float qw, float qh,
                                    uint32_t sprite_id) {
  if (patch_rect) {
    cache.queueInstanceRectAndSpriteIdPatch(
        cached, local_instance_index, std::round(anchor_x - dx_offset),
        std::round(anchor_y - dy_offset), qw, qh, sprite_id);
  } else {
    cache.queueSpriteIdPatch(cached, local_instance_index, sprite_id);
  }
}

void patchSyncItemGroups(ChunkSpriteCache &cache,
                         ChunkSpriteCache::CachedChunk *cached,
                         Services::SpriteManager &sprite_manager,
                         int64_t global_ms,
                         std::vector<uint32_t> &missing_sprites,
                         bool &any_missing, bool &needs_rebake) {
  auto &compiled = cached->compiled_item_patches;
  for (auto &group : compiled.sync_groups) {
    const Domain::ItemType *t = group.item_type;
    if (!t || t->sprite_ids.empty()) {
      continue;
    }

    const int phase = ItemAnimation::getPhase(*t, global_ms, 0, 0, 0);
    if (phase == group.last_phase && !cached->has_pending_anim_sprites) {
      continue;
    }

    bool group_missing = false;
    const size_t slot_end =
        static_cast<size_t>(group.first_slot) + group.slot_count;
    for (size_t s = group.first_slot; s < slot_end; ++s) {
      auto &slot = compiled.sync_slots[s];
      const uint32_t new_id = resolveAnimatedItemSpriteId(
          *t, phase, slot.pattern_layer_base, slot.cell_index,
          slot.sprite_id_offset);

      const size_t inst_end =
          static_cast<size_t>(slot.first_instance) + slot.instance_count;

      if (new_id == 0) {
        if (slot.current_sprite_id != 0) {
          const bool reset_rect =
              slot.single_cell_1x1 &&
              (slot.last_pixel_w != 32 || slot.last_pixel_h != 32);
          for (size_t i = slot.first_instance; i < inst_end; ++i) {
            const auto &inst = compiled.sync_instances[i];
            queueItemTransitionForInstance(
                cache, cached, inst.local_instance_index, inst.anchor_x,
                inst.anchor_y, reset_rect, 0.0f, 0.0f, 32.0f, 32.0f,
                SpriteAtlasLUT::TRANSPARENT_LUT_ID);
          }
          slot.current_sprite_id = 0;
          if (reset_rect) {
            slot.last_pixel_w = 32;
            slot.last_pixel_h = 32;
          }
        }
        continue;
      }

      if (new_id == slot.current_sprite_id) {
        continue;
      }

      const AtlasRegion *reg = sprite_manager.getSpriteRegion(new_id);
      if (reg) {
        const uint16_t rw = static_cast<uint16_t>(reg->pixel_width);
        const uint16_t rh = static_cast<uint16_t>(reg->pixel_height);
        const bool dims_changed =
            (rw != slot.last_pixel_w || rh != slot.last_pixel_h);
        const bool patch_rect = dims_changed && slot.single_cell_1x1;
        if (dims_changed && !slot.single_cell_1x1) {
          needs_rebake = true;
          continue;
        }
        const float qw = static_cast<float>(rw);
        const float qh = static_cast<float>(rh);
        const float ox = static_cast<float>(std::max(0, reg->pixel_width - 32));
        const float oy =
            static_cast<float>(std::max(0, reg->pixel_height - 32));
        for (size_t i = slot.first_instance; i < inst_end; ++i) {
          const auto &inst = compiled.sync_instances[i];
          queueItemTransitionForInstance(cache, cached,
                                         inst.local_instance_index,
                                         inst.anchor_x, inst.anchor_y,
                                         patch_rect, ox, oy, qw, qh, new_id);
        }
        slot.current_sprite_id = new_id;
        slot.last_pixel_w = rw;
        slot.last_pixel_h = rh;
      } else if (!sprite_manager.isFailed(new_id)) {
        missing_sprites.push_back(new_id);
        any_missing = true;
        group_missing = true;
      }
    }

    group.last_phase = group_missing ? -1 : phase;
  }
}

void patchAsyncItems(ChunkSpriteCache &cache,
                     ChunkSpriteCache::CachedChunk *cached,
                     Services::SpriteManager &sprite_manager,
                     int64_t global_ms,
                     std::vector<uint32_t> &missing_sprites,
                     bool &any_missing, bool &needs_rebake) {
  for (auto &patch : cached->compiled_item_patches.async_patches) {
    const Domain::ItemType *t = patch.item_type;
    if (!t || t->sprite_ids.empty()) {
      continue;
    }

    const int frame = ItemAnimation::getPhase(
        *t, global_ms, patch.tile_x, patch.tile_y, patch.tile_z);
    const uint32_t new_id = resolveAnimatedItemSpriteId(
        *t, frame, patch.pattern_layer_base, patch.cell_index,
        patch.sprite_id_offset);

    if (new_id == 0) {
      if (patch.current_sprite_id != 0) {
        const bool reset_rect =
            patch.single_cell_1x1 &&
            (patch.last_pixel_w != 32 || patch.last_pixel_h != 32);
        queueItemTransitionForInstance(
            cache, cached, patch.local_instance_index, patch.anchor_x,
            patch.anchor_y, reset_rect, 0.0f, 0.0f, 32.0f, 32.0f,
            SpriteAtlasLUT::TRANSPARENT_LUT_ID);
        patch.current_sprite_id = 0;
        if (reset_rect) {
          patch.last_pixel_w = 32;
          patch.last_pixel_h = 32;
        }
      }
      continue;
    }

    if (new_id == patch.current_sprite_id) {
      continue;
    }

    const AtlasRegion *reg = sprite_manager.getSpriteRegion(new_id);
    if (reg) {
      const uint16_t rw = static_cast<uint16_t>(reg->pixel_width);
      const uint16_t rh = static_cast<uint16_t>(reg->pixel_height);
      const bool dims_changed =
          (rw != patch.last_pixel_w || rh != patch.last_pixel_h);
      const bool patch_rect = dims_changed && patch.single_cell_1x1;
      if (dims_changed && !patch.single_cell_1x1) {
        needs_rebake = true;
        continue;
      }
      const float qw = static_cast<float>(rw);
      const float qh = static_cast<float>(rh);
      const float ox = static_cast<float>(std::max(0, reg->pixel_width - 32));
      const float oy = static_cast<float>(std::max(0, reg->pixel_height - 32));
      queueItemTransitionForInstance(
          cache, cached, patch.local_instance_index, patch.anchor_x,
          patch.anchor_y, patch_rect, ox, oy, qw, qh, new_id);
      patch.current_sprite_id = new_id;
      patch.last_pixel_w = rw;
      patch.last_pixel_h = rh;
    } else if (!sprite_manager.isFailed(new_id)) {
      missing_sprites.push_back(new_id);
      any_missing = true;
    }
  }
}

} // namespace

void compileAnimatedPatches(std::span<const AnimatedPatch> raw_patches,
                            int64_t baked_global_ms, bool has_pending_sprites,
                            CompiledAnimatedPatches &out) {
  out.clear();
  if (raw_patches.empty()) {
    return;
  }

  std::vector<size_t> sync_indices;
  sync_indices.reserve(raw_patches.size());
  for (size_t i = 0; i < raw_patches.size(); ++i) {
    const AnimatedPatch &p = raw_patches[i];
    if (!p.item_type || p.item_type->sprite_ids.empty()) {
      continue;
    }
    if (ItemAnimation::isAsync(*p.item_type)) {
      out.async_patches.push_back(p);
    } else {
      sync_indices.push_back(i);
    }
  }

  if (sync_indices.empty()) {
    return;
  }

  std::sort(sync_indices.begin(), sync_indices.end(),
            [&](size_t a, size_t b) noexcept {
              return makeSyncVariantKey(raw_patches[a]) <
                     makeSyncVariantKey(raw_patches[b]);
            });

  out.sync_instances.reserve(sync_indices.size());
  const Domain::ItemType *prev_type = nullptr;
  auto prev_key = makeSyncVariantKey(raw_patches[sync_indices.front()]);
  bool have_slot = false;

  for (const size_t idx : sync_indices) {
    const AnimatedPatch &p = raw_patches[idx];
    if (p.item_type != prev_type) {
      prev_type = p.item_type;
      have_slot = false;
      out.sync_groups.push_back(SyncAnimatedItemGroup{
          .item_type = p.item_type,
          .last_phase =
              has_pending_sprites
                  ? -1
                  : ItemAnimation::getPhase(*p.item_type, baked_global_ms, 0, 0,
                                            0),
          .first_slot = static_cast<uint32_t>(out.sync_slots.size()),
          .slot_count = 0u,
      });
    }

    const auto key = makeSyncVariantKey(p);
    if (!have_slot || key != prev_key) {
      prev_key = key;
      have_slot = true;
      out.sync_slots.push_back(SyncAnimatedVariantSlot{
          .pattern_layer_base = p.pattern_layer_base,
          .cell_index = p.cell_index,
          .sprite_id_offset = p.sprite_id_offset,
          .current_sprite_id = p.current_sprite_id,
          .last_pixel_w = p.last_pixel_w,
          .last_pixel_h = p.last_pixel_h,
          .single_cell_1x1 = p.single_cell_1x1,
          .first_instance = static_cast<uint32_t>(out.sync_instances.size()),
          .instance_count = 0u,
      });
      ++out.sync_groups.back().slot_count;
    }

    out.sync_instances.push_back(SyncAnimatedInstance{
        .local_instance_index = p.local_instance_index,
        .anchor_x = p.anchor_x,
        .anchor_y = p.anchor_y,
    });
    ++out.sync_slots.back().instance_count;
  }
}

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
    patchSyncItemGroups(cache, cached, sprite_manager, anim_ticks.global_ms,
                        missing_sprites, any_missing, needs_rebake);
    patchAsyncItems(cache, cached, sprite_manager, anim_ticks.global_ms,
                    missing_sprites, any_missing, needs_rebake);
  }

  if (patch_creatures) {
    const IO::ClientItem *last_outfit_data = nullptr;
    ResolvedCreatureFrame last_resolved{};

    for (auto &cp : cached->creature_animated_patches) {
      if (!cp.outfit_data || !cp.sprites || cp.sprites->empty()) {
        continue;
      }

      ResolvedCreatureFrame res{};
      if (cp.outfit_data == last_outfit_data) {
        res = last_resolved;
      } else {
        res = CreatureAnimation::resolveStandingFrame(
            *cp.outfit_data, true, anim_ticks.creature_ms);
        last_outfit_data = cp.outfit_data;
        last_resolved = res;
      }

      if (!cached->has_pending_anim_sprites &&
          res.use_walking_group == cp.use_walking_group &&
          static_cast<int16_t>(res.frame) == cp.last_frame) {
        continue;
      }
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
          if (cp.single_cell_1x1 &&
              (cp.last_pixel_w != 32 || cp.last_pixel_h != 32)) {
            cache.queueInstanceRectAndSpriteIdPatch(
                cached, cp.local_instance_index, std::round(cp.se_x - 32.0f),
                std::round(cp.se_y - 32.0f), 32.0f, 32.0f,
                SpriteAtlasLUT::TRANSPARENT_LUT_ID);
            cp.last_pixel_w = 32;
            cp.last_pixel_h = 32;
          } else {
            cache.queueSpriteIdPatch(cached, cp.local_instance_index,
                                     SpriteAtlasLUT::TRANSPARENT_LUT_ID);
          }
          cp.current_lut_id = SpriteAtlasLUT::TRANSPARENT_LUT_ID;
        }
        cp.last_frame = static_cast<int16_t>(res.frame);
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
        const uint16_t rw = static_cast<uint16_t>(region->pixel_width);
        const uint16_t rh = static_cast<uint16_t>(region->pixel_height);
        const bool dims_changed =
            (rw != cp.last_pixel_w || rh != cp.last_pixel_h);
        if (dims_changed && cp.single_cell_1x1) {
          const float qw = static_cast<float>(rw);
          const float qh = static_cast<float>(rh);
          const float dx = std::round(cp.se_x - std::max(qw, 32.0f));
          const float dy = std::round(cp.se_y - std::max(qh, 32.0f));
          cache.queueInstanceRectAndSpriteIdPatch(
              cached, cp.local_instance_index, dx, dy, qw, qh, lut_id);
          cp.current_lut_id = lut_id;
          cp.last_pixel_w = rw;
          cp.last_pixel_h = rh;
        } else {
          if (dims_changed) {
            needs_rebake = true;
            continue;
          }
          if (lut_id != cp.current_lut_id) {
            cache.queueSpriteIdPatch(cached, cp.local_instance_index, lut_id);
            cp.current_lut_id = lut_id;
            cp.last_pixel_w = rw;
            cp.last_pixel_h = rh;
          }
        }
        cp.last_frame = static_cast<int16_t>(res.frame);
      } else {
        cp.last_frame = -1;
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
