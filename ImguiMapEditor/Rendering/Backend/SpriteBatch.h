#pragma once

#include "Core/Config.h"
#include "Rendering/Backend/TileInstance.h"
#include "Rendering/Core/GpuHandles.h"
#include "Rendering/Resources/AtlasManager.h"
#include <SDL3/SDL_gpu.h>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <glm/glm.hpp>
#include <vector>

namespace MapEditor::Rendering {

class GpuDevice;
class GpuPipelineCache;
class GpuStagingRing;
class SpriteAtlasLUT;

/**
 * Per-sprite instance data for instanced rendering.
 *
 * Layout matches vertex attributes in sprite_batch.vert.hlsl:
 *   location 2: aRect (x, y, w, h)
 *   location 3: aUV (u_min, v_min, u_max, v_max)
 *   location 4: aTint (r, g, b, a)
 *   location 5: aLayer (atlas_layer)
 *   location 6: aFlags (uint32, matches TileInstance flags)
 *   location 7: aHouseId (uint32, matches TileInstance house_id)
 */
struct SpriteInstance {
  float x, y;
  float w, h;
  float u_min, v_min;
  float u_max, v_max;
  float r, g, b, a;
  float atlas_layer;
  uint32_t flags = 0;
  uint32_t house_id = 0;
  uint32_t _pad3 = 0;
};

static_assert(sizeof(SpriteInstance) == 64,
              "SpriteInstance must be 64 bytes for GPU alignment");

struct RenderOverlayUniforms {
  bool show_technical_items = true;
  bool show_invalid_tiles = true;
  bool show_invalid_zones = true;
  bool show_houses = false;
  bool ext_house_shader = true;
  bool show_blocking = false;
  bool ext_pathing_shader = true;
  bool show_towns = false;
  uint32_t current_house_id = 0;

  [[nodiscard]] static constexpr RenderOverlayUniforms clean() noexcept {
    return RenderOverlayUniforms{
        .show_technical_items = false,
        .show_invalid_tiles = false,
        .show_invalid_zones = false,
        .show_houses = false,
        .ext_house_shader = false,
        .show_blocking = false,
        .ext_pathing_shader = false,
        .show_towns = false,
        .current_house_id = 0,
    };
  }
};

enum class BatchMode {
  Sprites,
  Tiles,
};

enum class AlphaBlendMode {
  PreserveDest,
  Accumulate,
  Opaque,
};

/**
 * Two-phase SDL_GPU batched sprite and tile renderer.
 *
 * Starts with 1 MiB CPU staging vector + 4 MiB dynamic GPU instance buffer,
 * growing dynamically if a frame exceeds capacity.
 */
class SpriteBatch {
public:
  static constexpr size_t INITIAL_CPU_CAPACITY =
      (1u * 1024u * 1024u) / sizeof(SpriteInstance); // 1 MiB (16,384 sprites)
  static constexpr uint32_t INITIAL_INSTANCE_BUFFER_BYTES =
      4u * 1024u * 1024u; // 4 MiB (65,536 sprites)
  static constexpr size_t MAX_ATLASES = Config::Performance::MAX_ATLASES;

  explicit SpriteBatch(std::filesystem::path shader_directory = {});
  ~SpriteBatch();

  [[nodiscard]] const std::filesystem::path &
  getShaderDirectory() const noexcept {
    return shader_directory_;
  }

  SpriteBatch(const SpriteBatch &) = delete;
  SpriteBatch &operator=(const SpriteBatch &) = delete;
  SpriteBatch(SpriteBatch &&other) noexcept;
  SpriteBatch &operator=(SpriteBatch &&other) noexcept;

  [[nodiscard]] bool initialize(GpuDevice &device, GpuPipelineCache &pipelines,
                                GpuStagingRing &staging);
  void shutdown() noexcept;
  [[nodiscard]] bool isInitialized() const noexcept {
    return device_ != nullptr && pipelines_ != nullptr && staging_ != nullptr &&
           quad_vb_.isValid() && quad_ib_.isValid() &&
           instance_buffer_.isValid();
  }

  void setCommandBuffer(SDL_GPUCommandBuffer *cmd) noexcept {
    active_cmd_ = cmd;
  }

  void begin(const glm::mat4 &projection,
             AlphaBlendMode alpha_mode = AlphaBlendMode::PreserveDest);

  void resetFrameSegments() noexcept;
  void beginSegment(const glm::mat4 &projection,
                    AlphaBlendMode alpha_mode = AlphaBlendMode::PreserveDest);
  [[nodiscard]] uint32_t endSegment();
  void prepareAllSegments(SDL_GPUCopyPass *copy_pass);
  void recordSegment(uint32_t seg_id, SDL_GPUCommandBuffer *cmd,
                     SDL_GPURenderPass *render_pass, const AtlasManager &atlas,
                     SDL_GPUTextureFormat target_format);
  [[nodiscard]] size_t getSegmentCount() const noexcept {
    return segments_.size();
  }

  void beginTiles(const glm::mat4 &projection,
                  const glm::vec2 &floor_offset = {0.0f, 0.0f},
                  AlphaBlendMode alpha_mode = AlphaBlendMode::PreserveDest);

  void draw(float x, float y, float w, float h, const AtlasRegion &region);

  void draw(float x, float y, float w, float h, const AtlasRegion &region,
            float r, float g, float b, float a, uint32_t flags = 0,
            uint32_t house_id = 0);

  void prepare(SDL_GPUCopyPass *copy_pass);

  void record(SDL_GPURenderPass *render_pass, const AtlasManager &atlas,
              SDL_GPUTextureFormat target_format);
  void record(SDL_GPUCommandBuffer *cmd, SDL_GPURenderPass *render_pass,
              const AtlasManager &atlas, SDL_GPUTextureFormat target_format);

  void recordTileSetup(SDL_GPURenderPass *render_pass,
                       const AtlasManager &atlas, const SpriteAtlasLUT &lut,
                       SDL_GPUTextureFormat target_format);
  void recordTileSetup(SDL_GPUCommandBuffer *cmd,
                       SDL_GPURenderPass *render_pass,
                       const AtlasManager &atlas, const SpriteAtlasLUT &lut,
                       SDL_GPUTextureFormat target_format);

  class ScopedOverlayUniforms {
  public:
    ScopedOverlayUniforms(
        SpriteBatch &batch,
        const RenderOverlayUniforms &override_uniforms) noexcept
        : batch_(batch), saved_(batch.getOverlayUniforms()) {
      batch_.setOverlayUniforms(override_uniforms);
    }
    ~ScopedOverlayUniforms() { batch_.setOverlayUniforms(saved_); }
    ScopedOverlayUniforms(const ScopedOverlayUniforms &) = delete;
    ScopedOverlayUniforms &operator=(const ScopedOverlayUniforms &) = delete;

  private:
    SpriteBatch &batch_;
    RenderOverlayUniforms saved_;
  };

  void setOverlayUniforms(const RenderOverlayUniforms &uniforms) noexcept {
    overlay_uniforms_ = uniforms;
  }
  [[nodiscard]] const RenderOverlayUniforms &
  getOverlayUniforms() const noexcept {
    return overlay_uniforms_;
  }

  void setGlobalTint(float r, float g, float b, float a);
  void setPlaceholderColor(float r, float g, float b, float a) noexcept {
    placeholder_color_ = glm::vec4(r, g, b, a);
  }

  void ensureCapacity(size_t capacity);

  void resetFrameStats() noexcept {
    frame_draw_call_count_ = 0;
    frame_sprite_count_ = 0;
  }

  void recordDrawStats(uint32_t draw_calls, uint32_t instances) noexcept {
    draw_call_count_ += static_cast<int>(draw_calls);
    frame_draw_call_count_ += static_cast<int>(draw_calls);
    sprite_count_ += static_cast<int>(instances);
    frame_sprite_count_ += static_cast<int>(instances);
  }

  [[nodiscard]] int getFrameDrawCallCount() const noexcept {
    return frame_draw_call_count_;
  }
  [[nodiscard]] int getFrameSpriteCount() const noexcept {
    return frame_sprite_count_;
  }
  [[nodiscard]] int getDrawCallCount() const noexcept {
    return draw_call_count_;
  }
  [[nodiscard]] int getSpriteCount() const noexcept { return sprite_count_; }
  [[nodiscard]] size_t getPendingSpriteCount() const noexcept {
    return pending_sprites_.size();
  }
  [[nodiscard]] uint32_t getPreparedInstanceCount() const noexcept {
    return prepared_instance_count_;
  }
  [[nodiscard]] uint32_t getInstanceBufferBytes() const noexcept {
    return instance_buffer_bytes_;
  }

private:
  struct SpriteSegment {
    glm::mat4 projection{1.0f};
    glm::vec4 global_tint{1.0f, 1.0f, 1.0f, 1.0f};
    RenderOverlayUniforms overlay_uniforms{};
    AlphaBlendMode alpha_mode = AlphaBlendMode::PreserveDest;
    uint32_t first_instance = 0;
    uint32_t instance_count = 0;
  };

  [[nodiscard]] bool ensureInstanceBufferCapacity(uint32_t needed_bytes);
  [[nodiscard]] uint32_t
  uploadInstances(SDL_GPUCopyPass *copy_pass,
                  const std::vector<SpriteInstance> &instances);
  void recordSlice(SDL_GPUCommandBuffer *cmd, SDL_GPURenderPass *render_pass,
                   const AtlasManager &atlas, SDL_GPUTextureFormat target_format,
                   const glm::mat4 &projection, const glm::vec4 &tint,
                   const RenderOverlayUniforms &overlays,
                   AlphaBlendMode alpha_mode, uint32_t first_instance,
                   uint32_t instance_count);
  void pushTileFragmentUniforms(SDL_GPUCommandBuffer *cmd) const noexcept;

  RenderOverlayUniforms overlay_uniforms_{};
  std::filesystem::path shader_directory_;

  GpuDevice *device_ = nullptr;
  GpuPipelineCache *pipelines_ = nullptr;
  GpuStagingRing *staging_ = nullptr;
  SDL_GPUCommandBuffer *active_cmd_ = nullptr;

  GpuBuffer quad_vb_;
  GpuBuffer quad_ib_;
  GpuBuffer instance_buffer_;
  uint32_t instance_buffer_bytes_ = 0;
  uint32_t prepared_instance_count_ = 0;
  uint32_t prepared_segment_total_instances_ = 0;

  std::vector<SpriteInstance> pending_sprites_;
  std::vector<SpriteInstance> segment_sprites_;
  std::vector<SpriteSegment> segments_;

  glm::mat4 projection_{1.0f};
  glm::vec2 floor_offset_{0.0f, 0.0f};
  glm::vec4 global_tint_{1.0f, 1.0f, 1.0f, 1.0f};
  glm::vec4 placeholder_color_{0.0f, 0.0f, 0.0f, 0.0f};

  AlphaBlendMode alpha_mode_ = AlphaBlendMode::PreserveDest;
  BatchMode mode_ = BatchMode::Sprites;
  bool in_batch_ = false;
  bool in_segment_ = false;
  bool tile_setup_recorded_ = false;

  int draw_call_count_ = 0;
  int sprite_count_ = 0;
  int frame_draw_call_count_ = 0;
  int frame_sprite_count_ = 0;
};

} // namespace MapEditor::Rendering
