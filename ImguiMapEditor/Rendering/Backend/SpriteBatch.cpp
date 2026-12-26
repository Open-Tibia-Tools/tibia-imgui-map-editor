#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Core/GLOffset.h"
#include "Rendering/Resources/ShaderLoader.h"
#include "Rendering/Resources/SpriteAtlasLUT.h"
#include "Rendering/Sprites/SpriteManager.h"
#include <array>
#include <cstring>
#include <glad/glad.h>
#include <glm/gtc/type_ptr.hpp>
#include <numeric>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor {
namespace Rendering {

SpriteBatch::SpriteBatch(std::filesystem::path shader_directory)
    : shader_directory_(std::move(shader_directory)) {
  // Reserve capacity upfront to avoid reallocations
  pending_sprites_.reserve(MAX_SPRITES_PER_BATCH);
}

SpriteBatch::~SpriteBatch() {
  // RAII handles cleanup automatically via DeferredVAOHandle/DeferredVBOHandle
  // ring_buffer_ cleanup handled by its destructor
}

SpriteBatch::SpriteBatch(SpriteBatch &&other) noexcept
    : overlay_uniforms_(other.overlay_uniforms_),
      shader_directory_(std::move(other.shader_directory_)),
      shader_(std::move(other.shader_)),
      tile_shader_(std::move(other.tile_shader_)), vao_(std::move(other.vao_)),
      quad_vbo_(std::move(other.quad_vbo_)),
      quad_ebo_(std::move(other.quad_ebo_)),
      ring_buffer_(std::move(other.ring_buffer_)),
      pending_sprites_(std::move(other.pending_sprites_)),
      projection_(other.projection_), in_batch_(other.in_batch_),
      mode_(other.mode_), mdi_renderer_(std::move(other.mdi_renderer_)),
      use_mdi_(other.use_mdi_), use_base_instance_(other.use_base_instance_),
      last_bound_vao_(other.last_bound_vao_),
      current_arena_vbo_(other.current_arena_vbo_),
      queued_arena_instances_(other.queued_arena_instances_),
      active_tile_atlas_(other.active_tile_atlas_),
      tile_vao_(std::move(other.tile_vao_)),
      tile_shader_initialized_(other.tile_shader_initialized_),
      draw_call_count_(other.draw_call_count_),
      sprite_count_(other.sprite_count_),
      frame_draw_call_count_(other.frame_draw_call_count_),
      frame_sprite_count_(other.frame_sprite_count_) {
  other.in_batch_ = false;
  other.mode_ = BatchMode::Sprites;
  other.use_mdi_ = false;
  other.use_base_instance_ = true;
  other.last_bound_vao_ = 0;
  other.current_arena_vbo_ = 0;
  other.queued_arena_instances_ = 0;
  other.active_tile_atlas_ = nullptr;
  other.tile_shader_initialized_ = false;
  other.draw_call_count_ = 0;
  other.sprite_count_ = 0;
  other.frame_draw_call_count_ = 0;
  other.frame_sprite_count_ = 0;
}

SpriteBatch &SpriteBatch::operator=(SpriteBatch &&other) noexcept {
  if (this != &other) {
    overlay_uniforms_ = other.overlay_uniforms_;
    shader_directory_ = std::move(other.shader_directory_);
    shader_ = std::move(other.shader_);
    tile_shader_ = std::move(other.tile_shader_);
    vao_ = std::move(other.vao_);
    quad_vbo_ = std::move(other.quad_vbo_);
    quad_ebo_ = std::move(other.quad_ebo_);
    ring_buffer_ = std::move(other.ring_buffer_);
    pending_sprites_ = std::move(other.pending_sprites_);
    projection_ = other.projection_;
    in_batch_ = other.in_batch_;
    mode_ = other.mode_;
    mdi_renderer_ = std::move(other.mdi_renderer_);
    use_mdi_ = other.use_mdi_;
    use_base_instance_ = other.use_base_instance_;
    last_bound_vao_ = other.last_bound_vao_;
    current_arena_vbo_ = other.current_arena_vbo_;
    queued_arena_instances_ = other.queued_arena_instances_;
    active_tile_atlas_ = other.active_tile_atlas_;
    tile_vao_ = std::move(other.tile_vao_);
    tile_shader_initialized_ = other.tile_shader_initialized_;
    draw_call_count_ = other.draw_call_count_;
    sprite_count_ = other.sprite_count_;
    frame_draw_call_count_ = other.frame_draw_call_count_;
    frame_sprite_count_ = other.frame_sprite_count_;

    other.in_batch_ = false;
    other.mode_ = BatchMode::Sprites;
    other.use_mdi_ = false;
    other.use_base_instance_ = true;
    other.last_bound_vao_ = 0;
    other.current_arena_vbo_ = 0;
    other.queued_arena_instances_ = 0;
    other.active_tile_atlas_ = nullptr;
    other.tile_shader_initialized_ = false;
    other.draw_call_count_ = 0;
    other.sprite_count_ = 0;
    other.frame_draw_call_count_ = 0;
    other.frame_sprite_count_ = 0;
  }
  return *this;
}

bool SpriteBatch::initialize() {
  // Load shader from external files
  shader_ = ShaderLoader::load("sprite_batch", shader_directory_);
  if (!shader_ || !shader_->isValid()) {
    spdlog::error("SpriteBatch: Failed to load shader: {}",
                  shader_ ? shader_->getError() : "file not found");
    return false;
  }

  // Initialize ring buffer for instance data
  if (!ring_buffer_.initialize(sizeof(SpriteInstance), MAX_SPRITES_PER_BATCH)) {
    spdlog::error("SpriteBatch: Failed to initialize ring buffer");
    return false;
  }

  // Create VAO and VBOs using deferred RAII handles
  vao_.create();
  quad_vbo_.create();
  quad_ebo_.create();

  glBindVertexArray(vao_.get());

  // Unit quad vertices (position + texcoord)
  // Top-left origin, Y-down coordinate system
  float quad_vertices[] = {
      // pos      // texcoord
      0.0f, 0.0f, 0.0f, 0.0f, // top-left
      1.0f, 0.0f, 1.0f, 0.0f, // top-right
      1.0f, 1.0f, 1.0f, 1.0f, // bottom-right
      0.0f, 1.0f, 0.0f, 1.0f  // bottom-left
  };

  unsigned int quad_indices[] = {0, 1, 2, 2, 3, 0};

  // Upload quad geometry (static)
  glBindBuffer(GL_ARRAY_BUFFER, quad_vbo_.get());
  glBufferData(GL_ARRAY_BUFFER, sizeof(quad_vertices), quad_vertices,
               GL_STATIC_DRAW);

  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, quad_ebo_.get());
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(quad_indices), quad_indices,
               GL_STATIC_DRAW);

  // Vertex attributes for quad
  // Location 0: position (vec2)
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
  glEnableVertexAttribArray(0);

  // Location 1: texcoord (vec2)
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                        glByteOffset(2 * sizeof(float)));
  glEnableVertexAttribArray(1);

  // Bind ring buffer for instance attributes
  glBindBuffer(GL_ARRAY_BUFFER, ring_buffer_.getBufferId());

  // Location 2: rect (vec4) - x, y, w, h
  glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(SpriteInstance),
                        nullptr);
  glEnableVertexAttribArray(2);
  glVertexAttribDivisor(2, 1); // Per-instance

  // Location 3: uv (vec4) - u_min, v_min, u_max, v_max
  glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, sizeof(SpriteInstance),
                        glByteOffset(4 * sizeof(float)));
  glEnableVertexAttribArray(3);
  glVertexAttribDivisor(3, 1); // Per-instance

  // Location 4: tint (vec4) - r, g, b, a
  glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, sizeof(SpriteInstance),
                        glByteOffset(8 * sizeof(float)));
  glEnableVertexAttribArray(4);
  glVertexAttribDivisor(4, 1); // Per-instance

  // Location 5: atlas layer (float) - for texture array sampling
  glVertexAttribPointer(5, 1, GL_FLOAT, GL_FALSE, sizeof(SpriteInstance),
                        glByteOffset(12 * sizeof(float)));
  glEnableVertexAttribArray(5);
  glVertexAttribDivisor(5, 1); // Per-instance

  // Location 6: flags (uint32) - Core::TileRenderFlags
  glVertexAttribIPointer(6, 1, GL_UNSIGNED_INT, sizeof(SpriteInstance),
                         glByteOffset(offsetof(SpriteInstance, flags)));
  glEnableVertexAttribArray(6);
  glVertexAttribDivisor(6, 1);

  // Location 7: house_id (uint32)
  glVertexAttribIPointer(7, 1, GL_UNSIGNED_INT, sizeof(SpriteInstance),
                         glByteOffset(offsetof(SpriteInstance, house_id)));
  glEnableVertexAttribArray(7);
  glVertexAttribDivisor(7, 1);

  glBindVertexArray(0);

  // Initialize multi-draw indirect if GL 4.3+ available
  if (mdi_renderer_.initialize()) {
    use_mdi_ = true;
    spdlog::info("SpriteBatch: Multi-draw indirect enabled (GL 4.3+)");
  }

  spdlog::info("SpriteBatch initialized with {} ring buffer",
               ring_buffer_.isPersistentlyMapped() ? "persistent-mapped"
                                                   : "orphaning");
  return true;
}

void SpriteBatch::begin(const glm::mat4 &projection, AlphaBlendMode alpha_mode) {
  projection_ = projection;
  pending_sprites_.clear();
  in_batch_ = true;
  mode_ = BatchMode::Sprites; // [UB FIX] Ensure mode is reset to Sprites (in case previous tile batch wasn't closed correctly)
  draw_call_count_ = 0;
  sprite_count_ = 0;

  // Reset state cache for new frame
  last_bound_vao_ = 0;

  // Set shader state once at beginning
  glEnable(GL_BLEND);
  if (alpha_mode == AlphaBlendMode::Accumulate) {
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE,
                        GL_ONE_MINUS_SRC_ALPHA);
  } else {
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
  }

  shader_->use();
  shader_->setMat4("uMVP", projection_);
  shader_->setInt("uTextureArray", 0);
  shader_->setVec4("uGlobalTint", glm::vec4(1.0f, 1.0f, 1.0f, 1.0f));
  uploadOverlayUniforms(*shader_);
}

void SpriteBatch::uploadOverlayUniforms(Shader &shader) const {
  shader.setInt("uShowTechnicalItems", overlay_uniforms_.show_technical_items ? 1 : 0);
  shader.setInt("uShowInvalidTiles", overlay_uniforms_.show_invalid_tiles ? 1 : 0);
  shader.setInt("uShowInvalidZones", overlay_uniforms_.show_invalid_zones ? 1 : 0);
  shader.setInt("uShowHouses", overlay_uniforms_.show_houses ? 1 : 0);
  shader.setInt("uExtHouseShader", overlay_uniforms_.ext_house_shader ? 1 : 0);
  shader.setUInt("uCurrentHouseId", overlay_uniforms_.current_house_id);
  shader.setInt("uShowBlocking", overlay_uniforms_.show_blocking ? 1 : 0);
  shader.setInt("uExtPathingShader", overlay_uniforms_.ext_pathing_shader ? 1 : 0);
  shader.setInt("uShowTowns", overlay_uniforms_.show_towns ? 1 : 0);
}

void SpriteBatch::setGlobalTint(float r, float g, float b, float a) {
  if (!in_batch_)
    return;

  if (mode_ == BatchMode::Sprites) {
    // Flush pending sprites before changing state
    // The design assumes setGlobalTint is called for a whole batch or section.
    // If pending_sprites_ is not empty, we MUST flush it before changing
    // uniform, otherwise previous sprites get new tint. BUT we don't have
    // AtlasManager here. For GhostFloorRenderer, we set tint ONCE per floor
    // (before any draws). So for now, we assume this is called when
    // pending_sprites_ is empty, or warn.
    if (!pending_sprites_.empty()) {
      spdlog::warn("SpriteBatch::setGlobalTint called with pending sprites! "
                   "Flush batch first or set tint before drawing.");
    }
    shader_->setVec4("uGlobalTint", glm::vec4(r, g, b, a));
  } else {
    // Tile Mode: flush any queued MDI commands before changing global tint
    // so previously queued chunks keep the previous tint.
    flushArenaDraws();
    if (tile_shader_) {
      tile_shader_->setVec4("uGlobalTint", glm::vec4(r, g, b, a));
    }
  }
}

void SpriteBatch::ensureCapacity(size_t capacity) {
  if (pending_sprites_.capacity() < capacity) {
    pending_sprites_.reserve(capacity);
  }
}

void SpriteBatch::draw(float x, float y, float w, float h,
                       const AtlasRegion &region) {
  draw(x, y, w, h, region, 1.0f, 1.0f, 1.0f, 1.0f);
}

void SpriteBatch::draw(float x, float y, float w, float h,
                       const AtlasRegion &region, float r, float g, float b,
                       float a, uint32_t flags, uint32_t house_id) {
  if (!in_batch_) {
    spdlog::warn("SpriteBatch::draw called outside begin/end");
    return;
  }

  SpriteInstance &inst = pending_sprites_.emplace_back();
  inst.x = x;
  inst.y = y;
  inst.w = w;
  inst.h = h;
  inst.u_min = region.u_min;
  inst.v_min = region.v_min;
  inst.u_max = region.u_max;
  inst.v_max = region.v_max;
  inst.r = r;
  inst.g = g;
  inst.b = b;
  inst.a = a;
  inst.atlas_layer = static_cast<float>(region.atlas_index);
  inst.flags = flags;
  inst.house_id = house_id;
  inst._pad3 = 0u;
}

void SpriteBatch::flush(const AtlasManager &atlas_manager) {
  if (pending_sprites_.empty())
    return;

  atlas_manager.bind(0);

  // Optimization: avoid redundant VAO binding
  if (last_bound_vao_ != vao_.get()) {
    glBindVertexArray(vao_.get());
    last_bound_vao_ = vao_.get();
  }

  glBindBuffer(GL_ARRAY_BUFFER, ring_buffer_.getBufferId());

  size_t total_sprites = pending_sprites_.size();
  size_t processed_sprites = 0;
  size_t max_per_batch = ring_buffer_.getMaxElements();

  while (processed_sprites < total_sprites) {
    size_t batch_size =
        std::min(total_sprites - processed_sprites, max_per_batch);

    void *buffer_ptr = ring_buffer_.waitAndMap(batch_size);
    if (!buffer_ptr)
      break;

    memcpy(buffer_ptr, pending_sprites_.data() + processed_sprites,
           batch_size * sizeof(SpriteInstance));
    ring_buffer_.finishWrite();

    size_t section_offset = ring_buffer_.getCurrentSectionOffset();

    // Update attribute pointers for ring buffer
    // Note: Using glVertexAttribPointer repeatedly inside render loop is not
    // ideal but safe. For static drawing we do this anyway.
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(SpriteInstance),
                          glByteOffset(section_offset));
    glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, sizeof(SpriteInstance),
                          glByteOffset(section_offset + 16));
    glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, sizeof(SpriteInstance),
                          glByteOffset(section_offset + 32));
    glVertexAttribPointer(5, 1, GL_FLOAT, GL_FALSE, sizeof(SpriteInstance),
                          glByteOffset(section_offset + 48));
    glVertexAttribIPointer(
        6, 1, GL_UNSIGNED_INT, sizeof(SpriteInstance),
        glByteOffset(section_offset + offsetof(SpriteInstance, flags)));
    glVertexAttribIPointer(
        7, 1, GL_UNSIGNED_INT, sizeof(SpriteInstance),
        glByteOffset(section_offset + offsetof(SpriteInstance, house_id)));

    glDrawElementsInstanced(GL_TRIANGLES, 6, GL_UNSIGNED_INT, nullptr,
                            static_cast<GLsizei>(batch_size));

    draw_call_count_++;
    frame_draw_call_count_++;
    ring_buffer_.signalFinished();

    processed_sprites += batch_size;
    sprite_count_ += static_cast<int>(batch_size);
    frame_sprite_count_ += static_cast<int>(batch_size);
  }

  pending_sprites_.clear();
}

void SpriteBatch::end(const AtlasManager &atlas_manager) {
  if (!in_batch_) {
    spdlog::warn("SpriteBatch::end called without begin");
    return;
  }

  in_batch_ = false;

  // Flush remaining dynamic sprites
  flush(atlas_manager);

  glBindVertexArray(0);
  glDisable(GL_BLEND);
}

} // namespace Rendering
} // namespace MapEditor
