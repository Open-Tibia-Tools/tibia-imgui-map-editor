#pragma once

#include "Core/UiTextureRegion.h"
#include "Rendering/Core/GpuTexture.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <list>
#include <unordered_map>
#include <vector>

namespace MapEditor::Rendering {

class GpuDevice;

/**
 * Persistent bucketed GPU atlas for UI sprite/outfit previews.
 * Pages are lazily allocated 2048x2048 RGBA8 textures and kept alive across
 * logical cache clears to avoid per-reset SDL_CreateGPUTexture/Release churn.
 */
class UiSpriteAtlas {
public:
  static constexpr uint32_t kPageDimension = 2048u;
  static constexpr uint32_t kMaxPages = 12u;
  static constexpr uint32_t kMaxSpriteDimension = 384u;
  static constexpr std::array<uint32_t, 9> kBucketSizes = {
      34u, 42u, 66u, 82u, 98u, 130u, 194u, 258u, 386u};
  static constexpr size_t kBucketCount = kBucketSizes.size();
  static constexpr size_t kTotalBuckets = kBucketCount * kBucketCount;

  UiSpriteAtlas() = default;
  ~UiSpriteAtlas();

  UiSpriteAtlas(const UiSpriteAtlas &) = delete;
  UiSpriteAtlas &operator=(const UiSpriteAtlas &) = delete;
  UiSpriteAtlas(UiSpriteAtlas &&) = delete;
  UiSpriteAtlas &operator=(UiSpriteAtlas &&) = delete;

  void setGpuDevice(GpuDevice *device);
  void shutdown() noexcept;
  void clearLogicalEntries(uint64_t current_epoch) noexcept;

  [[nodiscard]] Core::UiTextureRegion find(uint64_t key,
                                           uint64_t current_epoch);
  [[nodiscard]] Core::UiTextureRegion insert(uint64_t key, uint16_t width,
                                             uint16_t height,
                                             const uint8_t *rgba,
                                             uint64_t current_epoch);

  [[nodiscard]] size_t size() const noexcept { return entries_.size(); }
  [[nodiscard]] size_t pageCount() const noexcept { return pages_.size(); }

private:
  struct Page {
    GpuTexture texture;
    uint32_t next_shelf_y = 0u;
  };

  struct FreeSlot {
    uint32_t page_index = 0u;
    uint32_t cell_x = 0u;
    uint32_t cell_y = 0u;
    uint64_t retired_epoch = 0u;
  };

  struct OpenShelf {
    uint32_t page_index = 0u;
    uint32_t y = 0u;
    uint32_t next_x = 0u;
  };

  struct SlotCoord {
    uint32_t page_index = 0u;
    uint32_t cell_x = 0u;
    uint32_t cell_y = 0u;
  };

  struct Entry {
    Core::UiTextureRegion region;
    uint32_t page_index = 0u;
    uint32_t cell_x = 0u;
    uint32_t cell_y = 0u;
    size_t bucket_id = 0u;
    uint64_t last_used_epoch = 0u;
    std::list<uint64_t>::iterator lru_it;
  };

  [[nodiscard]] static bool computeBucket(uint16_t width, uint16_t height,
                                          size_t &out_bucket_id,
                                          uint32_t &out_bucket_w,
                                          uint32_t &out_bucket_h) noexcept;
  [[nodiscard]] bool allocateSlot(size_t bucket_id, uint32_t bucket_w,
                                  uint32_t bucket_h, uint64_t current_epoch,
                                  SlotCoord &out_slot);
  [[nodiscard]] bool createPage();
  void stagePaddedSprite(uint16_t width, uint16_t height, const uint8_t *rgba);

  GpuDevice *device_ = nullptr;
  std::vector<Page> pages_;
  std::array<std::deque<FreeSlot>, kTotalBuckets> free_slots_{};
  std::array<std::vector<OpenShelf>, kTotalBuckets> open_shelves_{};
  std::list<uint64_t> lru_order_;
  std::unordered_map<uint64_t, Entry> entries_;
  std::vector<uint8_t> pad_scratch_;
};

} // namespace MapEditor::Rendering
