#include "Rendering/Backend/MultiDrawIndirectRenderer.h"

#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuStagingRing.h"
#include <SDL3/SDL_error.h>
#include <algorithm>
#include <cstring>
#include <spdlog/spdlog.h>

namespace MapEditor::Rendering {

MultiDrawIndirectRenderer::MultiDrawIndirectRenderer() { ranges_.reserve(64u); }

MultiDrawIndirectRenderer::~MultiDrawIndirectRenderer() { shutdown(); }

bool MultiDrawIndirectRenderer::initialize(GpuDevice &device) {
  indirect_buffer_.reset();
  indirect_buffer_bytes_ = 0u;
  indirect_prepared_ = false;
  device_ = nullptr;
  if (!device.isValid()) {
    return false;
  }
  device_ = &device;
  ranges_.reserve(MAX_COMMANDS);
  indirect_cmds_scratch_.reserve(MAX_COMMANDS);
  constexpr uint32_t kInitialBytes = static_cast<uint32_t>(
      MAX_COMMANDS * sizeof(SDL_GPUIndexedIndirectDrawCommand));
  if (!ensureIndirectBufferCapacity(kInitialBytes)) {
    shutdown();
    return false;
  }
  return true;
}

void MultiDrawIndirectRenderer::shutdown() noexcept {
  indirect_buffer_.reset();
  indirect_buffer_bytes_ = 0u;
  indirect_prepared_ = false;
  device_ = nullptr;
  ranges_.clear();
  indirect_cmds_scratch_.clear();
}

bool MultiDrawIndirectRenderer::ensureIndirectBufferCapacity(
    uint32_t needed_bytes) {
  if (device_ == nullptr || !device_->isValid() || needed_bytes == 0u) {
    return false;
  }
  if (indirect_buffer_.isValid() && needed_bytes <= indirect_buffer_bytes_) {
    return true;
  }

  constexpr uint32_t kMinBytes = static_cast<uint32_t>(
      MAX_COMMANDS * sizeof(SDL_GPUIndexedIndirectDrawCommand));
  const uint32_t alloc_bytes = std::max(
      needed_bytes, std::max(kMinBytes, indirect_buffer_bytes_ * 2u));

  SDL_GPUBufferCreateInfo info{};
  info.usage = SDL_GPU_BUFFERUSAGE_INDIRECT;
  info.size = alloc_bytes;

  GpuBuffer created(device_->handle(),
                    SDL_CreateGPUBuffer(device_->handle(), &info));
  if (!created) {
    spdlog::error(
        "MultiDrawIndirectRenderer: SDL_CreateGPUBuffer(INDIRECT, {}) failed: "
        "{}",
        alloc_bytes, SDL_GetError());
    return false;
  }

  indirect_buffer_ = std::move(created);
  indirect_buffer_bytes_ = alloc_bytes;
  return true;
}

void MultiDrawIndirectRenderer::clear() noexcept {
  ranges_.clear();
  indirect_cmds_scratch_.clear();
  indirect_prepared_ = false;
}

void MultiDrawIndirectRenderer::addDrawRange(uint32_t base_instance,
                                             uint32_t instance_count) {
  if (instance_count == 0u) {
    return;
  }
  ranges_.push_back(DrawRange{base_instance, instance_count});
}

bool MultiDrawIndirectRenderer::prepareIndirectDraws(SDL_GPUCopyPass *copy_pass,
                                                     GpuStagingRing *staging) {
  indirect_prepared_ = false;
  if (ranges_.empty()) {
    return true;
  }
  if (copy_pass == nullptr || device_ == nullptr || !device_->isValid()) {
    return false;
  }

  const uint64_t bytes_64 =
      static_cast<uint64_t>(ranges_.size()) *
      sizeof(SDL_GPUIndexedIndirectDrawCommand);
  if (bytes_64 == 0u || bytes_64 > UINT32_MAX) {
    return false;
  }
  const uint32_t needed_bytes = static_cast<uint32_t>(bytes_64);
  if (!ensureIndirectBufferCapacity(needed_bytes)) {
    return false;
  }

  indirect_cmds_scratch_.resize(ranges_.size());
  for (size_t i = 0; i < ranges_.size(); ++i) {
    indirect_cmds_scratch_[i] = SDL_GPUIndexedIndirectDrawCommand{
        .num_indices = 6u,
        .num_instances = ranges_[i].instance_count,
        .first_index = 0u,
        .vertex_offset = 0,
        .first_instance = ranges_[i].base_instance,
    };
  }

  SDL_GPUTransferBuffer *transfer_buf = nullptr;
  uint32_t transfer_offset = 0u;
  GpuTransferBuffer owned_transfer;

  if (staging != nullptr && staging->isInitialized()) {
    const auto alloc = staging->allocate(needed_bytes, 16u);
    if (!alloc.isValid()) {
      return false;
    }
    std::memcpy(alloc.cpu_ptr, indirect_cmds_scratch_.data(), needed_bytes);
    staging->unmapAll();
    transfer_buf = alloc.transfer_buffer;
    transfer_offset = alloc.offset;
  } else {
    SDL_GPUTransferBufferCreateInfo tb_info{};
    tb_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tb_info.size = needed_bytes;
    owned_transfer.reset(
        device_->handle(),
        SDL_CreateGPUTransferBuffer(device_->handle(), &tb_info));
    if (!owned_transfer) {
      return false;
    }
    void *mapped =
        SDL_MapGPUTransferBuffer(device_->handle(), owned_transfer.get(), false);
    if (mapped == nullptr) {
      return false;
    }
    std::memcpy(mapped, indirect_cmds_scratch_.data(), needed_bytes);
    SDL_UnmapGPUTransferBuffer(device_->handle(), owned_transfer.get());
    transfer_buf = owned_transfer.get();
  }

  const SDL_GPUTransferBufferLocation src{transfer_buf, transfer_offset};
  const SDL_GPUBufferRegion dst{indirect_buffer_.get(), 0u, needed_bytes};
  SDL_UploadToGPUBuffer(copy_pass, &src, &dst, true);
  indirect_prepared_ = true;
  return true;
}

uint32_t MultiDrawIndirectRenderer::drawIndirect(
    SDL_GPURenderPass *render_pass, SDL_GPUBuffer *slab_buffer,
    uint32_t offset_cmds, uint32_t cmd_count) const noexcept {
  if (render_pass == nullptr || slab_buffer == nullptr || cmd_count == 0u) {
    return 0u;
  }

  const SDL_GPUBufferBinding instance_binding{slab_buffer, 0u};
  SDL_BindGPUVertexBuffers(render_pass, 1u, &instance_binding, 1u);

  if (indirect_prepared_ && indirect_buffer_.isValid() &&
      static_cast<size_t>(offset_cmds) + cmd_count <=
          indirect_cmds_scratch_.size()) {
    const uint32_t byte_offset =
        offset_cmds *
        static_cast<uint32_t>(sizeof(SDL_GPUIndexedIndirectDrawCommand));
    SDL_DrawGPUIndexedPrimitivesIndirect(render_pass, indirect_buffer_.get(),
                                         byte_offset, cmd_count);
    return 1u;
  }

  if (static_cast<size_t>(offset_cmds) + cmd_count <= ranges_.size()) {
    return drawBatches(
        render_pass, slab_buffer,
        std::span<const DrawRange>(ranges_.data() + offset_cmds, cmd_count));
  }
  return 0u;
}

uint32_t MultiDrawIndirectRenderer::getTotalInstances(
    uint32_t offset_cmds, uint32_t cmd_count) const noexcept {
  if (static_cast<size_t>(offset_cmds) + cmd_count > ranges_.size()) {
    return 0u;
  }
  uint32_t total = 0u;
  for (uint32_t i = 0u; i < cmd_count; ++i) {
    total += ranges_[static_cast<size_t>(offset_cmds) + i].instance_count;
  }
  return total;
}

uint32_t MultiDrawIndirectRenderer::drawBatches(
    SDL_GPURenderPass *render_pass, SDL_GPUBuffer *slab_buffer,
    std::span<const DrawRange> batches,
    uint32_t *out_instances) const noexcept {
  if (out_instances != nullptr) {
    *out_instances = 0u;
  }
  if (render_pass == nullptr || slab_buffer == nullptr || batches.empty()) {
    return 0u;
  }

  const SDL_GPUBufferBinding instance_binding{slab_buffer, 0u};
  SDL_BindGPUVertexBuffers(render_pass, 1u, &instance_binding, 1u);

  uint32_t draw_calls = 0u;
  uint32_t total_instances = 0u;
  for (const DrawRange &range : batches) {
    if (range.instance_count == 0u) {
      continue;
    }
    SDL_DrawGPUIndexedPrimitives(render_pass, 6u, range.instance_count, 0u, 0,
                                 range.base_instance);
    ++draw_calls;
    total_instances += range.instance_count;
  }

  if (out_instances != nullptr) {
    *out_instances = total_instances;
  }
  return draw_calls;
}

uint32_t MultiDrawIndirectRenderer::drawQueued(
    SDL_GPURenderPass *render_pass, SDL_GPUBuffer *slab_buffer,
    uint32_t *out_instances) noexcept {
  const uint32_t calls =
      drawBatches(render_pass, slab_buffer, ranges_, out_instances);
  clear();
  return calls;
}

} // namespace MapEditor::Rendering
