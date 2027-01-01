#pragma once

#include "Core/UiTextureRegion.h"
#include "Domain/FluidColorMap.h"
#include "Domain/ItemType.h"
#include "Domain/Outfit.h"
#include "IO/ISpriteSource.h"
#include "IO/Loader/SourceFragments.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteFrameCache.h"
#include "Rendering/Sprites/UiSpriteAtlas.h"
#include <cstdint>
#include <list>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

namespace MapEditor::Rendering {
class GpuDevice;
}

namespace MapEditor::Services {

class UiSpriteAsyncCompositor;

struct OccupiedGridBounds {
  int min_col = 0;
  int max_col = 0;
  int min_row = 0;
  int max_row = 0;
  int origin_x = 0;
  int origin_y = 0;
  int width = 0;
  int height = 0;
  bool valid = false;
};

struct SpriteGridSpan {
  uint8_t spanX = 1;
  uint8_t spanY = 1;
  int16_t offsetX = 0;
  int16_t offsetY = 0;
};

// Centralized UI icon/frame factory matching RME Redux UiSpriteFactory.
// Composes straight-alpha RGBA frames (shared 64 MiB CPU LRU) and bounded GPU textures.
class UiSpriteFactory {
public:
  static constexpr size_t kBaseTextureCacheLimit = 2048u;
  static constexpr size_t kMaxTextureCacheLimit = 8192u;
  static constexpr size_t kMaxAnimatedUploadsPerFrame = 32u;
  static constexpr size_t kMaxTotalUploadsPerFrame = 96u;
  static constexpr size_t kMaxAtlasUploadsPerFrame = 256u;
  static constexpr int64_t kSyncComposeBudgetNs = 1'250'000; // 1.25 ms

  explicit UiSpriteFactory(std::shared_ptr<IO::ISpriteSource> sprite_source);
  ~UiSpriteFactory();

  UiSpriteFactory(const UiSpriteFactory &) = delete;
  UiSpriteFactory &operator=(const UiSpriteFactory &) = delete;
  UiSpriteFactory(UiSpriteFactory &&) = delete;
  UiSpriteFactory &operator=(UiSpriteFactory &&) = delete;

  void setGpuDevice(Rendering::GpuDevice *device);
  [[nodiscard]] Rendering::GpuDevice *getGpuDevice() const noexcept {
    return device_;
  }

  [[nodiscard]] static bool
  hasVisiblePixels(const IO::DecodedSprite &spr) noexcept;

  [[nodiscard]] static OccupiedGridBounds computeOccupiedGridBounds(
      const std::vector<int> &col_widths, const std::vector<int> &row_heights,
      const std::vector<bool> &cell_occupied);

  [[nodiscard]] static SpriteGridSpan
  queryItemSpriteGridSpan(IO::ISpriteSource *sprite_source,
                          const Domain::ItemType &item,
                          bool hangableAltPattern = false);

  [[nodiscard]] SpriteGridSpan
  queryItemSpriteGridSpan(const Domain::ItemType &item,
                          bool hangableAltPattern = false) const;

  [[nodiscard]] static uint64_t
  makeItemKey(uint32_t item_id, uint8_t pat_x, uint8_t pat_y, uint8_t pat_z,
              int frame) noexcept;

  [[nodiscard]] static uint64_t
  makeOutfitKey(uint32_t outfit_id, const Domain::Outfit &outfit, int dir,
                int body_frame, int mount_frame, bool body_walking,
                bool mount_walking, uint32_t mount_id) noexcept;

  [[nodiscard]] static SpriteFrame
  composeItemFrame(IO::ISpriteSource *sprite_source,
                   const Domain::ItemType *type,
                   std::optional<uint16_t> subtype = std::nullopt,
                   int frame = 0,
                   Domain::FluidMapping fluid_mapping = Domain::FluidMapping::Tfs);

  [[nodiscard]] static SpriteFrame
  composeOutfitFrame(IO::ISpriteSource *sprite_source,
                     const IO::DatItemFragment *outfit_data,
                     const Domain::Outfit &outfit, int dir = 2,
                     int body_frame = 0, bool body_walking = false,
                     const IO::DatItemFragment *mount_data = nullptr,
                     int mount_frame = 0, bool mount_walking = false);

  void setFluidMapping(Domain::FluidMapping mapping) noexcept {
    fluid_mapping_ = mapping;
  }
  [[nodiscard]] Domain::FluidMapping getFluidMapping() const noexcept {
    return fluid_mapping_;
  }

  [[nodiscard]] const SpriteFrame &
  getItemFrame(const Domain::ItemType *type,
               std::optional<uint16_t> subtype = std::nullopt, int frame = 0,
               std::optional<Domain::FluidMapping> fluid_mapping = std::nullopt);

  [[nodiscard]] Rendering::Texture *
  getItemTexture(const Domain::ItemType *type,
                 std::optional<uint16_t> subtype = std::nullopt, int frame = 0,
                 std::optional<Domain::FluidMapping> fluid_mapping = std::nullopt);

  [[nodiscard]] Rendering::Texture *
  getOutfitTexture(const IO::DatItemFragment *outfit_data,
                   const Domain::Outfit &outfit, int dir = 2,
                   int body_frame = 0, bool body_walking = false,
                   const IO::DatItemFragment *mount_data = nullptr,
                   int mount_frame = 0, bool mount_walking = false);

  [[nodiscard]] Core::UiTextureRegion
  getItemRegion(const Domain::ItemType *type,
                std::optional<uint16_t> subtype = std::nullopt, int frame = 0,
                std::optional<Domain::FluidMapping> fluid_mapping = std::nullopt);

  [[nodiscard]] Core::UiTextureRegion
  getOutfitRegion(const IO::DatItemFragment *outfit_data,
                  const Domain::Outfit &outfit, int dir = 2,
                  int body_frame = 0, bool body_walking = false,
                  const IO::DatItemFragment *mount_data = nullptr,
                  int mount_frame = 0, bool mount_walking = false);

  void ensureGeneration(uint64_t generation);
  void clearCache();

  [[nodiscard]] size_t frameCacheSize() const noexcept {
    return frame_cache_.size();
  }
  [[nodiscard]] size_t textureCacheSize() const noexcept {
    return texture_cache_.size();
  }
  [[nodiscard]] size_t atlasRegionCount() const noexcept {
    return atlas_.size();
  }
  [[nodiscard]] size_t atlasPageCount() const noexcept {
    return atlas_.pageCount();
  }
  [[nodiscard]] bool hasAsyncWorkers() const noexcept;

private:
  void retireCachedTextures() noexcept;
  void syncFrameEpoch();
  void syncUploadBudget() noexcept;
  [[nodiscard]] bool canUseAsyncWorkers() const noexcept;
  [[nodiscard]] UiSpriteAsyncCompositor &ensureAsyncCompositor();
  [[nodiscard]] Rendering::Texture *findCachedTexture(uint64_t key);
  Rendering::Texture *getOrUploadTexture(uint64_t key,
                                         const SpriteFrame &frame,
                                         bool is_animated_frame);
  [[nodiscard]] Core::UiTextureRegion
  uploadFrameToAtlasOrFallback(uint64_t key, const SpriteFrame &frame,
                               bool is_anim);
  [[nodiscard]] Core::UiTextureRegion
  lookupOrUploadCachedRegion(uint64_t key, uint64_t key0, bool is_anim,
                             uint64_t current_epoch, bool &out_hit);
  [[nodiscard]] Core::UiTextureRegion
  resolveAnimFallbackRegion(uint64_t key0, uint64_t current_epoch,
                            bool &out_key0_known);

  std::shared_ptr<IO::ISpriteSource> sprite_source_;
  Rendering::GpuDevice *device_ = nullptr;
  Domain::FluidMapping fluid_mapping_ = Domain::FluidMapping::Tfs;
  SpriteFrameCache frame_cache_;
  Rendering::UiSpriteAtlas atlas_;
  std::unique_ptr<UiSpriteAsyncCompositor> async_compositor_;

  struct TexEntry {
    std::unique_ptr<Rendering::Texture> texture;
    std::list<uint64_t>::iterator lru_it;
  };
  std::list<uint64_t> tex_lru_order_;
  std::unordered_map<uint64_t, TexEntry> texture_cache_;
  size_t active_tex_limit_ = kBaseTextureCacheLimit;
  uint64_t budget_frame_epoch_ = UINT64_MAX;
  size_t animated_uploads_in_frame_ = 0u;
  size_t total_uploads_in_frame_ = 0u;
  size_t atlas_uploads_in_frame_ = 0u;
  int64_t sync_compose_ns_in_frame_ = 0;
};

} // namespace MapEditor::Services
