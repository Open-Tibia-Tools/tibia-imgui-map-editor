#pragma once
#include <cstdint>
#include <glad/glad.h>
#include <utility>
#include <vector>

namespace MapEditor {
namespace Rendering {

struct AtlasRegion;

/**
 * GPU Lookup Table for sprite ID -> UV/layer resolution.
 *
 * Uses persistently-mapped coherent SSBO (GL 4.4+) for zero-GL-call updates,
 * with automatic fallback to batched glBufferSubData (GL 4.3 SSBO / GL 3.3 TBO).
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
    float _pad[2] = {0, 0};
  };
  static_assert(sizeof(Entry) == 32,
                "Entry must be 32 bytes for GPU alignment");

  // 2,097,152 entries (64 MB):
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

  SpriteAtlasLUT();
  ~SpriteAtlasLUT();

  SpriteAtlasLUT(const SpriteAtlasLUT &) = delete;
  SpriteAtlasLUT &operator=(const SpriteAtlasLUT &) = delete;
  SpriteAtlasLUT(SpriteAtlasLUT &&other) noexcept;
  SpriteAtlasLUT &operator=(SpriteAtlasLUT &&other) noexcept;

  bool initialize();
  void setForceTBO(bool enabled) { force_tbo_ = enabled; }

  /**
   * Update a single sprite entry immediately (zero GL calls when persistently
   * mapped; uploads immediately on fallback path).
   */
  void update(uint32_t sprite_id, const AtlasRegion &region);

  /**
   * Stage an update without issuing an immediate GL call on fallback paths.
   * Call flushDirty() once at the end of a PBO upload batch.
   * When persistently mapped, writes directly into GPU-coherent memory.
   */
  void stageUpdate(uint32_t sprite_id, const AtlasRegion &region);

  /**
   * Flush all staged dirty entries to the GPU (no-op when persistently mapped).
   */
  void flushDirty();

  void updateBatch(
      const std::vector<std::pair<uint32_t, const AtlasRegion *>> &entries);

  void markPlaceholder(uint32_t sprite_id);

  void bind(uint32_t binding_point = 0) const;

  GLuint getBufferId() const { return buffer_id_; }
  GLuint getTextureId() const { return texture_id_; }
  bool usesSSBO() const { return use_ssbo_; }
  bool isPersistentlyMapped() const { return mapped_entries_ != nullptr; }
  bool isValid() const { return buffer_id_ != 0; }
  bool isInitialized() const { return initialized_; }

  void clear();

private:
  void uploadEntry(uint32_t sprite_id);
  void uploadRange(uint32_t start_id, uint32_t count);
  void releaseResources();

  GLuint buffer_id_ = 0;
  GLuint texture_id_ = 0;
  std::vector<Entry> cpu_data_;
  Entry *mapped_entries_ = nullptr;
  bool use_ssbo_ = false;
  bool force_tbo_ = false;
  bool initialized_ = false;

  uint32_t dirty_start_ = UINT32_MAX;
  uint32_t dirty_end_ = 0;
};

} // namespace Rendering
} // namespace MapEditor
