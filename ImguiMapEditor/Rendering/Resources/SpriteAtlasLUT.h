#pragma once

#include "Rendering/Core/GpuHandles.h"
#include <SDL3/SDL_gpu.h>
#include <array>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace MapEditor::Rendering {

struct AtlasRegion;
class GpuDevice;
class GpuStagingRing;

/**
 * GPU Lookup Table for sprite ID -> UV/layer resolution.
 *
 * Backed by a single 64 MiB vertex-shader storage buffer
 * (SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ) with sparse dirty staging and
 * zero 64 MiB CPU mirror.
 */
class SpriteAtlasLUT {
public:
  struct Entry {
    float u_min = 0.0f;
    float v_min = 0.0f;
    float u_max = 0.0f;
    float v_max = 0.0f;
    float layer = 0.0f;
    float valid = 0.0f;
    std::array<float, 2> _pad{};
  };
  static_assert(sizeof(Entry) == 32,
                "Entry must be 32 bytes for GPU alignment");

  // 2,097,152 entries (64 MiB):
  //   [0 .. 1,000,000)       : Primary client sprites
  //   [1,000,000 .. 1,500,000): Secondary client sprites (mapped via offset)
  //   [1,500,000 .. 2,097,140): Colorized outfit atlas slots
  //   2,097,149              : Transparent sentinel (discarded in shader)
  //   2,097,150              : White pixel sentinel
  //   2,097,151              : Invalid placeholder sentinel
  static constexpr uint32_t MAX_SPRITES = 2097152u;
  static constexpr uint32_t COLORIZED_OUTFIT_LUT_BASE = 1500000u;
  static constexpr uint32_t COLORIZED_OUTFIT_LUT_LIMIT = 2097140u;
  static constexpr uint32_t TRANSPARENT_LUT_ID = MAX_SPRITES - 3u;
  static constexpr uint32_t WHITE_PIXEL_LUT_ID = MAX_SPRITES - 2u;
  static constexpr uint32_t INVALID_PLACEHOLDER_LUT_ID = MAX_SPRITES - 1u;

  SpriteAtlasLUT() = default;
  ~SpriteAtlasLUT();

  SpriteAtlasLUT(const SpriteAtlasLUT &) = delete;
  SpriteAtlasLUT &operator=(const SpriteAtlasLUT &) = delete;
  SpriteAtlasLUT(SpriteAtlasLUT &&other) noexcept;
  SpriteAtlasLUT &operator=(SpriteAtlasLUT &&other) noexcept;

  [[nodiscard]] bool initialize(GpuDevice &device);
  void shutdown() noexcept;

  void update(uint32_t sprite_id, const AtlasRegion &region,
              SDL_GPUCopyPass *copy_pass = nullptr);

  void stageUpdate(uint32_t sprite_id, const AtlasRegion &region);
  void discardStagedIds(std::span<const uint32_t> sprite_ids);
  void invalidateRange(uint32_t start_id, uint32_t end_id_exclusive,
                       std::span<const uint32_t> evicted_ids,
                       SDL_GPUCopyPass *copy_pass = nullptr);

  void flushDirty(GpuDevice &device, SDL_GPUCopyPass *copy_pass = nullptr,
                  GpuStagingRing *staging = nullptr);
  void flushDirty(SDL_GPUCopyPass *copy_pass = nullptr,
                  GpuStagingRing *staging = nullptr);

  [[nodiscard]] SDL_GPUBuffer *getBuffer() const noexcept {
    return buffer_.get();
  }
  [[nodiscard]] bool isValid() const noexcept { return buffer_.isValid(); }
  [[nodiscard]] bool isInitialized() const noexcept {
    return initialized_ && buffer_.isValid();
  }
  [[nodiscard]] size_t pendingDirtyCount() const noexcept {
    return staged_entries_.size();
  }

  void clear(SDL_GPUCopyPass *copy_pass = nullptr);

private:
  struct UploadRun {
    uint32_t start_id = 0;
    uint32_t count = 0;
    uint32_t src_byte_offset = 0;
  };

  [[nodiscard]] static Entry makeRegionEntry(const AtlasRegion &region) noexcept;
  void uploadSingleEntry(GpuDevice &device, uint32_t sprite_id,
                         const Entry &entry, SDL_GPUCopyPass *copy_pass);
  void uploadTransparentSentinel(GpuDevice &device, SDL_GPUCopyPass *copy_pass);

  GpuDevice *device_ = nullptr;
  GpuBuffer buffer_;
  bool initialized_ = false;
  std::vector<std::pair<uint32_t, Entry>> staged_entries_;
  std::vector<UploadRun> upload_runs_scratch_;
};

} // namespace MapEditor::Rendering
