#pragma once
#include "Domain/Creature.h"
#include "IO/ISpriteSource.h"
#include "IO/Readers/DatReaderBase.h"
// INTENTIONAL LAYER EXCEPTION: CreatureSpriteService produces
// Rendering::Texture and Rendering::AtlasRegion objects for creature/outfit
// preview (UI) and GPU batch rendering. It composes colorized sprite data
// but delegates all GL uploads to the Rendering layer via AtlasManager.
#include "Rendering/Core/Texture.h"
#include "Rendering/Resources/AtlasManager.h"
#include "Rendering/Resources/SpriteAtlasLUT.h"
#include "SpriteAlphaMaskCache.h"
#include <list>
#include <memory>
#include <optional>
#include <unordered_map>

namespace MapEditor {

namespace IO {
class SprReader;
}

namespace Rendering {
class GpuDevice;
}

namespace Services {

/**
 * Service for colorized outfit sprites and composited creature textures.
 *
 * Handles:
 * - Single-sprite outfit colorization (for UI previews)
 * - Atlas-based colorized outfit regions (for map rendering)
 * - Multi-tile creature compositing with colorization
 */
class CreatureSpriteService {
public:
  /**
   * Create CreatureSpriteService with unified sprite source.
   * @param sprite_source Unified sprite source for raw sprite data access
   * @param atlas_manager AtlasManager for adding colorized sprites to atlas
   */
  CreatureSpriteService(std::shared_ptr<IO::ISpriteSource> sprite_source,
                        Rendering::AtlasManager &atlas_manager);

  /**
   * Backward-compatible constructor accepting SprReader.
   */
  CreatureSpriteService(std::shared_ptr<IO::SprReader> spr_reader,
                        Rendering::AtlasManager &atlas_manager);
  ~CreatureSpriteService() = default;

  void setGpuDevice(Rendering::GpuDevice *device);
  [[nodiscard]] Rendering::GpuDevice *getGpuDevice() const noexcept {
    return device_;
  }
  void setActiveCopyPass(SDL_GPUCopyPass *copy_pass) noexcept {
    active_copy_pass_ = copy_pass;
  }
  [[nodiscard]] SDL_GPUCopyPass *getActiveCopyPass() const noexcept {
    return active_copy_pass_;
  }

  // Non-copyable
  CreatureSpriteService(const CreatureSpriteService &) = delete;
  CreatureSpriteService &operator=(const CreatureSpriteService &) = delete;

  /**
   * Get colorized outfit texture using template-based coloring.
   * Results are cached by (baseSpriteId, templateSpriteId, colorHash).
   *
   * @param base_sprite_id Base sprite ID (layer 0)
   * @param template_sprite_id Template mask sprite ID (layer 1)
   * @param head Head color index (0-132)
   * @param body Body color index (0-132)
   * @param legs Legs color index (0-132)
   * @param feet Feet color index (0-132)
   * @return Texture pointer, or nullptr if failed
   */
  Rendering::Texture *getColorizedOutfitSprite(uint32_t base_sprite_id,
                                               uint32_t template_sprite_id,
                                               uint8_t head, uint8_t body,
                                               uint8_t legs, uint8_t feet);

  /**
   * Get atlas region for a colorized outfit sprite (for GPU batch rendering).
   * Results are cached by (baseSpriteId, templateSpriteId, colorHash).
   *
   * @param base_sprite_id Base sprite ID (layer 0)
   * @param template_sprite_id Template mask sprite ID (layer 1, 0 if none)
   * @param head Head color index (0-132)
   * @param body Body color index (0-132)
   * @param legs Legs color index (0-132)
   * @param feet Feet color index (0-132)
   * @return AtlasRegion pointer for batched rendering, or nullptr
   */
  const Rendering::AtlasRegion *
  getColorizedOutfitRegion(uint32_t base_sprite_id, uint32_t template_sprite_id,
                           uint8_t head, uint8_t body, uint8_t legs,
                           uint8_t feet);

  /**
   * Get both the AtlasRegion and its SpriteAtlasLUT-compatible sprite ID for
   * unified ID-based cached chunk rendering.
   */
  std::pair<const Rendering::AtlasRegion *, uint32_t>
  getColorizedOutfitRegionWithId(uint32_t base_sprite_id,
                                 uint32_t template_sprite_id, uint8_t head,
                                 uint8_t body, uint8_t legs, uint8_t feet);

  void setSpriteLUT(Rendering::SpriteAtlasLUT *lut) { sprite_lut_ = lut; }
  void setAlphaMaskCache(Rendering::SpriteAlphaMaskCache *cache) noexcept {
    alpha_mask_cache_ = cache;
  }

  /**
   * Get composited, colorized creature texture for multi-tile outfits.
   * Handles creatures that span multiple tiles (1x1 to 4x4).
   * Results are cached by creature name hash + outfit colors.
   *
   * @param outfit_data ClientItem data for the outfit type
   * @param head Head color index
   * @param body Body color index
   * @param legs Legs color index
   * @param feet Feet color index
   * @return Composited texture, or nullptr if failed
   */
  Rendering::Texture *
  getCompositedCreatureTexture(const IO::ClientItem *outfit_data, uint8_t head,
                               uint8_t body, uint8_t legs, uint8_t feet);

  /**
   * Clear all cached textures.
   */
  void clearCache();

  /**
   * Get total number of cached entries.
   */
  size_t getCacheSize() const;

private:
  struct OutfitColorKey {
    uint32_t base_id = 0;
    uint32_t template_id = 0;
    uint32_t color_hash = 0; // (head<<24)|(body<<16)|(legs<<8)|feet (full 8-bit 0..132)
    bool operator==(const OutfitColorKey &) const = default;
  };
  struct OutfitColorKeyHash {
    size_t operator()(const OutfitColorKey &k) const noexcept {
      uint64_t h = 14695981039346656037ULL;
      auto mix = [&](uint32_t v) {
        h ^= v;
        h *= 1099511628211ULL;
      };
      mix(k.base_id);
      mix(k.template_id);
      mix(k.color_hash);
      return static_cast<size_t>(h);
    }
  };

  static OutfitColorKey makeOutfitCacheKey(uint32_t base_id,
                                           uint32_t template_id, uint8_t head,
                                           uint8_t body, uint8_t legs,
                                           uint8_t feet) noexcept;

  /**
   * Load and colorize a sprite.
   * @return Colorized DecodedSprite with dimensions, or std::nullopt on failure
   */
  std::optional<IO::DecodedSprite> colorizeSprite(uint32_t base_sprite_id,
                                                  uint32_t template_sprite_id,
                                                  uint8_t head, uint8_t body,
                                                  uint8_t legs, uint8_t feet);

  std::shared_ptr<IO::ISpriteSource> sprite_source_;
  Rendering::AtlasManager &atlas_manager_;
  Rendering::GpuDevice *device_ = nullptr;
  SDL_GPUCopyPass *active_copy_pass_ = nullptr;

  // Colorized outfit texture cache (bounded LRU)
  static constexpr size_t MAX_COLORIZED_TEXTURE_CACHE_SIZE = 2048u;
  std::unordered_map<OutfitColorKey, std::unique_ptr<Rendering::Texture>,
                     OutfitColorKeyHash>
      colorized_outfit_cache_;
  std::list<OutfitColorKey> colorized_tex_lru_;
  std::unordered_map<OutfitColorKey, std::list<OutfitColorKey>::iterator,
                     OutfitColorKeyHash>
      colorized_tex_lru_map_;

  // Colorized outfit region cache (bounded LRU matching LUT slot count)
  struct CachedOutfitRegion {
    const Rendering::AtlasRegion *region = nullptr;
    uint32_t lut_sprite_id = 0;
  };
  std::unordered_map<OutfitColorKey, CachedOutfitRegion, OutfitColorKeyHash>
      colorized_outfit_region_cache_;
  std::list<OutfitColorKey> colorized_region_lru_;
  std::unordered_map<OutfitColorKey, std::list<OutfitColorKey>::iterator,
                     OutfitColorKeyHash>
      colorized_region_lru_map_;
  std::vector<uint32_t> recycled_lut_ids_;
  Rendering::SpriteAtlasLUT *sprite_lut_ = nullptr;
  Rendering::SpriteAlphaMaskCache *alpha_mask_cache_ = nullptr;

  // Composited creature texture cache with LRU eviction
  static constexpr size_t MAX_COMPOSITED_CACHE_SIZE = 1024;
  std::unordered_map<uint64_t, std::unique_ptr<Rendering::Texture>>
      composited_creature_cache_;
  // LRU tracking: front = most recently used, back = least recently used
  std::list<uint64_t> composited_lru_order_;
  std::unordered_map<uint64_t, std::list<uint64_t>::iterator>
      composited_lru_map_;

  // Counter for unique atlas sprite IDs
  uint32_t next_colorized_id_ = 0;
};

} // namespace Services
} // namespace MapEditor
