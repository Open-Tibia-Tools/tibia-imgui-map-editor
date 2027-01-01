#include "Rendering/Backend/SpriteBatch.h"

#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuPipelineCache.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Rendering/Resources/SpriteAtlasLUT.h"
#include <SDL3/SDL_error.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor::Rendering {

namespace {

struct OverlayUniformFields {
  int32_t show_technical_items = 1;
  int32_t show_invalid_tiles = 1;
  int32_t show_invalid_zones = 1;
  int32_t show_houses = 0;
  int32_t ext_house_shader = 1;
  uint32_t current_house_id = 0;
  int32_t show_blocking = 0;
  int32_t ext_pathing_shader = 1;
  int32_t show_towns = 0;
  std::array<int32_t, 3> _pad0{};
};
static_assert(sizeof(OverlayUniformFields) == 48);

[[nodiscard]] constexpr OverlayUniformFields
packOverlayUniformFields(const RenderOverlayUniforms &overlays) noexcept {
  return OverlayUniformFields{
      .show_technical_items = overlays.show_technical_items ? 1 : 0,
      .show_invalid_tiles = overlays.show_invalid_tiles ? 1 : 0,
      .show_invalid_zones = overlays.show_invalid_zones ? 1 : 0,
      .show_houses = overlays.show_houses ? 1 : 0,
      .ext_house_shader = overlays.ext_house_shader ? 1 : 0,
      .current_house_id = overlays.current_house_id,
      .show_blocking = overlays.show_blocking ? 1 : 0,
      .ext_pathing_shader = overlays.ext_pathing_shader ? 1 : 0,
      .show_towns = overlays.show_towns ? 1 : 0,
      ._pad0 = {},
  };
}

struct SpriteBatchVSUniforms {
  glm::mat4 mvp{1.0f};
};
static_assert(sizeof(SpriteBatchVSUniforms) == 64);

struct SpriteBatchFSUniforms {
  glm::vec4 global_tint{1.0f};
  OverlayUniformFields overlays{};
};
static_assert(sizeof(glm::vec4) == 16);
static_assert(sizeof(SpriteBatchFSUniforms) == 64);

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
  OverlayUniformFields overlays{};
};
static_assert(sizeof(TileBatchFSUniforms) == 80);

} // namespace

SpriteBatch::SpriteBatch() {
  pending_sprites_.reserve(INITIAL_CPU_CAPACITY);
  segment_sprites_.reserve(INITIAL_CPU_CAPACITY);
  segments_.reserve(64u);
}

SpriteBatch::~SpriteBatch() { shutdown(); }

SpriteBatch::SpriteBatch(SpriteBatch &&other) noexcept
    : overlay_uniforms_(other.overlay_uniforms_),
      device_(std::exchange(other.device_, nullptr)),
      pipelines_(std::exchange(other.pipelines_, nullptr)),
      staging_(std::exchange(other.staging_, nullptr)),
      quad_vb_(std::move(other.quad_vb_)),
      quad_ib_(std::move(other.quad_ib_)),
      instance_buffer_(std::move(other.instance_buffer_)),
      instance_buffer_bytes_(std::exchange(other.instance_buffer_bytes_, 0u)),
      prepared_instance_count_(
          std::exchange(other.prepared_instance_count_, 0u)),
      prepared_segment_total_instances_(
          std::exchange(other.prepared_segment_total_instances_, 0u)),
      pending_sprites_(std::move(other.pending_sprites_)),
      segment_sprites_(std::move(other.segment_sprites_)),
      segments_(std::move(other.segments_)),
      projection_(other.projection_), floor_offset_(other.floor_offset_),
      global_tint_(other.global_tint_),
      alpha_mode_(other.alpha_mode_), mode_(other.mode_),
      in_batch_(std::exchange(other.in_batch_, false)),
      in_segment_(std::exchange(other.in_segment_, false)),
      sprite_count_(std::exchange(other.sprite_count_, 0)),
      frame_draw_call_count_(std::exchange(other.frame_draw_call_count_, 0)) {}

SpriteBatch &SpriteBatch::operator=(SpriteBatch &&other) noexcept {
  if (this != &other) {
    shutdown();
    overlay_uniforms_ = other.overlay_uniforms_;
    device_ = std::exchange(other.device_, nullptr);
    pipelines_ = std::exchange(other.pipelines_, nullptr);
    staging_ = std::exchange(other.staging_, nullptr);
    quad_vb_ = std::move(other.quad_vb_);
    quad_ib_ = std::move(other.quad_ib_);
    instance_buffer_ = std::move(other.instance_buffer_);
    instance_buffer_bytes_ = std::exchange(other.instance_buffer_bytes_, 0u);
    prepared_instance_count_ =
        std::exchange(other.prepared_instance_count_, 0u);
    prepared_segment_total_instances_ =
        std::exchange(other.prepared_segment_total_instances_, 0u);
    pending_sprites_ = std::move(other.pending_sprites_);
    segment_sprites_ = std::move(other.segment_sprites_);
    segments_ = std::move(other.segments_);
    projection_ = other.projection_;
    floor_offset_ = other.floor_offset_;
    global_tint_ = other.global_tint_;
    alpha_mode_ = other.alpha_mode_;
    mode_ = other.mode_;
    in_batch_ = std::exchange(other.in_batch_, false);
    in_segment_ = std::exchange(other.in_segment_, false);
    sprite_count_ = std::exchange(other.sprite_count_, 0);
    frame_draw_call_count_ = std::exchange(other.frame_draw_call_count_, 0);
  }
  return *this;
}

bool SpriteBatch::initialize(GpuDevice &device, GpuPipelineCache &pipelines,
                             GpuStagingRing &staging) {
  shutdown();

  if (!device.isValid() || !pipelines.isInitialized() ||
      !staging.isInitialized()) {
    spdlog::error("SpriteBatch::initialize: invalid GPU dependencies");
    return false;
  }

  device_ = &device;
  pipelines_ = &pipelines;
  staging_ = &staging;

  static constexpr std::array<float, 16> kQuadVertices = {
      0.0f, 0.0f, 0.0f, 0.0f, // top-left
      1.0f, 0.0f, 1.0f, 0.0f, // top-right
      1.0f, 1.0f, 1.0f, 1.0f, // bottom-right
      0.0f, 1.0f, 0.0f, 1.0f, // bottom-left
  };
  static constexpr std::array<uint16_t, 6> kQuadIndices = {0u, 1u, 2u,
                                                           2u, 3u, 0u};

  SDL_GPUBufferCreateInfo vb_info{};
  vb_info.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
  vb_info.size = static_cast<Uint32>(sizeof(kQuadVertices));
  quad_vb_.reset(device.handle(),
                 SDL_CreateGPUBuffer(device.handle(), &vb_info));
  if (!quad_vb_) {
    spdlog::error("SpriteBatch: failed to create quad VB: {}", SDL_GetError());
    shutdown();
    return false;
  }

  SDL_GPUBufferCreateInfo ib_info{};
  ib_info.usage = SDL_GPU_BUFFERUSAGE_INDEX;
  ib_info.size = static_cast<Uint32>(sizeof(kQuadIndices));
  quad_ib_.reset(device.handle(),
                 SDL_CreateGPUBuffer(device.handle(), &ib_info));
  if (!quad_ib_) {
    spdlog::error("SpriteBatch: failed to create quad IB: {}", SDL_GetError());
    shutdown();
    return false;
  }

  if (!device.uploadBufferImmediate(
          quad_vb_.get(), kQuadVertices.data(),
          static_cast<uint32_t>(sizeof(kQuadVertices))) ||
      !device.uploadBufferImmediate(
          quad_ib_.get(), kQuadIndices.data(),
          static_cast<uint32_t>(sizeof(kQuadIndices)))) {
    spdlog::error("SpriteBatch: failed to upload unit quad geometry");
    shutdown();
    return false;
  }

  if (!ensureInstanceBufferCapacity(INITIAL_INSTANCE_BUFFER_BYTES)) {
    shutdown();
    return false;
  }

  spdlog::info("SpriteBatch initialized ({} MiB VRAM instance buffer, {} MiB "
               "CPU reserve)",
               instance_buffer_bytes_ / (1024u * 1024u),
               (pending_sprites_.capacity() * sizeof(SpriteInstance)) /
                   (1024u * 1024u));
  return true;
}

void SpriteBatch::shutdown() noexcept {
  instance_buffer_.reset();
  quad_ib_.reset();
  quad_vb_.reset();
  instance_buffer_bytes_ = 0u;
  prepared_instance_count_ = 0u;
  prepared_segment_total_instances_ = 0u;
  pending_sprites_.clear();
  segment_sprites_.clear();
  segments_.clear();
  device_ = nullptr;
  pipelines_ = nullptr;
  staging_ = nullptr;
  in_batch_ = false;
  in_segment_ = false;
}

bool SpriteBatch::ensureInstanceBufferCapacity(uint32_t needed_bytes) {
  if (device_ == nullptr || !device_->isValid()) {
    return false;
  }
  if (instance_buffer_.isValid() && needed_bytes <= instance_buffer_bytes_) {
    return true;
  }

  const uint32_t new_bytes =
      std::max(needed_bytes,
               std::max(INITIAL_INSTANCE_BUFFER_BYTES,
                        instance_buffer_bytes_ * 2u));

  SDL_GPUBufferCreateInfo inst_info{};
  inst_info.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
  inst_info.size = new_bytes;

  GpuBuffer created(device_->handle(),
                    SDL_CreateGPUBuffer(device_->handle(), &inst_info));
  if (!created) {
    spdlog::error("SpriteBatch: failed to create {} byte instance buffer: {}",
                  new_bytes, SDL_GetError());
    return false;
  }

  instance_buffer_ = std::move(created);
  instance_buffer_bytes_ = new_bytes;
  return true;
}

void SpriteBatch::begin(const glm::mat4 &projection,
                        AlphaBlendMode alpha_mode) {
  projection_ = projection;
  floor_offset_ = glm::vec2(0.0f, 0.0f);
  global_tint_ = glm::vec4(1.0f, 1.0f, 1.0f, 1.0f);
  alpha_mode_ = alpha_mode;
  mode_ = BatchMode::Sprites;
  pending_sprites_.clear();
  prepared_instance_count_ = 0u;
  in_batch_ = true;
  in_segment_ = false;
  sprite_count_ = 0;
}

void SpriteBatch::beginTiles(const glm::mat4 &projection,
                             const glm::vec2 &floor_offset,
                             AlphaBlendMode alpha_mode) {
  projection_ = projection;
  floor_offset_ = floor_offset;
  global_tint_ = glm::vec4(1.0f, 1.0f, 1.0f, 1.0f);
  alpha_mode_ = alpha_mode;
  mode_ = BatchMode::Tiles;
  in_batch_ = true;
  sprite_count_ = 0;
}

void SpriteBatch::resetFrameSegments() noexcept {
  segments_.clear();
  segment_sprites_.clear();
  in_segment_ = false;
  prepared_segment_total_instances_ = 0u;
}

void SpriteBatch::beginSegment(const glm::mat4 &projection,
                               AlphaBlendMode alpha_mode) {
  if (in_segment_) {
    (void)endSegment();
  }
  in_batch_ = false;
  in_segment_ = true;
  mode_ = BatchMode::Sprites;
  global_tint_ = glm::vec4(1.0f, 1.0f, 1.0f, 1.0f);

  SpriteSegment &seg = segments_.emplace_back();
  seg.projection = projection;
  seg.global_tint = global_tint_;
  seg.overlay_uniforms = overlay_uniforms_;
  seg.alpha_mode = alpha_mode;
  seg.first_instance = static_cast<uint32_t>(segment_sprites_.size());
  seg.instance_count = 0u;
}

uint32_t SpriteBatch::endSegment() {
  if (!in_segment_ || segments_.empty()) {
    in_segment_ = false;
    return UINT32_MAX;
  }
  const uint32_t seg_id = static_cast<uint32_t>(segments_.size() - 1u);
  SpriteSegment &seg = segments_[seg_id];
  seg.instance_count =
      static_cast<uint32_t>(segment_sprites_.size()) - seg.first_instance;
  in_segment_ = false;
  return seg_id;
}

void SpriteBatch::setGlobalTint(float r, float g, float b, float a) {
  global_tint_ = glm::vec4(r, g, b, a);
  if (in_segment_ && !segments_.empty()) {
    segments_.back().global_tint = global_tint_;
  }
}

void SpriteBatch::draw(float x, float y, float w, float h,
                       const AtlasRegion &region) {
  draw(x, y, w, h, region, 1.0f, 1.0f, 1.0f, 1.0f);
}

void SpriteBatch::draw(float x, float y, float w, float h,
                       const AtlasRegion &region, float r, float g, float b,
                       float a, uint32_t flags, uint32_t house_id) {
  if (!in_segment_ && !in_batch_) {
    spdlog::warn("SpriteBatch::draw called outside begin");
    return;
  }

  std::vector<SpriteInstance> &target =
      in_segment_ ? segment_sprites_ : pending_sprites_;
  SpriteInstance &inst = target.emplace_back();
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

uint32_t SpriteBatch::uploadInstances(
    SDL_GPUCopyPass *copy_pass,
    const std::vector<SpriteInstance> &instances) {
  if (instances.empty() || !isInitialized()) {
    return 0u;
  }

  const uint64_t needed_bytes_64 =
      static_cast<uint64_t>(instances.size()) * sizeof(SpriteInstance);
  if (needed_bytes_64 == 0u || needed_bytes_64 > UINT32_MAX) {
    return 0u;
  }
  const uint32_t needed_bytes = static_cast<uint32_t>(needed_bytes_64);

  if (!ensureInstanceBufferCapacity(needed_bytes)) {
    return 0u;
  }

  const auto alloc = staging_->allocate(needed_bytes, 16u);
  if (!alloc.isValid()) {
    spdlog::error("SpriteBatch::uploadInstances: allocate({}) failed",
                  needed_bytes);
    return 0u;
  }
  std::memcpy(alloc.cpu_ptr, instances.data(), needed_bytes);
  staging_->unmapAll();

  SDL_GPUCommandBuffer *standalone_cmd = nullptr;
  SDL_GPUCopyPass *active_pass = copy_pass;
  if (active_pass == nullptr) {
    standalone_cmd = SDL_AcquireGPUCommandBuffer(device_->handle());
    if (standalone_cmd == nullptr) {
      spdlog::error("SpriteBatch::uploadInstances: SDL_AcquireGPUCommandBuffer "
                    "failed: {}",
                    SDL_GetError());
      return 0u;
    }
    active_pass = SDL_BeginGPUCopyPass(standalone_cmd);
    if (active_pass == nullptr) {
      SDL_CancelGPUCommandBuffer(standalone_cmd);
      return 0u;
    }
  }

  SDL_GPUTransferBufferLocation src{alloc.transfer_buffer, alloc.offset};
  SDL_GPUBufferRegion dst{instance_buffer_.get(), 0u, needed_bytes};
  SDL_UploadToGPUBuffer(active_pass, &src, &dst, true);

  if (standalone_cmd != nullptr) {
    SDL_EndGPUCopyPass(active_pass);
    if (!SDL_SubmitGPUCommandBuffer(standalone_cmd)) {
      spdlog::error("SpriteBatch::uploadInstances: SDL_SubmitGPUCommandBuffer "
                    "failed: {}",
                    SDL_GetError());
      return 0u;
    }
  }

  return static_cast<uint32_t>(instances.size());
}

void SpriteBatch::prepare(SDL_GPUCopyPass *copy_pass) {
  in_batch_ = false;
  prepared_instance_count_ = uploadInstances(copy_pass, pending_sprites_);
  pending_sprites_.clear();
}

void SpriteBatch::prepareAllSegments(SDL_GPUCopyPass *copy_pass) {
  if (in_segment_) {
    (void)endSegment();
  }
  prepared_segment_total_instances_ =
      uploadInstances(copy_pass, segment_sprites_);
  segment_sprites_.clear();
}

void SpriteBatch::recordSlice(
    SDL_GPUCommandBuffer *cmd, SDL_GPURenderPass *render_pass,
    const AtlasManager &atlas, SDL_GPUTextureFormat target_format,
    const glm::mat4 &projection, const glm::vec4 &tint,
    const RenderOverlayUniforms &overlays, AlphaBlendMode alpha_mode,
    uint32_t first_instance, uint32_t instance_count) {
  if (instance_count == 0u || !isInitialized() || cmd == nullptr ||
      render_pass == nullptr || atlas.getTexture() == nullptr ||
      target_format == SDL_GPU_TEXTUREFORMAT_INVALID) {
    return;
  }

  const PipelineId pso_id = (alpha_mode == AlphaBlendMode::Accumulate)
                                ? PipelineId::SpriteBatchAccumulate
                                : PipelineId::SpriteBatchPreserveDest;
  SDL_GPUGraphicsPipeline *pso = pipelines_->getOrCreate(pso_id, target_format);
  if (pso == nullptr) {
    return;
  }

  SDL_BindGPUGraphicsPipeline(render_pass, pso);

  const SpriteBatchVSUniforms vs_ubo{.mvp = projection};
  SDL_PushGPUVertexUniformData(cmd, 0u, &vs_ubo, sizeof(vs_ubo));

  const SpriteBatchFSUniforms fs_ubo{
      .global_tint = tint,
      .overlays = packOverlayUniformFields(overlays),
  };
  SDL_PushGPUFragmentUniformData(cmd, 0u, &fs_ubo, sizeof(fs_ubo));

  const SDL_GPUTextureSamplerBinding tex_binding{
      .texture = atlas.getTexture(),
      .sampler = device_->atlasMipClamp(),
  };
  SDL_BindGPUFragmentSamplers(render_pass, 0u, &tex_binding, 1u);

  const uint32_t instance_byte_offset =
      first_instance * static_cast<uint32_t>(sizeof(SpriteInstance));
  const std::array<SDL_GPUBufferBinding, 2> vertex_bindings = {{
      {.buffer = quad_vb_.get(), .offset = 0u},
      {.buffer = instance_buffer_.get(), .offset = instance_byte_offset},
  }};
  SDL_BindGPUVertexBuffers(render_pass, 0u, vertex_bindings.data(),
                           static_cast<Uint32>(vertex_bindings.size()));

  const SDL_GPUBufferBinding index_binding{quad_ib_.get(), 0u};
  SDL_BindGPUIndexBuffer(render_pass, &index_binding,
                         SDL_GPU_INDEXELEMENTSIZE_16BIT);

  SDL_DrawGPUIndexedPrimitives(render_pass, 6u, instance_count, 0u, 0, 0u);
  recordDrawStats(1u, instance_count);
}

void SpriteBatch::record(SDL_GPUCommandBuffer *cmd,
                         SDL_GPURenderPass *render_pass,
                         const AtlasManager &atlas,
                         SDL_GPUTextureFormat target_format) {
  const uint32_t count = prepared_instance_count_;
  prepared_instance_count_ = 0u;
  if (count == 0u) {
    return;
  }
  recordSlice(cmd, render_pass, atlas, target_format, projection_, global_tint_,
              overlay_uniforms_, alpha_mode_, 0u, count);
}

void SpriteBatch::recordSegment(uint32_t seg_id, SDL_GPUCommandBuffer *cmd,
                                SDL_GPURenderPass *render_pass,
                                const AtlasManager &atlas,
                                SDL_GPUTextureFormat target_format) {
  if (seg_id >= segments_.size() || prepared_segment_total_instances_ == 0u) {
    return;
  }
  const SpriteSegment &seg = segments_[seg_id];
  if (seg.instance_count == 0u ||
      seg.first_instance + seg.instance_count >
          prepared_segment_total_instances_) {
    return;
  }
  recordSlice(cmd, render_pass, atlas, target_format, seg.projection,
              seg.global_tint, seg.overlay_uniforms, seg.alpha_mode,
              seg.first_instance, seg.instance_count);
}

void SpriteBatch::pushTileFragmentUniforms(
    SDL_GPUCommandBuffer *cmd) const noexcept {
  if (cmd == nullptr) {
    return;
  }
  const TileBatchFSUniforms fs_ubo{
      .global_tint = global_tint_,
      .placeholder_color = glm::vec4(0.0f),
      .overlays = packOverlayUniformFields(overlay_uniforms_),
  };
  SDL_PushGPUFragmentUniformData(cmd, 0u, &fs_ubo, sizeof(fs_ubo));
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

  const PipelineId pso_id = (alpha_mode_ == AlphaBlendMode::Accumulate)
                                ? PipelineId::TileBatchAccumulate
                                : PipelineId::TileBatchPreserveDest;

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
      .sampler = device_->atlasMipClamp(),
  };
  SDL_BindGPUFragmentSamplers(render_pass, 0u, &tex_binding, 1u);

  const SDL_GPUBufferBinding quad_vb_binding{quad_vb_.get(), 0u};
  SDL_BindGPUVertexBuffers(render_pass, 0u, &quad_vb_binding, 1u);

  const SDL_GPUBufferBinding quad_ib_binding{quad_ib_.get(), 0u};
  SDL_BindGPUIndexBuffer(render_pass, &quad_ib_binding,
                         SDL_GPU_INDEXELEMENTSIZE_16BIT);
}

} // namespace MapEditor::Rendering
