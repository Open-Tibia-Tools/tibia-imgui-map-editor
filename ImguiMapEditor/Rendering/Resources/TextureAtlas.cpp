#include "Rendering/Resources/TextureAtlas.h"

#include "Rendering/Core/GpuHandles.h"
#include "Rendering/Core/SpriteUploadStager.h"
#include <SDL3/SDL_error.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor::Rendering {

namespace {

void downsampleAlphaWeighted2x2(const uint8_t *src, int src_w, int src_h,
                               uint8_t *dst, int dst_w, int dst_h) noexcept {
  for (int dy = 0; dy < dst_h; ++dy) {
    const int sy0 = std::min(dy * 2, src_h - 1);
    const int sy1 = std::min(sy0 + 1, src_h - 1);
    for (int dx = 0; dx < dst_w; ++dx) {
      const int sx0 = std::min(dx * 2, src_w - 1);
      const int sx1 = std::min(sx0 + 1, src_w - 1);

      const uint8_t *p00 =
          src + (static_cast<size_t>(sy0) * static_cast<size_t>(src_w) +
                 static_cast<size_t>(sx0)) *
                    4u;
      const uint8_t *p10 =
          src + (static_cast<size_t>(sy0) * static_cast<size_t>(src_w) +
                 static_cast<size_t>(sx1)) *
                    4u;
      const uint8_t *p01 =
          src + (static_cast<size_t>(sy1) * static_cast<size_t>(src_w) +
                 static_cast<size_t>(sx0)) *
                    4u;
      const uint8_t *p11 =
          src + (static_cast<size_t>(sy1) * static_cast<size_t>(src_w) +
                 static_cast<size_t>(sx1)) *
                    4u;

      const uint32_t a0 = p00[3];
      const uint32_t a1 = p10[3];
      const uint32_t a2 = p01[3];
      const uint32_t a3 = p11[3];
      const uint32_t sum_a = a0 + a1 + a2 + a3;

      uint8_t *out =
          dst + (static_cast<size_t>(dy) * static_cast<size_t>(dst_w) +
                 static_cast<size_t>(dx)) *
                    4u;
      if (sum_a > 0u) {
        const uint32_t half_a = sum_a / 2u;
        out[0] = static_cast<uint8_t>(
            (p00[0] * a0 + p10[0] * a1 + p01[0] * a2 + p11[0] * a3 + half_a) /
            sum_a);
        out[1] = static_cast<uint8_t>(
            (p00[1] * a0 + p10[1] * a1 + p01[1] * a2 + p11[1] * a3 + half_a) /
            sum_a);
        out[2] = static_cast<uint8_t>(
            (p00[2] * a0 + p10[2] * a1 + p01[2] * a2 + p11[2] * a3 + half_a) /
            sum_a);
        out[3] = static_cast<uint8_t>((sum_a + 2u) / 4u);
      } else {
        out[0] = 0u;
        out[1] = 0u;
        out[2] = 0u;
        out[3] = 0u;
      }
    }
  }
}

} // namespace

TextureAtlas::~TextureAtlas() { shutdown(); }

TextureAtlas::TextureAtlas(TextureAtlas &&other) noexcept
    : device_(std::exchange(other.device_, nullptr)),
      texture_(std::move(other.texture_)),
      allocated_layers_(std::exchange(other.allocated_layers_, 0)),
      max_layers_(std::exchange(other.max_layers_, MAX_LAYERS)),
      version_(std::exchange(other.version_, 0)),
      shelf_allocator_(std::move(other.shelf_allocator_)),
      mip_scratch_(std::move(other.mip_scratch_)) {
  other.shelf_allocator_.reset(other.max_layers_);
}

TextureAtlas &TextureAtlas::operator=(TextureAtlas &&other) noexcept {
  if (this != &other) {
    shutdown();
    device_ = std::exchange(other.device_, nullptr);
    texture_ = std::move(other.texture_);
    allocated_layers_ = std::exchange(other.allocated_layers_, 0);
    max_layers_ = std::exchange(other.max_layers_, MAX_LAYERS);
    version_ = std::exchange(other.version_, 0);
    shelf_allocator_ = std::move(other.shelf_allocator_);
    mip_scratch_ = std::move(other.mip_scratch_);
    other.shelf_allocator_.reset(other.max_layers_);
  }
  return *this;
}

bool TextureAtlas::initialize(GpuDevice &device, int initial_layers) {
  if (isValid() && device_ == &device) {
    return true;
  }
  shutdown();

  if (!device.isValid()) {
    spdlog::error("TextureAtlas::initialize: invalid GpuDevice");
    return false;
  }

  max_layers_ = MAX_LAYERS;
  initial_layers = std::clamp(initial_layers, 1, max_layers_);

  if (!texture_.create2DArray(
          device.handle(), static_cast<uint32_t>(ATLAS_SIZE),
          static_cast<uint32_t>(ATLAS_SIZE),
          static_cast<uint32_t>(initial_layers),
          SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER,
          MIP_LEVELS)) {
    spdlog::error("TextureAtlas::initialize: failed to create {}x{}x{} 2D array",
                  ATLAS_SIZE, ATLAS_SIZE, initial_layers);
    return false;
  }

  device_ = &device;
  allocated_layers_ = initial_layers;
  shelf_allocator_.reset(max_layers_);
  ++version_;

  spdlog::info("TextureAtlas created: {}x{} x {} initial layers (max {})",
               ATLAS_SIZE, ATLAS_SIZE, initial_layers, max_layers_);
  return true;
}

void TextureAtlas::shutdown() noexcept {
  texture_.reset();
  device_ = nullptr;
  allocated_layers_ = 0;
  max_layers_ = MAX_LAYERS;
  shelf_allocator_.reset(max_layers_);
  mip_scratch_.clear();
}

std::array<TextureAtlas::MipLevelView, TextureAtlas::MIP_LEVELS>
TextureAtlas::generateMipChain(const uint8_t *mip0_rgba, int pixel_width,
                               int pixel_height) {
  std::array<MipLevelView, MIP_LEVELS> levels{};
  levels[0] = MipLevelView{
      .data = mip0_rgba,
      .width = pixel_width,
      .height = pixel_height,
  };

  std::array<size_t, MIP_LEVELS> offsets{};
  size_t total_scratch = 0u;
  for (uint32_t mip = 1u; mip < MIP_LEVELS; ++mip) {
    const int w = std::max(1, levels[mip - 1u].width >> 1);
    const int h = std::max(1, levels[mip - 1u].height >> 1);
    levels[mip].width = w;
    levels[mip].height = h;
    offsets[mip] = total_scratch;
    total_scratch +=
        static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
  }

  if (mip_scratch_.size() < total_scratch) {
    mip_scratch_.resize(total_scratch);
  }

  for (uint32_t mip = 1u; mip < MIP_LEVELS; ++mip) {
    uint8_t *dst = mip_scratch_.data() + offsets[mip];
    const MipLevelView &prev = levels[mip - 1u];
    downsampleAlphaWeighted2x2(prev.data, prev.width, prev.height, dst,
                               levels[mip].width, levels[mip].height);
    levels[mip].data = dst;
  }

  return levels;
}

bool TextureAtlas::expandTextureStorage(int new_allocated,
                                        SDL_GPUCopyPass *copy_pass) {
  if (!isValid() || new_allocated <= allocated_layers_) {
    return false;
  }

  GpuTexture new_texture;
  if (!new_texture.create2DArray(
          device_->handle(), static_cast<uint32_t>(ATLAS_SIZE),
          static_cast<uint32_t>(ATLAS_SIZE),
          static_cast<uint32_t>(new_allocated),
          SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER,
          MIP_LEVELS)) {
    spdlog::error("TextureAtlas: failed to allocate expanded {}x{}x{} array",
                  ATLAS_SIZE, ATLAS_SIZE, new_allocated);
    return false;
  }

  SDL_GPUCommandBuffer *standalone_cmd = nullptr;
  SDL_GPUCopyPass *active_pass = copy_pass;
  if (active_pass == nullptr) {
    standalone_cmd = SDL_AcquireGPUCommandBuffer(device_->handle());
    if (standalone_cmd == nullptr) {
      spdlog::error("TextureAtlas: SDL_AcquireGPUCommandBuffer failed: {}",
                    SDL_GetError());
      return false;
    }
    active_pass = SDL_BeginGPUCopyPass(standalone_cmd);
    if (active_pass == nullptr) {
      spdlog::error("TextureAtlas: SDL_BeginGPUCopyPass failed: {}",
                    SDL_GetError());
      SDL_CancelGPUCommandBuffer(standalone_cmd);
      return false;
    }
  }

  for (int layer = 0; layer < allocated_layers_; ++layer) {
    for (uint32_t mip = 0u; mip < MIP_LEVELS; ++mip) {
      const Uint32 dim = static_cast<Uint32>(ATLAS_SIZE >> mip);
      SDL_GPUTextureLocation src_loc{};
      src_loc.texture = texture_.handle();
      src_loc.mip_level = mip;
      src_loc.layer = static_cast<Uint32>(layer);

      SDL_GPUTextureLocation dst_loc{};
      dst_loc.texture = new_texture.handle();
      dst_loc.mip_level = mip;
      dst_loc.layer = static_cast<Uint32>(layer);

      SDL_CopyGPUTextureToTexture(active_pass, &src_loc, &dst_loc, dim, dim, 1u,
                                  false);
    }
  }

  if (standalone_cmd != nullptr) {
    SDL_EndGPUCopyPass(active_pass);
    if (!SDL_SubmitGPUCommandBuffer(standalone_cmd)) {
      spdlog::error("TextureAtlas: SDL_SubmitGPUCommandBuffer failed during "
                    "expansion: {}",
                    SDL_GetError());
      return false;
    }
  }

  const int old_layers = allocated_layers_;
  texture_ = std::move(new_texture);
  allocated_layers_ = new_allocated;
  ++version_;

  spdlog::warn("TextureAtlas: Expanded {} -> {} layers (version={})",
               old_layers, new_allocated, version_);
  return true;
}

int TextureAtlas::addLayer(AtlasShelfAllocator::LayerRole role,
                           SDL_GPUCopyPass *copy_pass) {
  const int current_layers = shelf_allocator_.layerCount();
  if (current_layers >= max_layers_) {
    spdlog::error("TextureAtlas: Max layers ({}) reached", max_layers_);
    return -1;
  }

  if (current_layers >= allocated_layers_) {
    const int new_allocated = std::min(allocated_layers_ * 2, max_layers_);
    if (new_allocated <= allocated_layers_) {
      spdlog::error("TextureAtlas: Cannot expand beyond max layers ({})",
                    max_layers_);
      return -1;
    }
    if (!expandTextureStorage(new_allocated, copy_pass)) {
      return -1;
    }
  }

  const std::optional<int> new_layer = shelf_allocator_.addLayer(role);
  if (!new_layer.has_value()) {
    return -1;
  }

  spdlog::debug(
      "TextureAtlas::addLayer complete - layer={}, active_layers={}, allocated={}",
      *new_layer, shelf_allocator_.layerCount(), allocated_layers_);
  return *new_layer;
}

std::optional<AtlasShelfAllocator::Placement>
TextureAtlas::allocateSlot(int pixel_width, int pixel_height,
                           SDL_GPUCopyPass *copy_pass,
                           SpriteUploadStager *stager) {
  int slot_width = 0;
  int slot_height = 0;
  if (!AtlasShelfAllocator::validateDimensions(pixel_width, pixel_height,
                                                 slot_width, slot_height)) {
    spdlog::error("TextureAtlas: unsupported sprite dimensions {}x{}",
                  pixel_width, pixel_height);
    return std::nullopt;
  }

  auto placement =
      shelf_allocator_.tryAllocateExisting(slot_width, slot_height);
  if (placement.has_value()) {
    return placement;
  }

  const auto role = (slot_width == 1 && slot_height == 1)
                        ? AtlasShelfAllocator::LayerRole::Uniform1x1
                        : AtlasShelfAllocator::LayerRole::MultiCellShelf;

  // Flush any pending staged uploads targeting the current texture before
  // expanding and replacing the SDL_GPUTexture handle.
  if (stager != nullptr && stager->pendingCount() > 0 &&
      shelf_allocator_.layerCount() >= allocated_layers_) {
    if (copy_pass != nullptr) {
      stager->flush(copy_pass);
    } else {
      SDL_GPUCommandBuffer *cmd =
          SDL_AcquireGPUCommandBuffer(device_->handle());
      if (cmd == nullptr) {
        spdlog::error("TextureAtlas: SDL_AcquireGPUCommandBuffer failed: {}",
                      SDL_GetError());
        return std::nullopt;
      }
      SDL_GPUCopyPass *pass = SDL_BeginGPUCopyPass(cmd);
      if (pass == nullptr) {
        SDL_CancelGPUCommandBuffer(cmd);
        return std::nullopt;
      }
      stager->flush(pass);
      SDL_EndGPUCopyPass(pass);
      if (!SDL_SubmitGPUCommandBuffer(cmd)) {
        spdlog::error("TextureAtlas: pre-expansion stager flush submit failed: "
                      "{}",
                      SDL_GetError());
        return std::nullopt;
      }
    }
    if (!stager->beginBatch(true)) {
      spdlog::error("TextureAtlas: failed to restart SpriteUploadStager batch");
      return std::nullopt;
    }
  }

  const int new_layer = addLayer(role, copy_pass);
  if (new_layer < 0) {
    return std::nullopt;
  }
  return shelf_allocator_.allocateInNewLayer(new_layer, slot_width,
                                             slot_height);
}

bool TextureAtlas::uploadRegion(int pixel_x, int pixel_y, int layer,
                                int pixel_width, int pixel_height,
                                const uint8_t *rgba_data,
                                SDL_GPUCopyPass *copy_pass) {
  const auto levels = generateMipChain(rgba_data, pixel_width, pixel_height);

  struct PackedMip {
    uint32_t offset = 0u;
    uint32_t src_row_bytes = 0u;
    uint32_t dst_row_bytes = 0u;
    uint32_t pixels_per_row = 0u;
  };
  std::array<PackedMip, MIP_LEVELS> packed{};
  uint64_t total_bytes_64 = 0u;
  for (uint32_t mip = 0u; mip < MIP_LEVELS; ++mip) {
    const uint64_t src_row_bytes_64 =
        static_cast<uint64_t>(levels[mip].width) * 4u;
    const uint64_t dst_row_bytes_64 =
        (src_row_bytes_64 + 255u) & ~uint64_t{255u};
    const uint64_t level_bytes_64 =
        dst_row_bytes_64 * static_cast<uint64_t>(levels[mip].height);
    const uint64_t aligned_offset_64 =
        (total_bytes_64 + 511u) & ~uint64_t{511u};
    if (level_bytes_64 == 0u ||
        aligned_offset_64 + level_bytes_64 > UINT32_MAX) {
      return false;
    }
    packed[mip] = PackedMip{
        .offset = static_cast<uint32_t>(aligned_offset_64),
        .src_row_bytes = static_cast<uint32_t>(src_row_bytes_64),
        .dst_row_bytes = static_cast<uint32_t>(dst_row_bytes_64),
        .pixels_per_row = static_cast<uint32_t>(dst_row_bytes_64 / 4u),
    };
    total_bytes_64 = aligned_offset_64 + level_bytes_64;
  }

  SDL_GPUTransferBufferCreateInfo tb_info{};
  tb_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
  tb_info.size = static_cast<Uint32>(total_bytes_64);
  GpuTransferBuffer staging(
      device_->handle(),
      SDL_CreateGPUTransferBuffer(device_->handle(), &tb_info));
  if (!staging) {
    spdlog::error("TextureAtlas::uploadRegion: transfer buffer failed: {}",
                  SDL_GetError());
    return false;
  }

  void *mapped =
      SDL_MapGPUTransferBuffer(device_->handle(), staging.get(), false);
  if (mapped == nullptr) {
    spdlog::error("TextureAtlas::uploadRegion: map failed: {}", SDL_GetError());
    return false;
  }
  auto *mapped_bytes = static_cast<uint8_t *>(mapped);
  for (uint32_t mip = 0u; mip < MIP_LEVELS; ++mip) {
    uint8_t *dst_ptr = mapped_bytes + packed[mip].offset;
    const uint8_t *src_ptr = levels[mip].data;
    const uint32_t src_row_bytes = packed[mip].src_row_bytes;
    const uint32_t dst_row_bytes = packed[mip].dst_row_bytes;
    const int h = levels[mip].height;
    if (dst_row_bytes == src_row_bytes) {
      std::memcpy(dst_ptr, src_ptr,
                  static_cast<size_t>(src_row_bytes) * static_cast<size_t>(h));
    } else {
      for (int row = 0; row < h; ++row) {
        std::memcpy(dst_ptr + static_cast<size_t>(row) * dst_row_bytes,
                    src_ptr + static_cast<size_t>(row) * src_row_bytes,
                    src_row_bytes);
      }
    }
  }
  SDL_UnmapGPUTransferBuffer(device_->handle(), staging.get());

  SDL_GPUCommandBuffer *standalone_cmd = nullptr;
  SDL_GPUCopyPass *active_pass = copy_pass;
  if (active_pass == nullptr) {
    standalone_cmd = SDL_AcquireGPUCommandBuffer(device_->handle());
    if (standalone_cmd == nullptr) {
      spdlog::error("TextureAtlas::uploadRegion: cmd buffer failed: {}",
                    SDL_GetError());
      return false;
    }
    active_pass = SDL_BeginGPUCopyPass(standalone_cmd);
    if (active_pass == nullptr) {
      spdlog::error("TextureAtlas::uploadRegion: copy pass failed: {}",
                    SDL_GetError());
      SDL_CancelGPUCommandBuffer(standalone_cmd);
      return false;
    }
  }

  for (uint32_t mip = 0u; mip < MIP_LEVELS; ++mip) {
    SDL_GPUTextureTransferInfo src{};
    src.transfer_buffer = staging.get();
    src.offset = packed[mip].offset;
    src.pixels_per_row = packed[mip].pixels_per_row;
    src.rows_per_layer = static_cast<Uint32>(levels[mip].height);

    SDL_GPUTextureRegion dst_region{};
    dst_region.texture = texture_.handle();
    dst_region.mip_level = mip;
    dst_region.layer = static_cast<Uint32>(layer);
    dst_region.x = static_cast<Uint32>(pixel_x >> mip);
    dst_region.y = static_cast<Uint32>(pixel_y >> mip);
    dst_region.z = 0u;
    dst_region.w = static_cast<Uint32>(levels[mip].width);
    dst_region.h = static_cast<Uint32>(levels[mip].height);
    dst_region.d = 1u;

    SDL_UploadToGPUTexture(active_pass, &src, &dst_region, false);
  }

  if (standalone_cmd != nullptr) {
    SDL_EndGPUCopyPass(active_pass);
    if (!SDL_SubmitGPUCommandBuffer(standalone_cmd)) {
      spdlog::error("TextureAtlas::uploadRegion: submit failed: {}",
                    SDL_GetError());
      return false;
    }
  }
  return true;
}

AtlasRegion
TextureAtlas::makeAtlasRegion(const AtlasShelfAllocator::Placement &placement,
                              int pixel_width, int pixel_height) noexcept {
  const int pixel_x = placement.slot_x * AtlasShelfAllocator::BASE_SLOT_SIZE;
  const int pixel_y = placement.slot_y * AtlasShelfAllocator::BASE_SLOT_SIZE;

  AtlasRegion region;
  region.atlas_index = static_cast<uint32_t>(placement.layer);
  region.pixel_x = pixel_x;
  region.pixel_y = pixel_y;
  region.pixel_width = pixel_width;
  region.pixel_height = pixel_height;
  region.slot_width = placement.slot_w;
  region.slot_height = placement.slot_h;
  region.u_min =
      static_cast<float>(pixel_x) / static_cast<float>(ATLAS_SIZE);
  region.v_min =
      static_cast<float>(pixel_y) / static_cast<float>(ATLAS_SIZE);
  region.u_max = static_cast<float>(pixel_x + pixel_width) /
                 static_cast<float>(ATLAS_SIZE);
  region.v_max = static_cast<float>(pixel_y + pixel_height) /
                 static_cast<float>(ATLAS_SIZE);
  return region;
}

std::optional<AtlasRegion> TextureAtlas::addSprite(const uint8_t *rgba_data,
                                                   int pixel_width,
                                                   int pixel_height,
                                                   SDL_GPUCopyPass *copy_pass) {
  if (!isValid()) {
    spdlog::error("TextureAtlas::addSprite called on uninitialized atlas");
    return std::nullopt;
  }
  if (rgba_data == nullptr) {
    spdlog::error("TextureAtlas::addSprite called with null data");
    return std::nullopt;
  }

  const auto placement =
      allocateSlot(pixel_width, pixel_height, copy_pass, nullptr);
  if (!placement.has_value()) {
    return std::nullopt;
  }

  const int pixel_x = placement->slot_x * AtlasShelfAllocator::BASE_SLOT_SIZE;
  const int pixel_y = placement->slot_y * AtlasShelfAllocator::BASE_SLOT_SIZE;
  if (!uploadRegion(pixel_x, pixel_y, placement->layer, pixel_width,
                    pixel_height, rgba_data, copy_pass)) {
    shelf_allocator_.free(placement->layer, placement->slot_x,
                          placement->slot_y, placement->slot_w,
                          placement->slot_h);
    return std::nullopt;
  }

  return makeAtlasRegion(*placement, pixel_width, pixel_height);
}

std::optional<AtlasRegion>
TextureAtlas::addSpriteFromStager(SpriteUploadStager &stager,
                                  const uint8_t *rgba_data, int pixel_width,
                                  int pixel_height,
                                  SDL_GPUCopyPass *copy_pass) {
  if (!isValid()) {
    spdlog::error(
        "TextureAtlas::addSpriteFromStager called on uninitialized atlas");
    return std::nullopt;
  }
  if (rgba_data == nullptr) {
    spdlog::error("TextureAtlas::addSpriteFromStager called with null data");
    return std::nullopt;
  }

  const auto placement =
      allocateSlot(pixel_width, pixel_height, copy_pass, &stager);
  if (!placement.has_value()) {
    return std::nullopt;
  }

  const int pixel_x = placement->slot_x * AtlasShelfAllocator::BASE_SLOT_SIZE;
  const int pixel_y = placement->slot_y * AtlasShelfAllocator::BASE_SLOT_SIZE;
  const auto levels = generateMipChain(rgba_data, pixel_width, pixel_height);
  for (uint32_t mip = 0u; mip < MIP_LEVELS; ++mip) {
    if (!stager.stageRegion(
            texture_.handle(), static_cast<uint32_t>(pixel_x >> mip),
            static_cast<uint32_t>(pixel_y >> mip),
            static_cast<uint32_t>(levels[mip].width),
            static_cast<uint32_t>(levels[mip].height), levels[mip].data, 4u,
            static_cast<uint32_t>(placement->layer), mip)) {
      shelf_allocator_.free(placement->layer, placement->slot_x,
                            placement->slot_y, placement->slot_w,
                            placement->slot_h);
      return std::nullopt;
    }
  }

  return makeAtlasRegion(*placement, pixel_width, pixel_height);
}

} // namespace MapEditor::Rendering
