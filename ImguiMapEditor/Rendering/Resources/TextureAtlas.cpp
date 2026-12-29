#include "Rendering/Resources/TextureAtlas.h"

#include "Rendering/Core/GpuHandles.h"
#include "Rendering/Core/SpriteUploadStager.h"
#include <SDL3/SDL_error.h>
#include <algorithm>
#include <cstring>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor::Rendering {

TextureAtlas::~TextureAtlas() { shutdown(); }

TextureAtlas::TextureAtlas(TextureAtlas &&other) noexcept
    : device_(std::exchange(other.device_, nullptr)),
      texture_(std::move(other.texture_)),
      allocated_layers_(std::exchange(other.allocated_layers_, 0)),
      max_layers_(std::exchange(other.max_layers_, MAX_LAYERS)),
      version_(std::exchange(other.version_, 0)),
      shelf_allocator_(std::move(other.shelf_allocator_)) {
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
          1u)) {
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
          1u)) {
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
    SDL_GPUTextureLocation src_loc{};
    src_loc.texture = texture_.handle();
    src_loc.mip_level = 0u;
    src_loc.layer = static_cast<Uint32>(layer);

    SDL_GPUTextureLocation dst_loc{};
    dst_loc.texture = new_texture.handle();
    dst_loc.mip_level = 0u;
    dst_loc.layer = static_cast<Uint32>(layer);

    SDL_CopyGPUTextureToTexture(active_pass, &src_loc, &dst_loc,
                                static_cast<Uint32>(ATLAS_SIZE),
                                static_cast<Uint32>(ATLAS_SIZE), 1u, false);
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
  const uint64_t total_bytes_64 =
      static_cast<uint64_t>(pixel_width) * static_cast<uint64_t>(pixel_height) *
      4u;
  if (total_bytes_64 == 0u || total_bytes_64 > UINT32_MAX) {
    return false;
  }
  const uint32_t total_bytes = static_cast<uint32_t>(total_bytes_64);

  SDL_GPUTextureRegion dst_region{};
  dst_region.texture = texture_.handle();
  dst_region.mip_level = 0u;
  dst_region.layer = static_cast<Uint32>(layer);
  dst_region.x = static_cast<Uint32>(pixel_x);
  dst_region.y = static_cast<Uint32>(pixel_y);
  dst_region.z = 0u;
  dst_region.w = static_cast<Uint32>(pixel_width);
  dst_region.h = static_cast<Uint32>(pixel_height);
  dst_region.d = 1u;

  if (copy_pass == nullptr) {
    return device_->uploadTextureImmediate(
        dst_region, rgba_data, total_bytes, static_cast<uint32_t>(pixel_width),
        static_cast<uint32_t>(pixel_height));
  }

  SDL_GPUTransferBufferCreateInfo tb_info{};
  tb_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
  tb_info.size = total_bytes;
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
  std::memcpy(mapped, rgba_data, total_bytes);
  SDL_UnmapGPUTransferBuffer(device_->handle(), staging.get());

  SDL_GPUTextureTransferInfo src{};
  src.transfer_buffer = staging.get();
  src.offset = 0u;
  src.pixels_per_row = static_cast<Uint32>(pixel_width);
  src.rows_per_layer = static_cast<Uint32>(pixel_height);

  SDL_UploadToGPUTexture(copy_pass, &src, &dst_region, false);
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
  if (!stager.stageRegion(
          texture_.handle(), static_cast<uint32_t>(pixel_x),
          static_cast<uint32_t>(pixel_y), static_cast<uint32_t>(pixel_width),
          static_cast<uint32_t>(pixel_height), rgba_data, 4u,
          static_cast<uint32_t>(placement->layer), 0u)) {
    shelf_allocator_.free(placement->layer, placement->slot_x,
                          placement->slot_y, placement->slot_w,
                          placement->slot_h);
    return std::nullopt;
  }

  return makeAtlasRegion(*placement, pixel_width, pixel_height);
}

void TextureAtlas::freeSlot(const AtlasRegion &region) {
  if (region.atlas_index == AtlasRegion::INVALID_SENTINEL ||
      region.pixel_x < 0 || region.pixel_y < 0 ||
      region.pixel_x % AtlasShelfAllocator::BASE_SLOT_SIZE != 0 ||
      region.pixel_y % AtlasShelfAllocator::BASE_SLOT_SIZE != 0) {
    return;
  }

  const int slot_x = region.pixel_x / AtlasShelfAllocator::BASE_SLOT_SIZE;
  const int slot_y = region.pixel_y / AtlasShelfAllocator::BASE_SLOT_SIZE;
  const int layer = static_cast<int>(region.atlas_index);
  const int slot_width = std::max(1, region.slot_width);
  const int slot_height = std::max(1, region.slot_height);
  shelf_allocator_.free(layer, slot_x, slot_y, slot_width, slot_height);
}

} // namespace MapEditor::Rendering
