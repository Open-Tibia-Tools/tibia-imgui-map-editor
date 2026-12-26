#pragma once
#include "Core/Config.h"
#include "Rendering/Backend/MultiDrawIndirectRenderer.h"
#include "Rendering/Backend/RingBuffer.h"
#include "Rendering/Backend/TileInstance.h"
#include "Rendering/Core/GLHandle.h"
#include "Rendering/Core/Shader.h"
#include "Rendering/Resources/AtlasManager.h"
#include <algorithm>
#include <filesystem>
#include <glm/glm.hpp>
#include <memory>
#include <vector>

namespace MapEditor {

namespace Services {
class SpriteManager; // Forward declaration for CPU fallback
}

namespace Rendering {

// Forward declaration for ID-based rendering
class SpriteAtlasLUT;

/**
 * Per-sprite instance data for instanced rendering.
 * Each sprite needs position, size, UV coordinates, color tint, and atlas
 * layer.
 *
 * Layout matches vertex attributes:
 *   location 2: aRect (x, y, w, h)
 *   location 3: aUV (u_min, v_min, u_max, v_max)
 *   location 4: aTint (r, g, b, a)
 *   location 5: aLayer (atlas_layer as float for compatibility)
 *   location 6: aFlags (uint32, matches TileInstance flags)
 *   location 7: aHouseId (uint32, matches TileInstance house_id)
 */
struct SpriteInstance {
  float x, y;         // Screen position (top-left)
  float w, h;         // Size in pixels
  float u_min, v_min; // UV top-left in atlas
  float u_max, v_max; // UV bottom-right in atlas
  float r, g, b, a;   // Color tint/alpha (1,1,1,1 = no tint)
  float atlas_layer;  // Which layer in the texture array
  uint32_t flags = 0;    // offset 52: Core::TileRenderFlags
  uint32_t house_id = 0; // offset 56: house ID for GPU house shader
  uint32_t _pad3 = 0;    // offset 60: preserves 64-byte alignment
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
  Sprites, // Default mode: Dynamic sprites (UV-based)
  Tiles    // Cached mode: Static tiles (ID-based, VBOs)
};

enum class AlphaBlendMode {
  PreserveDest, // Keep destination FBO alpha untouched (opaque viewports)
  Accumulate    // Porter-Duff over alpha accumulation (transparent layer FBOs)
};

/**
 * High-performance batched sprite renderer using instanced drawing.
 *
 * OPTIMIZATIONS OVER NAIVE APPROACH:
 * 1. Triple-buffered persistent-mapped buffer (no CPU-GPU sync stalls)
 * 2. Flat vector (cache-friendly)
 * 3. Single draw call per atlas texture
 * 4. Fence synchronization for async GPU pipeline
 * 5. DIRECT DATA WRITING: Removed intermediate "PendingSprite" wrapper and
 * sorting since texture arrays handle atlas selection in shader.
 *
 * Usage:
 *   batch.begin(projection);
 *   for each visible tile:
 *       for each sprite in tile:
 *           batch.draw(x, y, w, h, atlasRegion);
 *   batch.end(atlasManager);  // Issues draw calls
 *
 * Performance:
 *   140+ FPS with persistent mapping and direct vector writing.
 */
class SpriteBatch {
public:
  // 64MB buffer = ~1.4M sprites (48 bytes each with tint) - enough for extreme
  // zoomed-out views
  static constexpr size_t MAX_SPRITES_PER_BATCH =
      Config::Performance::MAX_SPRITES_PER_BATCH;
  static constexpr size_t MAX_ATLASES = Config::Performance::MAX_ATLASES;

  explicit SpriteBatch(std::filesystem::path shader_directory = {});
  ~SpriteBatch();

  [[nodiscard]] const std::filesystem::path &
  getShaderDirectory() const noexcept {
    return shader_directory_;
  }

  // Non-copyable, but movable
  SpriteBatch(const SpriteBatch &) = delete;
  SpriteBatch &operator=(const SpriteBatch &) = delete;
  SpriteBatch(SpriteBatch &&other) noexcept;
  SpriteBatch &operator=(SpriteBatch &&other) noexcept;

  /**
   * Initialize GPU resources (shader, VAO, VBOs, RingBuffer).
   * Must be called once before use.
   * @return true if successful
   */
  bool initialize();

  /**
   * Begin a new sprite batch (Dynamic/UV mode). Clears any pending sprites.
   * @param projection The orthographic projection matrix
   * @param alpha_mode Controls how destination FBO alpha is updated
   */
  void begin(const glm::mat4 &projection,
             AlphaBlendMode alpha_mode = AlphaBlendMode::PreserveDest);

  /**
   * Begin a new tile batch (Cached/ID mode).
   * Sets up the tile shader and binds shared resources (Atlas, LUT) once.
   * Subsequent calls to drawTileInstances() will assume this state.
   *
   * @param projection The orthographic projection matrix
   * @param atlas_manager Atlas manager to bind to texture units
   * @param lut Sprite lookup table for ID → UV resolution
   */
  void beginTileBatch(const glm::mat4 &projection,
                      const AtlasManager &atlas_manager, SpriteAtlasLUT &lut,
                      const glm::vec2 &floor_offset = {0.0f, 0.0f});

  /**
   * Queue a sprite for rendering with default white tint.
   * @param x Screen X position (top-left)
   * @param y Screen Y position (top-left)
   * @param w Width in pixels
   * @param h Height in pixels
   * @param region Atlas region containing UV coordinates
   */
  void draw(float x, float y, float w, float h, const AtlasRegion &region);

  /**
   * Queue a sprite with color tint for ghost/overlay effects.
   * @param x Screen X position (top-left)
   * @param y Screen Y position (top-left)
   * @param w Width in pixels
   * @param h Height in pixels
   * @param region Atlas region containing UV coordinates
   * @param r Red tint (0.0-1.0)
   * @param g Green tint (0.0-1.0)
   * @param b Blue tint (0.0-1.0)
   * @param a Alpha (0.0-1.0, 1.0 = opaque)
   */
  void draw(float x, float y, float w, float h, const AtlasRegion &region,
            float r, float g, float b, float a, uint32_t flags = 0,
            uint32_t house_id = 0);

  class ScopedOverlayUniforms {
  public:
    ScopedOverlayUniforms(SpriteBatch &batch,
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
  const RenderOverlayUniforms &getOverlayUniforms() const noexcept {
    return overlay_uniforms_;
  }

  /**
   * Render a VBO containing TileInstance data (ID-based format).
   * Uses tile_batch shader with GPU-side sprite ID resolution.
   *
   * @param vbo The VBO containing TileInstance data
   * @param count Number of instances to draw
   * @param atlas_manager Atlas manager for texture binding
   * @param lut Sprite lookup table for ID → UV resolution
   */
  void drawTileInstances(GLuint vbo, size_t count,
                         const AtlasManager &atlas_manager,
                         SpriteAtlasLUT &lut);

  /**
   * Queue a cached chunk residing inside a GPU mega-buffer slab for
   * Multi-Draw Indirect execution. Must be called between beginTileBatch()
   * and endTileBatch(). Preserves strict submission order across slab switches.
   */
  void queueArenaChunk(GLuint slab_vbo, uint32_t base_instance,
                       uint32_t instance_count);

  /**
   * Flush all queued arena chunk draw commands for the currently bound slab.
   */
  void flushArenaDraws();

  void setUseMDI(bool enabled) { use_mdi_ = enabled; }
  void setUseBaseInstance(bool enabled) { use_base_instance_ = enabled; }

  void resetFrameStats() {
    frame_draw_call_count_ = 0;
    frame_sprite_count_ = 0;
  }

  int getFrameDrawCallCount() const { return frame_draw_call_count_; }
  int getFrameSpriteCount() const { return frame_sprite_count_; }

  /**
   * Render all queued sprites.
   * Uploads to persistent-mapped buffer, issues draw calls.
   *
   * @param atlas_manager The atlas manager to bind textures from
   */
  void end(const AtlasManager &atlas_manager);

  /**
   * End the current tile batch.
   * Restores default state (unbinds tile shader/VAO).
   */
  void endTileBatch();

  /**
   * Set global tint color for all subsequent draws in this batch.
   * Useful for applying global alpha or color overlays (e.g. ghost floors).
   * Resets to (1,1,1,1) in begin().
   */
  void setGlobalTint(float r, float g, float b, float a);

  /**
   * Pre-allocate capacity for the pending sprites vector.
   * Use this if you know the approximate number of sprites to be drawn
   * to avoid dynamic reallocation overhead during the frame.
   * @param capacity Number of sprites to reserve space for
   */
  void ensureCapacity(size_t capacity);

  /**
   * Get number of draw calls issued in last end() call.
   */
  int getDrawCallCount() const { return draw_call_count_; }

  /**
   * Get number of sprites rendered in last end() call.
   */
  int getSpriteCount() const { return sprite_count_; }

private:
  void flush(const AtlasManager &atlas_manager);

  /**
   * Lazy initialization of tile shader and VAO.
   * Called by both beginTileBatch() and drawTileInstances().
   * @return true if initialization succeeded
   */
  bool ensureTileShaderInitialized();
  void uploadOverlayUniforms(Shader &shader) const;

  RenderOverlayUniforms overlay_uniforms_{};

  std::filesystem::path shader_directory_;
  std::unique_ptr<Shader> shader_;      // Legacy UV-based shader
  std::unique_ptr<Shader> tile_shader_; // New ID-based shader

  // OpenGL resources (RAII managed)
  DeferredVAOHandle vao_;
  DeferredVBOHandle quad_vbo_; // Unit quad vertices (static)
  DeferredVBOHandle quad_ebo_; // Unit quad indices (static)

  // Triple-buffered persistent-mapped instance buffer
  RingBuffer ring_buffer_;

  // Flat vector of sprites (cache-friendly!)
  // Optimized: Stores SpriteInstance directly, avoiding intermediate copy
  std::vector<SpriteInstance> pending_sprites_;

  glm::mat4 projection_{1.0f};
  bool in_batch_ = false;
  BatchMode mode_ = BatchMode::Sprites;

  // Multi-draw indirect renderer (GL 4.3+)
  MultiDrawIndirectRenderer mdi_renderer_;
  bool use_mdi_ = false;           // Set to true if GL 4.3+ available
  bool use_base_instance_ = true;  // False forces GL 3.3 attrib-offset fallback

  // State caching to avoid redundant GL calls
  GLuint last_bound_vao_ = 0;
  GLuint current_arena_vbo_ = 0;
  uint32_t queued_arena_instances_ = 0;
  const AtlasManager *active_tile_atlas_ = nullptr;

  // VAO for TileInstance rendering (different vertex layout)
  DeferredVAOHandle tile_vao_;
  bool tile_shader_initialized_ = false;

  // Stats
  int draw_call_count_ = 0;
  int sprite_count_ = 0;
  int frame_draw_call_count_ = 0;
  int frame_sprite_count_ = 0;
};

} // namespace Rendering
} // namespace MapEditor
