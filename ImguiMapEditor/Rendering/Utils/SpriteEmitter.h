#pragma once

#include "../Backend/SpriteBatch.h"
#include "../Backend/TileInstance.h"
#include "../Resources/AtlasManager.h"
#include "../Tile/AnimatedPatch.h"
#include <vector>

namespace MapEditor {
namespace Rendering {

/**
 * Unified sprite emission logic.
 * Handles switching between immediate rendering (SpriteBatch) and
 * deferred caching (SpriteInstance or TileInstance vectors).
 */
class SpriteEmitter {
public:
  explicit SpriteEmitter(SpriteBatch &batch) : batch_(batch) {}

  void setCache(std::vector<SpriteInstance> *cache) { cache_ = cache; }
  void setTileCache(std::vector<TileInstance> *cache) { tile_cache_ = cache; }
  void setAnimatedPatches(std::vector<AnimatedPatch> *patches) {
    anim_patches_ = patches;
  }
  void setCreatureAnimatedPatches(std::vector<CreatureAnimatedPatch> *patches) {
    creature_anim_patches_ = patches;
  }

  bool hasTileCache() const { return tile_cache_ != nullptr; }
  bool hasCache() const { return cache_ != nullptr; }
  std::vector<AnimatedPatch> *getAnimatedPatches() const {
    return anim_patches_;
  }
  std::vector<CreatureAnimatedPatch> *getCreatureAnimatedPatches() const {
    return creature_anim_patches_;
  }
  uint32_t getTileCacheCount() const {
    return tile_cache_ ? static_cast<uint32_t>(tile_cache_->size()) : 0u;
  }

  // Emit sprite using UV coordinates (AtlasRegion)
  // Used for immediate rendering or legacy caching. Quantizes tint channels
  // identically to TileInstance::packRgba8 (UBYTE4_NORM) so renderDynamic
  // stays bit-identical to renderCached across fractional alphas (e.g. 0.7f).
  inline void emit(float x, float y, float w, float h, const AtlasRegion &region,
                   float r, float g, float b, float a, uint32_t flags = 0,
                   uint32_t house_id = 0) {
    const float qr = TileInstance::quantizeUnorm8(r);
    const float qg = TileInstance::quantizeUnorm8(g);
    const float qb = TileInstance::quantizeUnorm8(b);
    const float qa = TileInstance::quantizeUnorm8(a);
    if (cache_) {
      cache_->push_back({.x = x,
                         .y = y,
                         .w = w,
                         .h = h,
                         .u_min = region.u_min,
                         .v_min = region.v_min,
                         .u_max = region.u_max,
                         .v_max = region.v_max,
                         .r = qr,
                         .g = qg,
                         .b = qb,
                         .a = qa,
                         .atlas_layer = static_cast<float>(region.atlas_index),
                         .flags = flags,
                         .house_id = house_id});
    } else {
      batch_.draw(x, y, w, h, region, qr, qg, qb, qa, flags, house_id);
    }
  }

  inline void emitById(float x, float y, float w, float h, uint32_t sprite_id,
                       float r, float g, float b, float a, uint32_t flags = 0,
                       uint32_t house_id = 0) {
    if (tile_cache_) {
      tile_cache_->push_back({.x = x,
                              .y = y,
                              .w = w,
                              .h = h,
                              .sprite_id = sprite_id,
                              .flags = flags,
                              .rgba8 = TileInstance::packRgba8(r, g, b, a),
                              .house_id = house_id});
    }
  }

private:
  SpriteBatch &batch_;
  std::vector<SpriteInstance> *cache_ = nullptr;
  std::vector<TileInstance> *tile_cache_ = nullptr;
  std::vector<AnimatedPatch> *anim_patches_ = nullptr;
  std::vector<CreatureAnimatedPatch> *creature_anim_patches_ = nullptr;
};

} // namespace Rendering
} // namespace MapEditor
