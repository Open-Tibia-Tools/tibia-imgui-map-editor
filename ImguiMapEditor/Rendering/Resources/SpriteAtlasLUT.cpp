#include "Rendering/Resources/SpriteAtlasLUT.h"

#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Core/GpuStagingRing.h"
#include "Rendering/Resources/TextureAtlas.h"
#include <SDL3/SDL_error.h>
#include <algorithm>
#include <cstring>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor::Rendering {

SpriteAtlasLUT::~SpriteAtlasLUT() { shutdown(); }

SpriteAtlasLUT::SpriteAtlasLUT(SpriteAtlasLUT &&other) noexcept
    : device_(std::exchange(other.device_, nullptr)),
      buffer_(std::move(other.buffer_)),
      initialized_(std::exchange(other.initialized_, false)),
      staged_entries_(std::move(other.staged_entries_)),
      upload_runs_scratch_(std::move(other.upload_runs_scratch_)) {}

SpriteAtlasLUT &SpriteAtlasLUT::operator=(SpriteAtlasLUT &&other) noexcept {
  if (this != &other) {
    shutdown();
    device_ = std::exchange(other.device_, nullptr);
    buffer_ = std::move(other.buffer_);
    initialized_ = std::exchange(other.initialized_, false);
    staged_entries_ = std::move(other.staged_entries_);
    upload_runs_scratch_ = std::move(other.upload_runs_scratch_);
  }
  return *this;
}

bool SpriteAtlasLUT::initialize(GpuDevice &device) {
  if (isInitialized() && device_ == &device) {
    return true;
  }
  shutdown();

  if (!device.isValid()) {
    spdlog::error("SpriteAtlasLUT::initialize: invalid GpuDevice");
    return false;
  }

  constexpr uint32_t kBufferBytes =
      static_cast<uint32_t>(MAX_SPRITES * sizeof(Entry));
  SDL_GPUBufferCreateInfo info{};
  info.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
  info.size = kBufferBytes;

  GpuBuffer created(device.handle(),
                    SDL_CreateGPUBuffer(device.handle(), &info));
  if (!created) {
    spdlog::error("SpriteAtlasLUT: SDL_CreateGPUBuffer ({} MiB) failed: {}",
                  kBufferBytes / (1024u * 1024u), SDL_GetError());
    return false;
  }

  device_ = &device;
  buffer_ = std::move(created);
  initialized_ = true;

  uploadTransparentSentinel(device, nullptr);

  spdlog::info("SpriteAtlasLUT: initialized 64 MiB VS storage buffer "
               "(max_sprites={})",
               MAX_SPRITES);
  return true;
}

void SpriteAtlasLUT::shutdown() noexcept {
  staged_entries_.clear();
  upload_runs_scratch_.clear();
  buffer_.reset();
  device_ = nullptr;
  initialized_ = false;
}

SpriteAtlasLUT::Entry
SpriteAtlasLUT::makeRegionEntry(const AtlasRegion &region) noexcept {
  Entry e;
  e.u_min = region.u_min;
  e.v_min = region.v_min;
  e.u_max = region.u_max;
  e.v_max = region.v_max;
  e.layer = static_cast<float>(region.atlas_index);
  e.valid = 1.0f;
  return e;
}

void SpriteAtlasLUT::uploadTransparentSentinel(GpuDevice &device,
                                               SDL_GPUCopyPass *copy_pass) {
  Entry transparent_entry{};
  transparent_entry.valid = -1.0f;
  uploadSingleEntry(device, TRANSPARENT_LUT_ID, transparent_entry, copy_pass);
}

void SpriteAtlasLUT::uploadSingleEntry(GpuDevice &device, uint32_t sprite_id,
                                       const Entry &entry,
                                       SDL_GPUCopyPass *copy_pass) {
  if (!isInitialized() || !device.isValid() || sprite_id >= MAX_SPRITES) {
    return;
  }
  const uint32_t dst_offset =
      static_cast<uint32_t>(sprite_id * sizeof(Entry));
  if (copy_pass == nullptr) {
    (void)device.uploadBufferImmediate(buffer_.get(), &entry, sizeof(Entry),
                                       dst_offset);
    return;
  }

  SDL_GPUTransferBufferCreateInfo tb_info{};
  tb_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
  tb_info.size = sizeof(Entry);
  GpuTransferBuffer staging(
      device.handle(),
      SDL_CreateGPUTransferBuffer(device.handle(), &tb_info));
  if (!staging) {
    spdlog::error("SpriteAtlasLUT::uploadSingleEntry: transfer buffer failed: "
                  "{}",
                  SDL_GetError());
    return;
  }
  void *mapped =
      SDL_MapGPUTransferBuffer(device.handle(), staging.get(), false);
  if (mapped == nullptr) {
    spdlog::error("SpriteAtlasLUT::uploadSingleEntry: map failed: {}",
                  SDL_GetError());
    return;
  }
  std::memcpy(mapped, &entry, sizeof(Entry));
  SDL_UnmapGPUTransferBuffer(device.handle(), staging.get());

  SDL_GPUTransferBufferLocation src{staging.get(), 0u};
  SDL_GPUBufferRegion dst{buffer_.get(), dst_offset, sizeof(Entry)};
  SDL_UploadToGPUBuffer(copy_pass, &src, &dst, false);
}

void SpriteAtlasLUT::stageUpdate(uint32_t sprite_id,
                                 const AtlasRegion &region) {
  if (!isInitialized() || sprite_id >= MAX_SPRITES) {
    return;
  }
  staged_entries_.emplace_back(sprite_id, makeRegionEntry(region));
}

void SpriteAtlasLUT::discardStagedIds(std::span<const uint32_t> sprite_ids) {
  if (staged_entries_.empty() || sprite_ids.empty()) {
    return;
  }
  std::erase_if(staged_entries_, [&](const std::pair<uint32_t, Entry> &item) {
    return std::find(sprite_ids.begin(), sprite_ids.end(), item.first) !=
           sprite_ids.end();
  });
}

void SpriteAtlasLUT::invalidateRange(uint32_t start_id,
                                     uint32_t end_id_exclusive,
                                     std::span<const uint32_t> evicted_ids,
                                     SDL_GPUCopyPass *copy_pass) {
  if (start_id >= end_id_exclusive) {
    return;
  }
  std::erase_if(staged_entries_, [&](const std::pair<uint32_t, Entry> &item) {
    return item.first >= start_id && item.first < end_id_exclusive;
  });
  if (!isInitialized() || device_ == nullptr || !device_->isValid() ||
      evicted_ids.empty()) {
    return;
  }
  const Entry invalid_entry{};
  for (uint32_t id : evicted_ids) {
    if (id >= start_id && id < end_id_exclusive && id < MAX_SPRITES) {
      staged_entries_.emplace_back(id, invalid_entry);
    }
  }
  flushDirty(*device_, copy_pass);
}

void SpriteAtlasLUT::flushDirty(SDL_GPUCopyPass *copy_pass,
                                GpuStagingRing *staging) {
  if (device_ != nullptr) {
    flushDirty(*device_, copy_pass, staging);
  }
}

void SpriteAtlasLUT::flushDirty(GpuDevice &device, SDL_GPUCopyPass *copy_pass,
                                GpuStagingRing *staging) {
  if (!isInitialized() || !device.isValid() || staged_entries_.empty()) {
    staged_entries_.clear();
    return;
  }

  // Sort stably by sprite_id so later updates for the same sprite_id win.
  std::stable_sort(staged_entries_.begin(), staged_entries_.end(),
                   [](const auto &a, const auto &b) noexcept {
                     return a.first < b.first;
                   });

  size_t unique_count = 0;
  for (size_t i = 0; i < staged_entries_.size(); ++i) {
    if (unique_count > 0 &&
        staged_entries_[unique_count - 1].first == staged_entries_[i].first) {
      staged_entries_[unique_count - 1].second = staged_entries_[i].second;
    } else {
      staged_entries_[unique_count++] = staged_entries_[i];
    }
  }
  staged_entries_.resize(unique_count);

  upload_runs_scratch_.clear();
  if (upload_runs_scratch_.capacity() < unique_count) {
    upload_runs_scratch_.reserve(unique_count);
  }

  uint32_t total_entries = 0;
  for (size_t i = 0; i < staged_entries_.size();) {
    const uint32_t start_id = staged_entries_[i].first;
    uint32_t count = 1u;
    while (i + count < staged_entries_.size() &&
           staged_entries_[i + count].first == start_id + count) {
      ++count;
    }
    upload_runs_scratch_.push_back(UploadRun{
        .start_id = start_id,
        .count = count,
        .src_byte_offset = total_entries * static_cast<uint32_t>(sizeof(Entry)),
    });
    total_entries += count;
    i += count;
  }

  const uint64_t total_bytes_64 =
      static_cast<uint64_t>(total_entries) * sizeof(Entry);
  if (total_bytes_64 == 0u || total_bytes_64 > UINT32_MAX) {
    staged_entries_.clear();
    return;
  }
  const uint32_t total_bytes = static_cast<uint32_t>(total_bytes_64);

  auto writeRunsToPtr = [&](uint8_t *dst_base) {
    size_t entry_idx = 0;
    for (const UploadRun &run : upload_runs_scratch_) {
      auto *dst = reinterpret_cast<Entry *>(dst_base + run.src_byte_offset);
      for (uint32_t k = 0; k < run.count; ++k) {
        dst[k] = staged_entries_[entry_idx + k].second;
      }
      entry_idx += run.count;
    }
  };

  SDL_GPUTransferBuffer *transfer_buf = nullptr;
  uint32_t transfer_base_offset = 0u;
  GpuTransferBuffer owned_transfer;

  if (copy_pass != nullptr && staging != nullptr && staging->isInitialized()) {
    const auto alloc = staging->allocate(total_bytes, 16u);
    if (!alloc.isValid()) {
      spdlog::error("SpriteAtlasLUT::flushDirty: GpuStagingRing::allocate({}) "
                    "failed",
                    total_bytes);
      staged_entries_.clear();
      return;
    }
    writeRunsToPtr(static_cast<uint8_t *>(alloc.cpu_ptr));
    staging->unmapAll();
    transfer_buf = alloc.transfer_buffer;
    transfer_base_offset = alloc.offset;
  } else {
    SDL_GPUTransferBufferCreateInfo tb_info{};
    tb_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tb_info.size = total_bytes;
    owned_transfer.reset(device.handle(),
                         SDL_CreateGPUTransferBuffer(device.handle(), &tb_info));
    if (!owned_transfer) {
      spdlog::error("SpriteAtlasLUT::flushDirty: transfer buffer failed: {}",
                    SDL_GetError());
      staged_entries_.clear();
      return;
    }
    void *mapped = SDL_MapGPUTransferBuffer(device.handle(),
                                            owned_transfer.get(), false);
    if (mapped == nullptr) {
      spdlog::error("SpriteAtlasLUT::flushDirty: map failed: {}",
                    SDL_GetError());
      staged_entries_.clear();
      return;
    }
    writeRunsToPtr(static_cast<uint8_t *>(mapped));
    SDL_UnmapGPUTransferBuffer(device.handle(), owned_transfer.get());
    transfer_buf = owned_transfer.get();
  }

  SDL_GPUCommandBuffer *standalone_cmd = nullptr;
  SDL_GPUCopyPass *active_pass = copy_pass;
  if (active_pass == nullptr) {
    standalone_cmd = SDL_AcquireGPUCommandBuffer(device.handle());
    if (standalone_cmd == nullptr) {
      spdlog::error("SpriteAtlasLUT::flushDirty: AcquireGPUCommandBuffer "
                    "failed: {}",
                    SDL_GetError());
      staged_entries_.clear();
      return;
    }
    active_pass = SDL_BeginGPUCopyPass(standalone_cmd);
    if (active_pass == nullptr) {
      SDL_CancelGPUCommandBuffer(standalone_cmd);
      staged_entries_.clear();
      return;
    }
  }

  for (const UploadRun &run : upload_runs_scratch_) {
    SDL_GPUTransferBufferLocation src{};
    src.transfer_buffer = transfer_buf;
    src.offset = transfer_base_offset + run.src_byte_offset;

    SDL_GPUBufferRegion dst{};
    dst.buffer = buffer_.get();
    dst.offset = run.start_id * static_cast<uint32_t>(sizeof(Entry));
    dst.size = run.count * static_cast<uint32_t>(sizeof(Entry));

    SDL_UploadToGPUBuffer(active_pass, &src, &dst, false);
  }

  if (standalone_cmd != nullptr) {
    SDL_EndGPUCopyPass(active_pass);
    (void)SDL_SubmitGPUCommandBuffer(standalone_cmd);
  }

  staged_entries_.clear();
}

void SpriteAtlasLUT::update(uint32_t sprite_id, const AtlasRegion &region,
                            SDL_GPUCopyPass *copy_pass) {
  if (!isInitialized() || device_ == nullptr || sprite_id >= MAX_SPRITES) {
    return;
  }
  uploadSingleEntry(*device_, sprite_id, makeRegionEntry(region), copy_pass);
}

void SpriteAtlasLUT::clear(SDL_GPUCopyPass *copy_pass) {
  staged_entries_.clear();
  if (!isInitialized() || device_ == nullptr) {
    return;
  }
  uploadTransparentSentinel(*device_, copy_pass);
}

} // namespace MapEditor::Rendering
