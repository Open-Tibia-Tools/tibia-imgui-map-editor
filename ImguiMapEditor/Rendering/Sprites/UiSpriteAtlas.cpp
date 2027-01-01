#include "Rendering/Sprites/UiSpriteAtlas.h"
#include "Rendering/Core/GpuDevice.h"
#include <cstring>
#include <new>
#include <utility>

namespace MapEditor::Rendering {

namespace {

[[nodiscard]] bool isEpochSafeToReuse(uint64_t retired_or_used_epoch,
                                      uint64_t current_epoch) noexcept {
  constexpr uint64_t kRingDelay =
      static_cast<uint64_t>(GpuDevice::kDeferredRingSlots);
  return retired_or_used_epoch <= current_epoch &&
         (current_epoch - retired_or_used_epoch) >= kRingDelay;
}

[[nodiscard]] size_t findBucketAxis(uint32_t padded) noexcept {
  for (size_t i = 0; i < UiSpriteAtlas::kBucketCount; ++i) {
    if (UiSpriteAtlas::kBucketSizes[i] >= padded) {
      return i;
    }
  }
  return UiSpriteAtlas::kBucketCount;
}

} // namespace

UiSpriteAtlas::~UiSpriteAtlas() { shutdown(); }

void UiSpriteAtlas::setGpuDevice(GpuDevice *device) {
  if (device_ != device) {
    shutdown();
    device_ = device;
  }
}

void UiSpriteAtlas::shutdown() noexcept {
  if (device_ != nullptr && device_->isValid()) {
    for (auto &page : pages_) {
      if (page.texture.isValid()) {
        device_->deferReleaseTexture(page.texture.releaseHandle());
      }
    }
  } else {
    for (auto &page : pages_) {
      page.texture.reset();
    }
  }
  pages_.clear();
  for (auto &q : free_slots_) {
    q.clear();
  }
  for (auto &s : open_shelves_) {
    s.clear();
  }
  lru_order_.clear();
  entries_.clear();
  pad_scratch_.clear();
}

void UiSpriteAtlas::clearLogicalEntries(uint64_t current_epoch) noexcept {
  try {
    for (const auto &[key, entry] : entries_) {
      (void)key;
      free_slots_[entry.bucket_id].push_back(FreeSlot{
          .page_index = entry.page_index,
          .cell_x = entry.cell_x,
          .cell_y = entry.cell_y,
          .retired_epoch = current_epoch,
      });
    }
  } catch (const std::bad_alloc &) {
    // Pages stay intact; fall through to clear logical map so state stays valid.
  }
  entries_.clear();
  lru_order_.clear();
}

bool UiSpriteAtlas::computeBucket(uint16_t width, uint16_t height,
                                  size_t &out_bucket_id,
                                  uint32_t &out_bucket_w,
                                  uint32_t &out_bucket_h) noexcept {
  if (width == 0u || height == 0u || width > kMaxSpriteDimension ||
      height > kMaxSpriteDimension) {
    return false;
  }
  const uint32_t padded_w = static_cast<uint32_t>(width) + 2u;
  const uint32_t padded_h = static_cast<uint32_t>(height) + 2u;
  const size_t bx = findBucketAxis(padded_w);
  const size_t by = findBucketAxis(padded_h);
  if (bx >= kBucketCount || by >= kBucketCount) {
    return false;
  }
  out_bucket_id = by * kBucketCount + bx;
  out_bucket_w = kBucketSizes[bx];
  out_bucket_h = kBucketSizes[by];
  return true;
}

bool UiSpriteAtlas::createPage() {
  if (device_ == nullptr || !device_->isValid() ||
      pages_.size() >= kMaxPages) {
    return false;
  }
  Page page;
  if (!page.texture.create2D(device_->handle(), kPageDimension, kPageDimension,
                             SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                             SDL_GPU_TEXTUREUSAGE_SAMPLER, 1u)) {
    return false;
  }
  pages_.push_back(std::move(page));
  return true;
}

bool UiSpriteAtlas::allocateSlot(size_t bucket_id, uint32_t bucket_w,
                                 uint32_t bucket_h, uint64_t current_epoch,
                                 SlotCoord &out_slot) {
  auto &free_q = free_slots_[bucket_id];
  if (!free_q.empty() &&
      isEpochSafeToReuse(free_q.front().retired_epoch, current_epoch)) {
    const FreeSlot reused = free_q.front();
    free_q.pop_front();
    out_slot = SlotCoord{reused.page_index, reused.cell_x, reused.cell_y};
    return true;
  }

  auto &shelves = open_shelves_[bucket_id];
  for (size_t i = 0; i < shelves.size(); ++i) {
    if (shelves[i].next_x + bucket_w <= kPageDimension) {
      out_slot = SlotCoord{shelves[i].page_index, shelves[i].next_x,
                           shelves[i].y};
      shelves[i].next_x += bucket_w;
      if (shelves[i].next_x + bucket_w > kPageDimension) {
        shelves[i] = shelves.back();
        shelves.pop_back();
      }
      return true;
    }
  }

  for (size_t p = 0; p < pages_.size(); ++p) {
    if (pages_[p].next_shelf_y + bucket_h <= kPageDimension) {
      const uint32_t y = pages_[p].next_shelf_y;
      pages_[p].next_shelf_y += bucket_h;
      out_slot = SlotCoord{static_cast<uint32_t>(p), 0u, y};
      if (bucket_w + bucket_w <= kPageDimension) {
        shelves.push_back(
            OpenShelf{static_cast<uint32_t>(p), y, bucket_w});
      }
      return true;
    }
  }

  if (pages_.size() < kMaxPages && createPage()) {
    const uint32_t page_idx = static_cast<uint32_t>(pages_.size() - 1u);
    pages_[page_idx].next_shelf_y = bucket_h;
    out_slot = SlotCoord{page_idx, 0u, 0u};
    if (bucket_w + bucket_w <= kPageDimension) {
      shelves.push_back(OpenShelf{page_idx, 0u, bucket_w});
    }
    return true;
  }

  for (auto rit = lru_order_.rbegin(); rit != lru_order_.rend(); ++rit) {
    auto entry_it = entries_.find(*rit);
    if (entry_it == entries_.end()) {
      continue;
    }
    const Entry &victim = entry_it->second;
    if (victim.bucket_id == bucket_id &&
        isEpochSafeToReuse(victim.last_used_epoch, current_epoch)) {
      out_slot = SlotCoord{victim.page_index, victim.cell_x, victim.cell_y};
      lru_order_.erase(victim.lru_it);
      entries_.erase(entry_it);
      return true;
    }
  }

  return false;
}

void UiSpriteAtlas::stagePaddedSprite(uint16_t width, uint16_t height,
                                      const uint8_t *rgba) {
  const uint32_t padded_w = static_cast<uint32_t>(width) + 2u;
  const uint32_t padded_h = static_cast<uint32_t>(height) + 2u;
  const size_t padded_stride = static_cast<size_t>(padded_w) * 4u;
  const size_t inner_stride = static_cast<size_t>(width) * 4u;
  const size_t total_bytes = padded_stride * padded_h;

  pad_scratch_.resize(total_bytes);
  uint8_t *dst = pad_scratch_.data();

  // Clear 1px transparent border around the sprite to eliminate UV bleed.
  std::memset(dst, 0, padded_stride);
  std::memset(dst + static_cast<size_t>(padded_h - 1u) * padded_stride, 0,
              padded_stride);

  for (uint32_t row = 0; row < height; ++row) {
    uint8_t *dst_row = dst + static_cast<size_t>(row + 1u) * padded_stride;
    dst_row[0] = 0u;
    dst_row[1] = 0u;
    dst_row[2] = 0u;
    dst_row[3] = 0u;
    std::memcpy(dst_row + 4u, rgba + static_cast<size_t>(row) * inner_stride,
                inner_stride);
    uint8_t *right = dst_row + 4u + inner_stride;
    right[0] = 0u;
    right[1] = 0u;
    right[2] = 0u;
    right[3] = 0u;
  }
}

Core::UiTextureRegion UiSpriteAtlas::find(uint64_t key,
                                          uint64_t current_epoch) {
  auto it = entries_.find(key);
  if (it == entries_.end()) {
    return {};
  }
  it->second.last_used_epoch = current_epoch;
  lru_order_.splice(lru_order_.begin(), lru_order_, it->second.lru_it);
  return it->second.region;
}

Core::UiTextureRegion UiSpriteAtlas::insert(uint64_t key, uint16_t width,
                                            uint16_t height,
                                            const uint8_t *rgba,
                                            uint64_t current_epoch) {
  if (device_ == nullptr || !device_->isValid() || rgba == nullptr) {
    return {};
  }
  if (auto existing = find(key, current_epoch)) {
    return existing;
  }

  size_t bucket_id = 0u;
  uint32_t bucket_w = 0u;
  uint32_t bucket_h = 0u;
  if (!computeBucket(width, height, bucket_id, bucket_w, bucket_h)) {
    return {};
  }

  SlotCoord slot{};
  if (!allocateSlot(bucket_id, bucket_w, bucket_h, current_epoch, slot)) {
    return {};
  }

  stagePaddedSprite(width, height, rgba);
  const uint32_t padded_w = static_cast<uint32_t>(width) + 2u;
  const uint32_t padded_h = static_cast<uint32_t>(height) + 2u;
  SDL_GPUTexture *page_tex = pages_[slot.page_index].texture.handle();
  if (!device_->uploadOrStageTexture(page_tex, pad_scratch_.data(), padded_w,
                                     padded_h, 4u, 0u, 0u, slot.cell_x,
                                     slot.cell_y)) {
    free_slots_[bucket_id].push_back(FreeSlot{
        .page_index = slot.page_index,
        .cell_x = slot.cell_x,
        .cell_y = slot.cell_y,
        .retired_epoch = current_epoch,
    });
    return {};
  }

  constexpr float kInvPage = 1.0f / static_cast<float>(kPageDimension);
  const Core::UiTextureRegion region{
      .texture = Core::TextureHandle::fromPtr(page_tex),
      .width = width,
      .height = height,
      .u0 = static_cast<float>(slot.cell_x + 1u) * kInvPage,
      .v0 = static_cast<float>(slot.cell_y + 1u) * kInvPage,
      .u1 = static_cast<float>(slot.cell_x + 1u + width) * kInvPage,
      .v1 = static_cast<float>(slot.cell_y + 1u + height) * kInvPage,
  };

  lru_order_.push_front(key);
  entries_.emplace(key, Entry{
                            .region = region,
                            .page_index = slot.page_index,
                            .cell_x = slot.cell_x,
                            .cell_y = slot.cell_y,
                            .bucket_id = bucket_id,
                            .last_used_epoch = current_epoch,
                            .lru_it = lru_order_.begin(),
                        });
  return region;
}

} // namespace MapEditor::Rendering
