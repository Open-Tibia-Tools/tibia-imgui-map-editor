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
// types (AtlasManager, SpriteAtlasLUT, Texture) and delegates GPU uploads
// via GpuDevice* and SpriteAsyncLoader::process() on the main thread.
#include "Rendering/Core/Texture.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include "Rendering/Resources/AtlasManager.h"
#include "Rendering/Resources/SpriteAtlasLUT.h"
#include "SpriteAlphaMaskCache.h"
#include "SpriteAsyncLoader.h"
#include "SpriteVisualSignatureCache.h"
#include <SDL3/SDL_gpu.h>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace MapEditor::Rendering {
class GpuDevice;
}

namespace MapEditor::Services {

/**
 * Manages sprite textures with async loading and atlas-based caching.
 */
class SpriteManager {
public:
  explicit SpriteManager(std::shared_ptr<IO::ISpriteSource> sprite_source,
                         bool use_transparency = false);

  explicit SpriteManager(std::shared_ptr<IO::SprReader> spr_reader,
                         bool use_transparency = false);
  ~SpriteManager();

  SpriteManager(const SpriteManager &) = delete;
  SpriteManager &operator=(const SpriteManager &) = delete;

  // ========== GPU LIFECYCLE ==========

  void setGpuDevice(Rendering::GpuDevice *device);
  void shutdownGpu() noexcept;
  [[nodiscard]] Rendering::GpuDevice *getGpuDevice() const noexcept {
    return gpu_device_;
  }

  // ========== ASYNC LOADING API ==========

  bool initializeAsync(
      size_t worker_threads = Config::Performance::SPRITE_LOADER_THREADS);

  size_t processAsyncLoads(SDL_GPUCopyPass *copy_pass = nullptr);

  void syncLUTWithAtlas(SDL_GPUCopyPass *copy_pass = nullptr);

  void requestSpritesAsync(const std::vector<uint32_t> &sprite_ids);

  [[nodiscard]] bool isLoading(uint32_t sprite_id) const;
  [[nodiscard]] bool isFailed(uint32_t sprite_id) const;
  [[nodiscard]] std::pair<uint16_t, uint16_t>
  getSpriteDimensions(uint32_t sprite_id) const;
  [[nodiscard]] size_t getPendingLoadCount() const;

  using SpritesLoadedCallback = std::function<void()>;
  void setSpritesLoadedCallback(SpritesLoadedCallback cb) {
    on_sprites_loaded_ = std::move(cb);
  }

  [[nodiscard]] std::shared_ptr<IO::SprReader> getSprReader() const {
    return std::dynamic_pointer_cast<IO::SprReader>(sprite_source_);
  }

  [[nodiscard]] std::shared_ptr<IO::ISpriteSource> getSpriteSource() const {
    return sprite_source_;
  }

  class ScopedCopyPass {
  public:
    ScopedCopyPass(SpriteManager &mgr, SDL_GPUCopyPass *copy_pass) noexcept
        : mgr_(mgr), prev_(mgr.active_copy_pass_) {
      mgr_.setActiveCopyPass(copy_pass);
    }
    ~ScopedCopyPass() { mgr_.setActiveCopyPass(prev_); }
    ScopedCopyPass(const ScopedCopyPass &) = delete;
    ScopedCopyPass &operator=(const ScopedCopyPass &) = delete;

  private:
    SpriteManager &mgr_;
    SDL_GPUCopyPass *prev_ = nullptr;
  };

  // ========== BATCHED RENDERING API ==========

  const Rendering::AtlasRegion *
  getSpriteRegion(uint32_t sprite_id, SDL_GPUCopyPass *copy_pass = nullptr);

  [[nodiscard]] const Rendering::AtlasRegion *
  getLoadedRegion(uint32_t sprite_id) const {
    return (sprite_id == 0) ? nullptr : atlas_manager_.getRegion(sprite_id);
  }

  [[nodiscard]] bool isAsyncEnabled() const {
    return async_loader_ && async_loader_->isInitialized();
  }

  const Rendering::AtlasRegion *
  preloadSprite(uint32_t sprite_id, SDL_GPUCopyPass *copy_pass = nullptr);

  Rendering::AtlasManager &getAtlasManager() { return atlas_manager_; }
  const Rendering::AtlasManager &getAtlasManager() const {
    return atlas_manager_;
  }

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

  [[nodiscard]] uint64_t getGeneration() const noexcept { return generation_; }
  [[nodiscard]] uint64_t getCacheGeneration() const noexcept {
    return cache_generation_;
  }

  ItemCompositor &getItemCompositor() { return *item_compositor_; }

  CreatureSpriteService &getCreatureSpriteService() {
    return *creature_sprite_service_;
  }

  Rendering::OverlaySpriteCache &getOverlaySpriteCache() {
    return *overlay_sprite_cache_;
  }

  Rendering::SpriteAtlasLUT &getSpriteLUT() { return sprite_lut_; }
  const Rendering::SpriteAtlasLUT &getSpriteLUT() const {
    return sprite_lut_;
  }

  Rendering::SpriteAlphaMaskCache &getAlphaMaskCache() noexcept {
    return alpha_mask_cache_;
  }
  const Rendering::SpriteAlphaMaskCache &getAlphaMaskCache() const noexcept {
    return alpha_mask_cache_;
  }

  bool ensureAlphaMaskLoaded(uint32_t sprite_id);

  bool getOrComputeVisualSignature(uint32_t sprite_id,
                                   Rendering::SpriteVisualSignature &out);

  // ========== UTILITY API ==========

  [[nodiscard]] size_t getAtlasSpriteCount() const {
    return atlas_manager_.getTotalSpriteCount();
  }

  void clearCache();

  using SpriteSourceProvider = std::function<IO::ISpriteSource *()>;
  void setSecondarySpriteSourceProvider(SpriteSourceProvider provider) {
    secondary_sprite_source_provider_ = std::move(provider);
  }

  using SprReaderProvider = std::function<IO::SprReader *()>;
  void setSecondarySpriteReaderProvider(SprReaderProvider provider) {
    if (!provider) {
      secondary_sprite_source_provider_ = nullptr;
      return;
    }
    secondary_sprite_source_provider_ =
        [p = std::move(provider)]() -> IO::ISpriteSource * { return p(); };
  }

  [[nodiscard]] bool hasSecondarySpriteSource() const {
    return secondary_sprite_source_provider_ &&
           secondary_sprite_source_provider_() != nullptr;
  }

  [[nodiscard]] bool hasSecondarySpriteReader() const {
    return hasSecondarySpriteSource();
  }

  [[nodiscard]] bool hasSprite(uint32_t sprite_id) const;

  const Rendering::AtlasRegion *
  getInvalidItemPlaceholder(SDL_GPUCopyPass *copy_pass = nullptr);

  size_t optimizeItemSprites(std::vector<Domain::ItemType> &items,
                             bool preload_sprites = true);

private:
  void setActiveCopyPass(SDL_GPUCopyPass *copy_pass) noexcept;
  void ensureGpuResourcesInitialized();
  void uploadSentinelLutEntries(SDL_GPUCopyPass *copy_pass);
  const Rendering::AtlasRegion *
  loadSpriteToAtlas(uint32_t sprite_id, SDL_GPUCopyPass *copy_pass = nullptr);
  std::optional<IO::DecodedSprite> loadSpriteData(uint32_t sprite_id);

  std::shared_ptr<IO::ISpriteSource> sprite_source_;
  SpriteSourceProvider secondary_sprite_source_provider_;

  Rendering::GpuDevice *gpu_device_ = nullptr;
  SDL_GPUCopyPass *active_copy_pass_ = nullptr;
  Rendering::AtlasManager atlas_manager_;

  std::unique_ptr<UiSpriteFactory> ui_sprite_factory_;
  std::unique_ptr<ItemCompositor> item_compositor_;
  uint64_t generation_ = 1;
  uint64_t cache_generation_ = 1;

  std::unique_ptr<CreatureSpriteService> creature_sprite_service_;
  std::unique_ptr<Rendering::OverlaySpriteCache> overlay_sprite_cache_;
  std::unique_ptr<SpriteAsyncLoader> async_loader_;

  Rendering::SpriteAtlasLUT sprite_lut_;
  Rendering::SpriteAlphaMaskCache alpha_mask_cache_;
  Rendering::SpriteVisualSignatureCache visual_signature_cache_;

  SpritesLoadedCallback on_sprites_loaded_;
  bool use_transparency_ = false;
};

} // namespace MapEditor::Services
