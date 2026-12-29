#include "Rendering/Core/GpuPipelineCache.h"

#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Backend/TileInstance.h"
#include <SDL3/SDL_error.h>
#include <array>
#include <cstddef>
#include <spdlog/spdlog.h>
#include <span>
#include <utility>

namespace MapEditor::Rendering {

namespace {

enum class BlendPreset : uint8_t {
  Opaque,
  PreserveDest,
  Accumulate,
  Multiply,
  FloorFade,
};

[[nodiscard]] SDL_GPUColorTargetBlendState
makeBlendState(BlendPreset preset) noexcept {
  SDL_GPUColorTargetBlendState bs{};
  bs.color_write_mask = SDL_GPU_COLORCOMPONENT_R | SDL_GPU_COLORCOMPONENT_G |
                        SDL_GPU_COLORCOMPONENT_B | SDL_GPU_COLORCOMPONENT_A;
  bs.enable_color_write_mask = false;
  bs.color_blend_op = SDL_GPU_BLENDOP_ADD;
  bs.alpha_blend_op = SDL_GPU_BLENDOP_ADD;

  switch (preset) {
  case BlendPreset::Opaque:
    bs.enable_blend = false;
    bs.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    bs.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
    bs.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    bs.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
    break;
  case BlendPreset::PreserveDest:
    bs.enable_blend = true;
    bs.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
    bs.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    bs.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
    bs.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    break;
  case BlendPreset::Accumulate:
    bs.enable_blend = true;
    bs.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
    bs.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    bs.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    bs.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    break;
  case BlendPreset::Multiply:
    bs.enable_blend = true;
    bs.src_color_blendfactor = SDL_GPU_BLENDFACTOR_DST_COLOR;
    bs.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
    bs.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
    bs.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    break;
  case BlendPreset::FloorFade:
    bs.enable_blend = true;
    bs.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    bs.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    bs.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
    bs.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    break;
  }
  return bs;
}

struct PipelineLayoutSpec {
  ShaderId shader_id;
  SDL_GPUPrimitiveType primitive_type;
  BlendPreset blend;
  std::span<const SDL_GPUVertexBufferDescription> vertex_buffers;
  std::span<const SDL_GPUVertexAttribute> vertex_attributes;
};

constexpr std::array<SDL_GPUVertexBufferDescription, 1> kColorOverlayBuffers = {
    {
        {.slot = 0,
         .pitch = 6u * sizeof(float),
         .input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
         .instance_step_rate = 0},
    }};

constexpr std::array<SDL_GPUVertexAttribute, 2> kColorOverlayAttrs = {{
    {.location = 0,
     .buffer_slot = 0,
     .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2,
     .offset = 0},
    {.location = 1,
     .buffer_slot = 0,
     .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4,
     .offset = 2u * sizeof(float)},
}};

constexpr std::array<SDL_GPUVertexBufferDescription, 1> kPosUvQuadBuffers = {{
    {.slot = 0,
     .pitch = 4u * sizeof(float),
     .input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
     .instance_step_rate = 0},
}};

constexpr std::array<SDL_GPUVertexAttribute, 2> kPosUvQuadAttrs = {{
    {.location = 0,
     .buffer_slot = 0,
     .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2,
     .offset = 0},
    {.location = 1,
     .buffer_slot = 0,
     .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2,
     .offset = 2u * sizeof(float)},
}};

constexpr std::array<SDL_GPUVertexBufferDescription, 1> kSilhouetteBuffers = {{
    {.slot = 0,
     .pitch = 2u * sizeof(float),
     .input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
     .instance_step_rate = 0},
}};

constexpr std::array<SDL_GPUVertexAttribute, 1> kSilhouetteAttrs = {{
    {.location = 0,
     .buffer_slot = 0,
     .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2,
     .offset = 0},
}};

constexpr std::array<SDL_GPUVertexBufferDescription, 2> kSpriteBatchBuffers = {{
    {.slot = 0,
     .pitch = 4u * sizeof(float),
     .input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
     .instance_step_rate = 0},
    {.slot = 1,
     .pitch = sizeof(SpriteInstance),
     .input_rate = SDL_GPU_VERTEXINPUTRATE_INSTANCE,
     .instance_step_rate = 0},
}};

constexpr std::array<SDL_GPUVertexAttribute, 8> kSpriteBatchAttrs = {{
    {.location = 0,
     .buffer_slot = 0,
     .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2,
     .offset = 0},
    {.location = 1,
     .buffer_slot = 0,
     .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2,
     .offset = 2u * sizeof(float)},
    {.location = 2,
     .buffer_slot = 1,
     .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4,
     .offset = static_cast<Uint32>(offsetof(SpriteInstance, x))},
    {.location = 3,
     .buffer_slot = 1,
     .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4,
     .offset = static_cast<Uint32>(offsetof(SpriteInstance, u_min))},
    {.location = 4,
     .buffer_slot = 1,
     .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4,
     .offset = static_cast<Uint32>(offsetof(SpriteInstance, r))},
    {.location = 5,
     .buffer_slot = 1,
     .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT,
     .offset = static_cast<Uint32>(offsetof(SpriteInstance, atlas_layer))},
    {.location = 6,
     .buffer_slot = 1,
     .format = SDL_GPU_VERTEXELEMENTFORMAT_UINT,
     .offset = static_cast<Uint32>(offsetof(SpriteInstance, flags))},
    {.location = 7,
     .buffer_slot = 1,
     .format = SDL_GPU_VERTEXELEMENTFORMAT_UINT,
     .offset = static_cast<Uint32>(offsetof(SpriteInstance, house_id))},
}};

constexpr std::array<SDL_GPUVertexBufferDescription, 2> kTileBatchBuffers = {{
    {.slot = 0,
     .pitch = 4u * sizeof(float),
     .input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
     .instance_step_rate = 0},
    {.slot = 1,
     .pitch = sizeof(TileInstance),
     .input_rate = SDL_GPU_VERTEXINPUTRATE_INSTANCE,
     .instance_step_rate = 0},
}};

constexpr std::array<SDL_GPUVertexAttribute, 7> kTileBatchAttrs = {{
    {.location = 0,
     .buffer_slot = 0,
     .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2,
     .offset = 0},
    {.location = 1,
     .buffer_slot = 0,
     .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2,
     .offset = 2u * sizeof(float)},
    {.location = 2,
     .buffer_slot = 1,
     .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4,
     .offset = static_cast<Uint32>(offsetof(TileInstance, x))},
    {.location = 3,
     .buffer_slot = 1,
     .format = SDL_GPU_VERTEXELEMENTFORMAT_UINT,
     .offset = static_cast<Uint32>(offsetof(TileInstance, sprite_id))},
    {.location = 4,
     .buffer_slot = 1,
     .format = SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM,
     .offset = static_cast<Uint32>(offsetof(TileInstance, rgba8))},
    {.location = 5,
     .buffer_slot = 1,
     .format = SDL_GPU_VERTEXELEMENTFORMAT_UINT,
     .offset = static_cast<Uint32>(offsetof(TileInstance, flags))},
    {.location = 6,
     .buffer_slot = 1,
     .format = SDL_GPU_VERTEXELEMENTFORMAT_UINT,
     .offset = static_cast<Uint32>(offsetof(TileInstance, house_id))},
}};

[[nodiscard]] PipelineLayoutSpec getLayoutSpec(PipelineId id) noexcept {
  switch (id) {
  case PipelineId::ColorOverlay:
    return {ShaderId::ColorOverlay, SDL_GPU_PRIMITIVETYPE_TRIANGLELIST,
            BlendPreset::PreserveDest, kColorOverlayBuffers,
            kColorOverlayAttrs};
  case PipelineId::LightOverlayMultiply:
    return {ShaderId::LightOverlay, SDL_GPU_PRIMITIVETYPE_TRIANGLELIST,
            BlendPreset::Multiply, kPosUvQuadBuffers, kPosUvQuadAttrs};
  case PipelineId::Minimap:
    return {ShaderId::Minimap, SDL_GPU_PRIMITIVETYPE_TRIANGLELIST,
            BlendPreset::PreserveDest, kPosUvQuadBuffers, kPosUvQuadAttrs};
  case PipelineId::SilhouetteOverlay:
    return {ShaderId::SilhouetteOverlay, SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP,
            BlendPreset::Accumulate, kSilhouetteBuffers, kSilhouetteAttrs};
  case PipelineId::SpriteBatchPreserveDest:
    return {ShaderId::SpriteBatch, SDL_GPU_PRIMITIVETYPE_TRIANGLELIST,
            BlendPreset::PreserveDest, kSpriteBatchBuffers, kSpriteBatchAttrs};
  case PipelineId::SpriteBatchAccumulate:
    return {ShaderId::SpriteBatch, SDL_GPU_PRIMITIVETYPE_TRIANGLELIST,
            BlendPreset::Accumulate, kSpriteBatchBuffers, kSpriteBatchAttrs};
  case PipelineId::TileBatchPreserveDest:
    return {ShaderId::TileBatch, SDL_GPU_PRIMITIVETYPE_TRIANGLELIST,
            BlendPreset::PreserveDest, kTileBatchBuffers, kTileBatchAttrs};
  case PipelineId::TileBatchAccumulate:
    return {ShaderId::TileBatch, SDL_GPU_PRIMITIVETYPE_TRIANGLELIST,
            BlendPreset::Accumulate, kTileBatchBuffers, kTileBatchAttrs};
  case PipelineId::TileBatchOpaque:
    return {ShaderId::TileBatch, SDL_GPU_PRIMITIVETYPE_TRIANGLELIST,
            BlendPreset::Opaque, kTileBatchBuffers, kTileBatchAttrs};
  case PipelineId::FloorFade:
    return {ShaderId::FloorFade, SDL_GPU_PRIMITIVETYPE_TRIANGLELIST,
            BlendPreset::FloorFade, kPosUvQuadBuffers, kPosUvQuadAttrs};
  case PipelineId::Count:
    break;
  }
  return {};
}

} // namespace

GpuPipelineCache::~GpuPipelineCache() { shutdown(); }

bool GpuPipelineCache::initialize(SDL_GPUDevice *device,
                                  std::filesystem::path shader_directory) {
  shutdown();
  if (device == nullptr) {
    return false;
  }
  device_ = device;
  shader_directory_ = std::move(shader_directory);
  return true;
}

void GpuPipelineCache::shutdown() noexcept {
  pipelines_.clear();
  for (auto &cp : compute_pipelines_) {
    cp.reset();
  }
  for (auto &prog : shaders_) {
    prog.vertex.reset();
    prog.fragment.reset();
  }
  device_ = nullptr;
}

const LoadedShaderProgram *
GpuPipelineCache::getOrLoadShaders(ShaderId id) {
  const size_t idx = static_cast<size_t>(id);
  if (idx >= shaders_.size() || device_ == nullptr) {
    return nullptr;
  }
  if (!shaders_[idx].isValid()) {
    shaders_[idx] =
        GpuShaderLoader::loadProgram(device_, id, shader_directory_);
    if (!shaders_[idx].isValid()) {
      return nullptr;
    }
  }
  return &shaders_[idx];
}

GpuGraphicsPipeline
GpuPipelineCache::createPipeline(PipelineId id,
                                 SDL_GPUTextureFormat color_format) {
  if (device_ == nullptr || id >= PipelineId::Count ||
      color_format == SDL_GPU_TEXTUREFORMAT_INVALID) {
    return {};
  }

  const PipelineLayoutSpec spec = getLayoutSpec(id);
  const LoadedShaderProgram *prog = getOrLoadShaders(spec.shader_id);
  if (prog == nullptr || !prog->isValid()) {
    return {};
  }

  SDL_GPUColorTargetDescription color_target{};
  color_target.format = color_format;
  color_target.blend_state = makeBlendState(spec.blend);

  SDL_GPUGraphicsPipelineCreateInfo info{};
  info.vertex_shader = prog->vertex.get();
  info.fragment_shader = prog->fragment.get();

  info.vertex_input_state.vertex_buffer_descriptions =
      spec.vertex_buffers.data();
  info.vertex_input_state.num_vertex_buffers =
      static_cast<Uint32>(spec.vertex_buffers.size());
  info.vertex_input_state.vertex_attributes = spec.vertex_attributes.data();
  info.vertex_input_state.num_vertex_attributes =
      static_cast<Uint32>(spec.vertex_attributes.size());

  info.primitive_type = spec.primitive_type;

  info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
  info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
  info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
  info.rasterizer_state.enable_depth_bias = false;
  info.rasterizer_state.enable_depth_clip = true;

  info.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
  info.multisample_state.sample_mask = 0;
  info.multisample_state.enable_mask = false;
  info.multisample_state.enable_alpha_to_coverage = false;

  info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_ALWAYS;
  info.depth_stencil_state.back_stencil_state = {
      SDL_GPU_STENCILOP_KEEP, SDL_GPU_STENCILOP_KEEP, SDL_GPU_STENCILOP_KEEP,
      SDL_GPU_COMPAREOP_ALWAYS};
  info.depth_stencil_state.front_stencil_state = {
      SDL_GPU_STENCILOP_KEEP, SDL_GPU_STENCILOP_KEEP, SDL_GPU_STENCILOP_KEEP,
      SDL_GPU_COMPAREOP_ALWAYS};
  info.depth_stencil_state.enable_depth_test = false;
  info.depth_stencil_state.enable_depth_write = false;
  info.depth_stencil_state.enable_stencil_test = false;

  info.target_info.color_target_descriptions = &color_target;
  info.target_info.num_color_targets = 1u;
  info.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_INVALID;
  info.target_info.has_depth_stencil_target = false;

  GpuGraphicsPipeline pipeline(device_,
                               SDL_CreateGPUGraphicsPipeline(device_, &info));
  if (!pipeline) {
    spdlog::error("GpuPipelineCache: SDL_CreateGPUGraphicsPipeline failed "
                  "(id={}, format={}): {}",
                  static_cast<int>(id), static_cast<int>(color_format),
                  SDL_GetError());
  }
  return pipeline;
}

SDL_GPUGraphicsPipeline *
GpuPipelineCache::getOrCreate(PipelineId id,
                              SDL_GPUTextureFormat color_format) {
  if (device_ == nullptr || id >= PipelineId::Count ||
      color_format == SDL_GPU_TEXTUREFORMAT_INVALID) {
    return nullptr;
  }

  const PipelineKey key{id, color_format};
  if (auto it = pipelines_.find(key); it != pipelines_.end()) {
    return it->second.get();
  }

  GpuGraphicsPipeline created = createPipeline(id, color_format);
  if (!created) {
    return nullptr;
  }
  SDL_GPUGraphicsPipeline *raw = created.get();
  pipelines_.emplace(key, std::move(created));
  return raw;
}

SDL_GPUComputePipeline *
GpuPipelineCache::getOrCreateCompute(ComputeShaderId id) {
  const size_t idx = static_cast<size_t>(id);
  if (device_ == nullptr || idx >= compute_pipelines_.size()) {
    return nullptr;
  }
  if (!compute_pipelines_[idx].isValid()) {
    compute_pipelines_[idx] =
        GpuShaderLoader::loadComputePipeline(device_, id, shader_directory_);
  }
  return compute_pipelines_[idx].get();
}

bool GpuPipelineCache::prewarmAll(SDL_GPUTextureFormat color_format) {
  if (device_ == nullptr || color_format == SDL_GPU_TEXTUREFORMAT_INVALID) {
    return false;
  }
  for (uint8_t i = 0; i < static_cast<uint8_t>(PipelineId::Count); ++i) {
    if (getOrCreate(static_cast<PipelineId>(i), color_format) == nullptr) {
      return false;
    }
  }
  return true;
}

} // namespace MapEditor::Rendering
