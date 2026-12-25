#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Core/GLOffset.h"
#include "Rendering/Resources/ShaderLoader.h"
#include "Rendering/Resources/SpriteAtlasLUT.h"
#include <glad/glad.h>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace Rendering {

void SpriteBatch::drawTileInstances(GLuint vbo, size_t count,
                                    const AtlasManager &atlas_manager,
                                    SpriteAtlasLUT &lut) {
  if (!in_batch_ || vbo == 0 || count == 0)
    return;

  if (!ensureTileShaderInitialized())
    return;

  const bool needs_full_setup = (mode_ != BatchMode::Tiles);

  if (needs_full_setup) {
    flush(atlas_manager);

    tile_shader_->use();
    tile_shader_->setMat4("uMVP", projection_);
    tile_shader_->setVec2("uFloorOffset", glm::vec2(0.0f));
    tile_shader_->setInt("uTextureArray", 0);
    tile_shader_->setInt("uUseSSBO", lut.usesSSBO() ? 1 : 0);
    tile_shader_->setVec4("uGlobalTint", glm::vec4(1.0f));
    tile_shader_->setVec4("uPlaceholderColor", glm::vec4(0.0f));
    uploadOverlayUniforms(*tile_shader_);

    if (lut.usesSSBO()) {
      lut.bind(0);
    } else {
      lut.bind(1);
      tile_shader_->setInt("uSpriteLUT", 1);
    }
    atlas_manager.bind(0);

    glBindVertexArray(tile_vao_.get());
    last_bound_vao_ = tile_vao_.get();
  }

  glBindBuffer(GL_ARRAY_BUFFER, vbo);
  glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(TileInstance),
                        nullptr);
  glVertexAttribIPointer(3, 1, GL_UNSIGNED_INT, sizeof(TileInstance),
                         glByteOffset(4 * sizeof(float)));
  glVertexAttribIPointer(5, 1, GL_UNSIGNED_INT, sizeof(TileInstance),
                         glByteOffset(4 * sizeof(float) + sizeof(uint32_t)));
  glVertexAttribPointer(
      4, 4, GL_FLOAT, GL_FALSE, sizeof(TileInstance),
      glByteOffset(4 * sizeof(float) + 2 * sizeof(uint32_t)));
  glVertexAttribIPointer(6, 1, GL_UNSIGNED_INT, sizeof(TileInstance),
                         glByteOffset(offsetof(TileInstance, house_id)));

  glDrawElementsInstanced(GL_TRIANGLES, 6, GL_UNSIGNED_INT, nullptr,
                          static_cast<GLsizei>(count));

  draw_call_count_++;
  frame_draw_call_count_++;
  sprite_count_ += static_cast<int>(count);
  frame_sprite_count_ += static_cast<int>(count);

  if (needs_full_setup) {
    shader_->use();
    shader_->setMat4("uMVP", projection_);
    shader_->setInt("uTextureArray", 0);
    shader_->setVec4("uGlobalTint", glm::vec4(1.0f));
    uploadOverlayUniforms(*shader_);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    last_bound_vao_ = 0;
  }
}

bool SpriteBatch::ensureTileShaderInitialized() {
  if (tile_shader_initialized_)
    return true;

  tile_shader_ = ShaderLoader::load("tile_batch", shader_directory_);
  if (!tile_shader_ || !tile_shader_->isValid()) {
    spdlog::error("SpriteBatch: Failed to load tile_batch shader: {}",
                  tile_shader_ ? tile_shader_->getError() : "file not found");
    return false;
  }

  tile_vao_.create();
  glBindVertexArray(tile_vao_.get());

  glBindBuffer(GL_ARRAY_BUFFER, quad_vbo_.get());
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                        glByteOffset(2 * sizeof(float)));
  glEnableVertexAttribArray(1);

  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, quad_ebo_.get());

  glEnableVertexAttribArray(2);
  glVertexAttribDivisor(2, 1);
  glEnableVertexAttribArray(3);
  glVertexAttribDivisor(3, 1);
  glEnableVertexAttribArray(4);
  glVertexAttribDivisor(4, 1);
  glEnableVertexAttribArray(5);
  glVertexAttribDivisor(5, 1);
  glEnableVertexAttribArray(6);
  glVertexAttribDivisor(6, 1);

  glBindVertexArray(0);
  tile_shader_initialized_ = true;
  spdlog::info("SpriteBatch: Tile shader and VAO initialized");
  return true;
}

void SpriteBatch::beginTileBatch(const glm::mat4 &projection,
                                 const AtlasManager &atlas_manager,
                                 SpriteAtlasLUT &lut,
                                 const glm::vec2 &floor_offset) {
  projection_ = projection;
  in_batch_ = true;
  mode_ = BatchMode::Tiles;
  draw_call_count_ = 0;
  sprite_count_ = 0;

  if (!ensureTileShaderInitialized())
    return;

  glEnable(GL_BLEND);
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);

  tile_shader_->use();
  tile_shader_->setMat4("uMVP", projection_);
  tile_shader_->setVec2("uFloorOffset", floor_offset);
  tile_shader_->setInt("uTextureArray", 0);
  tile_shader_->setInt("uUseSSBO", lut.usesSSBO() ? 1 : 0);
  tile_shader_->setVec4("uGlobalTint", glm::vec4(1.0f));
  tile_shader_->setVec4("uPlaceholderColor", glm::vec4(0.0f));
  uploadOverlayUniforms(*tile_shader_);

  if (lut.usesSSBO()) {
    lut.bind(0);
  } else {
    lut.bind(1);
    tile_shader_->setInt("uSpriteLUT", 1);
  }
  atlas_manager.bind(0);

  glBindVertexArray(tile_vao_.get());
  active_tile_atlas_ = &atlas_manager;
  current_arena_vbo_ = 0;
  queued_arena_instances_ = 0;
  mdi_renderer_.clear();
}

void SpriteBatch::queueArenaChunk(GLuint slab_vbo, uint32_t base_instance,
                                  uint32_t instance_count) {
  if (!in_batch_ || mode_ != BatchMode::Tiles || slab_vbo == 0 ||
      instance_count == 0) {
    return;
  }

  if (slab_vbo != current_arena_vbo_) {
    flushArenaDraws();
    current_arena_vbo_ = slab_vbo;

    glBindBuffer(GL_ARRAY_BUFFER, slab_vbo);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(TileInstance),
                          nullptr);
    glVertexAttribIPointer(3, 1, GL_UNSIGNED_INT, sizeof(TileInstance),
                           glByteOffset(4 * sizeof(float)));
    glVertexAttribIPointer(5, 1, GL_UNSIGNED_INT, sizeof(TileInstance),
                           glByteOffset(4 * sizeof(float) + sizeof(uint32_t)));
    glVertexAttribPointer(
        4, 4, GL_FLOAT, GL_FALSE, sizeof(TileInstance),
        glByteOffset(4 * sizeof(float) + 2 * sizeof(uint32_t)));
    glVertexAttribIPointer(6, 1, GL_UNSIGNED_INT, sizeof(TileInstance),
                           glByteOffset(offsetof(TileInstance, house_id)));
  }

  if (mdi_renderer_.getCommandCount() >=
      static_cast<size_t>(MultiDrawIndirectRenderer::MAX_COMMANDS)) {
    flushArenaDraws();
  }
  mdi_renderer_.addDrawCommand(6u, instance_count, 0u, 0u, base_instance);
  queued_arena_instances_ += instance_count;
}

void SpriteBatch::flushArenaDraws() {
  if (mdi_renderer_.getCommandCount() == 0 || current_arena_vbo_ == 0) {
    return;
  }

  // Re-bind active texture array right before executing MDI draws: chunk
  // generation inside beginTileBatch() (e.g. CreatureSpriteService colorized
  // outfit uploads or lazy sentinel creation) may call glBindTexture(..., 0)
  // or expand TextureAtlas to a new texture ID.
  if (active_tile_atlas_) {
    active_tile_atlas_->bind(0);
  }

  if (use_mdi_ && mdi_renderer_.isAvailable()) {
    mdi_renderer_.upload();
    mdi_renderer_.execute();
    draw_call_count_++;
    frame_draw_call_count_++;
  } else if (use_base_instance_ &&
             glDrawElementsInstancedBaseInstance != nullptr) {
    for (const auto &cmd : mdi_renderer_.getCommands()) {
      glDrawElementsInstancedBaseInstance(
          GL_TRIANGLES, static_cast<GLsizei>(cmd.count), GL_UNSIGNED_INT,
          nullptr, static_cast<GLsizei>(cmd.instanceCount), cmd.baseInstance);
      draw_call_count_++;
      frame_draw_call_count_++;
    }
  } else {
    // Re-bind slab VBO before glVertexAttribPointer: slab creation or GL 3.3
    // uploadTiles()/patchSpriteId() inside beginTileBatch() unbinds
    // GL_ARRAY_BUFFER to 0.
    glBindBuffer(GL_ARRAY_BUFFER, current_arena_vbo_);
    for (const auto &cmd : mdi_renderer_.getCommands()) {
      const size_t base_bytes =
          static_cast<size_t>(cmd.baseInstance) * sizeof(TileInstance);
      glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(TileInstance),
                            glByteOffset(base_bytes));
      glVertexAttribIPointer(3, 1, GL_UNSIGNED_INT, sizeof(TileInstance),
                             glByteOffset(base_bytes + 4 * sizeof(float)));
      glVertexAttribIPointer(
          5, 1, GL_UNSIGNED_INT, sizeof(TileInstance),
          glByteOffset(base_bytes + 4 * sizeof(float) + sizeof(uint32_t)));
      glVertexAttribPointer(
          4, 4, GL_FLOAT, GL_FALSE, sizeof(TileInstance),
          glByteOffset(base_bytes + 4 * sizeof(float) + 2 * sizeof(uint32_t)));
      glVertexAttribIPointer(
          6, 1, GL_UNSIGNED_INT, sizeof(TileInstance),
          glByteOffset(base_bytes + offsetof(TileInstance, house_id)));
      glDrawElementsInstanced(GL_TRIANGLES, 6, GL_UNSIGNED_INT, nullptr,
                              static_cast<GLsizei>(cmd.instanceCount));
      draw_call_count_++;
      frame_draw_call_count_++;
    }
  }

  sprite_count_ += static_cast<int>(queued_arena_instances_);
  frame_sprite_count_ += static_cast<int>(queued_arena_instances_);
  queued_arena_instances_ = 0;
  mdi_renderer_.clear();
}

void SpriteBatch::endTileBatch() {
  if (!in_batch_ || mode_ != BatchMode::Tiles) {
    return;
  }

  flushArenaDraws();
  current_arena_vbo_ = 0;
  active_tile_atlas_ = nullptr;
  in_batch_ = false;
  mode_ = BatchMode::Sprites;

  if (mdi_renderer_.isAvailable()) {
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
  }
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  glBindVertexArray(0);
  glDisable(GL_BLEND);
}

} // namespace Rendering
} // namespace MapEditor
