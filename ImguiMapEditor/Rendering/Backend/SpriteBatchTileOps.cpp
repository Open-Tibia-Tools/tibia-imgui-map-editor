#include "Rendering/Backend/SpriteBatch.h"

#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Resources/SpriteAtlasLUT.h"

namespace MapEditor::Rendering {

namespace {

struct TileBatchVSUniforms {
  glm::mat4 mvp{1.0f};
  glm::vec2 floor_offset{0.0f};
  uint32_t max_sprites = SpriteAtlasLUT::MAX_SPRITES;
  uint32_t _pad0 = 0u;
};
static_assert(sizeof(TileBatchVSUniforms) == 80);

struct TileBatchFSUniforms {
  glm::vec4 global_tint{1.0f};
  glm::vec4 placeholder_color{0.0f};
  int32_t show_technical_items = 1;
  int32_t show_invalid_tiles = 1;
  int32_t show_invalid_zones = 1;
  int32_t show_houses = 0;
  int32_t ext_house_shader = 1;
  uint32_t current_house_id = 0;
  int32_t show_blocking = 0;
  int32_t ext_pathing_shader = 1;
  int32_t show_towns = 0;
  int32_t _pad0[3] = {0, 0, 0};
};
static_assert(sizeof(TileBatchFSUniforms) == 80);

} // namespace

void SpriteBatch::beginTiles(const glm::mat4 &projection,
                             const glm::vec2 &floor_offset,
                             AlphaBlendMode alpha_mode) {
  projection_ = projection;
  floor_offset_ = floor_offset;
  global_tint_ = glm::vec4(1.0f, 1.0f, 1.0f, 1.0f);
  placeholder_color_ = glm::vec4(0.0f, 0.0f, 0.0f, 0.0f);
  alpha_mode_ = alpha_mode;
  mode_ = BatchMode::Tiles;
  in_batch_ = true;
  tile_setup_recorded_ = false;
  draw_call_count_ = 0;
  sprite_count_ = 0;
}

void SpriteBatch::pushTileFragmentUniforms(
    SDL_GPUCommandBuffer *cmd) const noexcept {
  if (cmd == nullptr) {
    return;
  }
  const TileBatchFSUniforms fs_ubo{
      .global_tint = global_tint_,
      .placeholder_color = placeholder_color_,
      .show_technical_items = overlay_uniforms_.show_technical_items ? 1 : 0,
      .show_invalid_tiles = overlay_uniforms_.show_invalid_tiles ? 1 : 0,
      .show_invalid_zones = overlay_uniforms_.show_invalid_zones ? 1 : 0,
      .show_houses = overlay_uniforms_.show_houses ? 1 : 0,
      .ext_house_shader = overlay_uniforms_.ext_house_shader ? 1 : 0,
      .current_house_id = overlay_uniforms_.current_house_id,
      .show_blocking = overlay_uniforms_.show_blocking ? 1 : 0,
      .ext_pathing_shader = overlay_uniforms_.ext_pathing_shader ? 1 : 0,
      .show_towns = overlay_uniforms_.show_towns ? 1 : 0,
      ._pad0 = {0, 0, 0},
  };
  SDL_PushGPUFragmentUniformData(cmd, 0u, &fs_ubo, sizeof(fs_ubo));
}

void SpriteBatch::recordTileSetup(SDL_GPURenderPass *render_pass,
                                  const AtlasManager &atlas,
                                  const SpriteAtlasLUT &lut,
                                  SDL_GPUTextureFormat target_format) {
  recordTileSetup(active_cmd_, render_pass, atlas, lut, target_format);
}

void SpriteBatch::recordTileSetup(SDL_GPUCommandBuffer *cmd,
                                  SDL_GPURenderPass *render_pass,
                                  const AtlasManager &atlas,
                                  const SpriteAtlasLUT &lut,
                                  SDL_GPUTextureFormat target_format) {
  if (!isInitialized() || cmd == nullptr || render_pass == nullptr ||
      atlas.getTexture() == nullptr || lut.getBuffer() == nullptr ||
      target_format == SDL_GPU_TEXTUREFORMAT_INVALID) {
    return;
  }

  PipelineId pso_id = PipelineId::TileBatchPreserveDest;
  if (alpha_mode_ == AlphaBlendMode::Accumulate) {
    pso_id = PipelineId::TileBatchAccumulate;
  } else if (alpha_mode_ == AlphaBlendMode::Opaque) {
    pso_id = PipelineId::TileBatchOpaque;
  }

  SDL_GPUGraphicsPipeline *pso = pipelines_->getOrCreate(pso_id, target_format);
  if (pso == nullptr) {
    return;
  }

  SDL_BindGPUGraphicsPipeline(render_pass, pso);

  SDL_GPUBuffer *lut_buf = lut.getBuffer();
  SDL_BindGPUVertexStorageBuffers(render_pass, 0u, &lut_buf, 1u);

  const TileBatchVSUniforms vs_ubo{
      .mvp = projection_,
      .floor_offset = floor_offset_,
      .max_sprites = SpriteAtlasLUT::MAX_SPRITES,
      ._pad0 = 0u,
  };
  SDL_PushGPUVertexUniformData(cmd, 0u, &vs_ubo, sizeof(vs_ubo));

  pushTileFragmentUniforms(cmd);

  const SDL_GPUTextureSamplerBinding tex_binding{
      .texture = atlas.getTexture(),
      .sampler = device_->nearestClamp(),
  };
  SDL_BindGPUFragmentSamplers(render_pass, 0u, &tex_binding, 1u);

  const SDL_GPUBufferBinding quad_vb_binding{quad_vb_.get(), 0u};
  SDL_BindGPUVertexBuffers(render_pass, 0u, &quad_vb_binding, 1u);

  const SDL_GPUBufferBinding quad_ib_binding{quad_ib_.get(), 0u};
  SDL_BindGPUIndexBuffer(render_pass, &quad_ib_binding,
                         SDL_GPU_INDEXELEMENTSIZE_16BIT);

  active_cmd_ = cmd;
  tile_setup_recorded_ = true;
}

} // namespace MapEditor::Rendering
