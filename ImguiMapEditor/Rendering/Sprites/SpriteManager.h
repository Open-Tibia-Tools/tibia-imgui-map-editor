#pragma once
#include "CreatureSpriteService.h"
#include "Domain/ItemType.h"
#include "IO/ISpriteSource.h"
#include "IO/Readers/DatReaderBase.h"
#include "IO/SprReader.h"
#include "ItemCompositor.h"
#include "UiSpriteFactory.h"
// INTENTIONAL LAYER EXCEPTION: SpriteManager is the architectural bridge
// between async I/O and GPU resource management. It owns Rendering-layer
// types (AtlasManager, SpriteAtlasLUT, Texture) but does NOT issue GL calls
// itself — all GPU uploads are delegated to SpriteAsyncLoader::process()
// which runs on the main thread via the frame-tick contract.
#include "Rendering/Core/Texture.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include "Rendering/Resources/AtlasManager.h"
#include "Rendering/Resources/SpriteAtlasLUT.h"
#include "SpriteAlphaMaskCache.h"
#include "SpriteAsyncLoader.h"
#include "SpriteVisualSignatureCache.h"
#include <functional>
#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace MapEditor {
namespace Services {

/**
 * Manages sprite textures with async loading and atlas-based caching.
 *
 * ASYNC LOADING MODE (new performance optimization):
 * - Sprites are loaded on background threads
 * - Decoded data is uploaded via PBO (non-blocking GPU transfer)
 * - Call processAsyncLoads() each frame to complete pending uploads
 * - getSpriteRegion() returns nullptr for sprites still loading (use
 * placeholder)
 *
 * BATCHED RENDERING MODE:
 * - Sprites are packed into texture atlases (4096x4096)
 * - Use getSpriteRegion() + AtlasManager for batched rendering
 * - One draw call per atlas instead of per sprite
 *
 * LEGACY MODE (backwards compatible):
 * - getSprite() returns individual textures
 * - Use for single sprite rendering (e.g., UI previews)
 */
class SpriteManager {
public:
  /**
   * Create sprite manager with unified sprite source (.spr or Protobuf sheets).
   * @param sprite_source Shared pointer to sprite source
   * @param use_transparency Enable 4-byte RGBA decode for transparency-enabled SPRs
   */
  explicit SpriteManager(std::shared_ptr<IO::ISpriteSource> sprite_source,
                         bool use_transparency = false);

  /**
   * Create sprite manager with sprite reader (backward-compatible wrapper).
   * @param spr_reader Shared pointer to sprite reader
   * @param use_transparency Enable 4-byte RGBA decode for transparency-enabled SPRs
   */
  explicit SpriteManager(std::shared_ptr<IO::SprReader> spr_reader,
                         bool use_transparency = false);
  ~SpriteManager();

  // Non-copyable
  SpriteManager(const SpriteManager &) = delete;
  SpriteManager &operator=(const SpriteManager &) = delete;

  // ========== ASYNC LOADING API (NEW) ==========

  /**
   * Initialize async loading subsystem.
   * Call once after construction.
   * @param worker_threads Number of background load threads (default: 4)
   * @return true if successful
   */
  bool initializeAsync(size_t worker_threads = Config::Performance::SPRITE_LOADER_THREADS);

  /**
   * Process completed async loads.
   * Call once per frame from main thread.
   * Uploads completed sprites to GPU via PBO.
   * @return Number of sprites uploaded this frame
   */
  size_t processAsyncLoads();

  /**
   * Synchronize the SpriteAtlasLUT with all sprites currently in the
   * AtlasManager. Call this after initializeAsync() to ensure pre-loaded
   * sprites are added to the LUT.
   */
  void syncLUTWithAtlas();

  /**
   * Request async load of multiple sprites.
   * Non-blocking - queues sprites for background loading.
   */
  void requestSpritesAsync(const std::vector<uint32_t> &sprite_ids);

  bool isLoading(uint32_t sprite_id) const;
  bool isFailed(uint32_t sprite_id) const;
  /**
   * Main-thread only: reads alpha_mask_cache_ without locking.
   */
  std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t sprite_id) const;

  size_t getPendingLoadCount() const;

  /**
   * Set callback fired when sprites finish loading (for cache invalidation).
   */
  using SpritesLoadedCallback = std::function<void()>;
  void setSpritesLoadedCallback(SpritesLoadedCallback cb) {
    on_sprites_loaded_ = std::move(cb);
  }

  /**
   * Get the underlying SprReader if backed by SprReader (for legacy callers).
   */
  std::shared_ptr<IO::SprReader> getSprReader() const {
    return std::dynamic_pointer_cast<IO::SprReader>(sprite_source_);
  }

  /**
   * Get the underlying ISpriteSource.
   */
  std::shared_ptr<IO::ISpriteSource> getSpriteSource() const {
    return sprite_source_;
  }

  // ========== BATCHED RENDERING API ==========

  /**
   * Get atlas region for a sprite (for batched rendering).
   * If sprite is not loaded:
   * - In async mode: queues load, returns nullptr (use placeholder)
   * - In sync mode: loads immediately (may stall)
   * @param sprite_id Sprite ID
   * @return Pointer to AtlasRegion, or nullptr if not yet loaded
   */
  const Rendering::AtlasRegion *getSpriteRegion(uint32_t sprite_id);

  /**
   * Thread-safe, pure read-only lookup of an already-loaded sprite region
   * (never queues async loads or performs GL uploads).
   */
  const Rendering::AtlasRegion *getLoadedRegion(uint32_t sprite_id) const {
    return (sprite_id == 0) ? nullptr : atlas_manager_.getRegion(sprite_id);
  }

  bool isAsyncEnabled() const {
    return async_loader_ && async_loader_->isInitialized();
  }

  /**
   * Preload a sprite to the atlas immediately.
   * Wraps internal loading logic to allow external services to force load a sprite.
   * Useful for optimization passes (e.g., ClientDataService pre-caching).
   * @param sprite_id Sprite ID
   * @return Pointer to AtlasRegion, or nullptr if loading failed
   */
  const Rendering::AtlasRegion *preloadSprite(uint32_t sprite_id);

  /**
   * Get the atlas manager for binding textures during batch rendering.
   */
  Rendering::AtlasManager &getAtlasManager() { return atlas_manager_; }
  const Rendering::AtlasManager &getAtlasManager() const {
    return atlas_manager_;
  }

  /**
   * Get the UiSpriteFactory for unified UI item & outfit frame/texture caching.
   */
  UiSpriteFactory &getUiSpriteFactory() { return *ui_sprite_factory_; }
  const UiSpriteFactory &getUiSpriteFactory() const {
    return *ui_sprite_factory_;
  }
  void setActiveFluidMapping(Domain::FluidMapping mapping) noexcept {
    if (ui_sprite_factory_) {
      ui_sprite_factory_->setFluidMapping(mapping);
    }
  }
  [[nodiscard]] Domain::FluidMapping getActiveFluidMapping() const noexcept {
    return ui_sprite_factory_ ? ui_sprite_factory_->getFluidMapping()
                              : Domain::FluidMapping::Tfs;
  }

  /**
   * Generation counter incremented whenever caches are cleared.
   */
  uint64_t getGeneration() const noexcept { return generation_; }
  [[nodiscard]] uint64_t getCacheGeneration() const noexcept { return cache_generation_; }

  /**
   * Get the ItemCompositor for compositing multi-tile items.
   */
  ItemCompositor &getItemCompositor() { return *item_compositor_; }

  /**
   * Get the CreatureSpriteService for colorized outfits and creature
   * compositing.
   */
  CreatureSpriteService &getCreatureSpriteService() {
    return *creature_sprite_service_;
  }

  /**
   * Get the OverlaySpriteCache for ImGui overlay rendering (previews,
   * tooltips).
   */
  Rendering::OverlaySpriteCache &getOverlaySpriteCache() {
    return *overlay_sprite_cache_;
  }

  /**
   * Get the SpriteAtlasLUT for GPU-side ID→UV resolution.
   */
  Rendering::SpriteAtlasLUT &getSpriteLUT() { return sprite_lut_; }

  /**
   * Get the CPU-side 1-bit sprite alpha mask cache for pixel-perfect picking.
   */
  Rendering::SpriteAlphaMaskCache &getAlphaMaskCache() noexcept {
    return alpha_mask_cache_;
  }
  const Rendering::SpriteAlphaMaskCache &getAlphaMaskCache() const noexcept {
    return alpha_mask_cache_;
  }

  /**
   * Ensure a sprite's CPU alpha mask is decoded and cached (click-time
   * fallback or headless tests — never call during hover).
   */
  bool ensureAlphaMaskLoaded(uint32_t sprite_id);

  /**
   * Lazily decode and cache the CPU material signature for a sprite ID.
   * Copies the signature by value into out so callers never hold pointers
   * into the cache across rehashes. Returns false if sprite_id is 0, fails
   * to decode, or is fully transparent.
   */
  bool getOrComputeVisualSignature(uint32_t sprite_id,
                                   Rendering::SpriteVisualSignature &out);

  // ========== UTILITY API ==========

  /**
   * Get total sprites loaded into atlases
   */
  size_t getAtlasSpriteCount() const {
    return atlas_manager_.getTotalSpriteCount();
  }

  /**
   * Clear texture cache (frees GPU memory)
   */
  void clearCache();

  /**
   * Set secondary sprite source provider for dual-client support.
   * Secondary sprites use IDs: original_id + SECONDARY_SPRITE_OFFSET.
   */
  using SpriteSourceProvider = std::function<IO::ISpriteSource *()>;
  void setSecondarySpriteSourceProvider(SpriteSourceProvider provider) {
    secondary_sprite_source_provider_ = std::move(provider);
  }

  /**
   * Set secondary sprite reader provider for dual-client support (legacy wrapper).
   * Secondary sprites use IDs: original_id + SECONDARY_SPRITE_OFFSET (1
   * billion).
   * @param provider Callback that returns current secondary SprReader (may be
   * nullptr)
   */
  using SprReaderProvider = std::function<IO::SprReader *()>;
  void setSecondarySpriteReaderProvider(SprReaderProvider provider) {
    if (!provider) {
      secondary_sprite_source_provider_ = nullptr;
      return;
    }
    secondary_sprite_source_provider_ =
        [p = std::move(provider)]() -> IO::ISpriteSource * { return p(); };
  }

  /**
   * Check if secondary sprite source is available.
   */
  bool hasSecondarySpriteSource() const {
    return secondary_sprite_source_provider_ &&
           secondary_sprite_source_provider_() != nullptr;
  }

  /**
   * Check if secondary sprite reader is available.
   */
  bool hasSecondarySpriteReader() const { return hasSecondarySpriteSource(); }

  /**
   * Check if sprite exists
   */
  bool hasSprite(uint32_t sprite_id) const;

  /**
   * Get the AtlasRegion for the "invalid item" placeholder sprite.
   * This is a red 32x32 square used for items with no valid ItemType.
   * Renders inline with normal sprites for proper Z-order.
   * Created lazily on first access.
   */
  const Rendering::AtlasRegion *getInvalidItemPlaceholder();

  /**
   * Cache AtlasRegion pointers directly on simple 1x1x1x1 ItemType rows to
   * avoid hash lookups during rendering.
   */
  size_t optimizeItemSprites(std::vector<Domain::ItemType> &items,
                             bool preload_sprites = true);

private:
  const Rendering::AtlasRegion *loadSpriteToAtlas(uint32_t sprite_id);
  std::optional<IO::DecodedSprite> loadSpriteData(uint32_t sprite_id);

  std::shared_ptr<IO::ISpriteSource> sprite_source_;
  SpriteSourceProvider
      secondary_sprite_source_provider_; // Safe provider for dual-client support

  // Atlas manager for batched rendering
  Rendering::AtlasManager atlas_manager_;

  // Unified UI sprite factory & compatibility ItemCompositor facade
  std::unique_ptr<UiSpriteFactory> ui_sprite_factory_;
  std::unique_ptr<ItemCompositor> item_compositor_;
  uint64_t generation_ = 1;
  uint64_t cache_generation_ = 1;

  // Creature sprite service for outfit coloring and creature compositing
  std::unique_ptr<CreatureSpriteService> creature_sprite_service_;

  // Overlay sprite cache for ImGui rendering (previews, tooltips)
  std::unique_ptr<Rendering::OverlaySpriteCache> overlay_sprite_cache_;

  // Async loading subsystem (delegated)
  std::unique_ptr<SpriteAsyncLoader> async_loader_;

  // GPU lookup table for ID→UV resolution in shader
  Rendering::SpriteAtlasLUT sprite_lut_;

  // CPU 1-bit alpha mask cache populated alongside sprite decodes
  Rendering::SpriteAlphaMaskCache alpha_mask_cache_;

  // Lazy CPU visual material signature cache (only populated when enabled)
  Rendering::SpriteVisualSignatureCache visual_signature_cache_;

  // Callback for cache invalidation when sprites load
  SpritesLoadedCallback on_sprites_loaded_;
  bool use_transparency_ = false;
};

} // namespace Services
} // namespace MapEditor
