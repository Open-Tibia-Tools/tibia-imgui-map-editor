#include "Rendering/Sprites/UiSpriteAsyncCompositor.h"
#include "Rendering/Sprites/UiSpriteFactory.h"
#include "Rendering/Sprites/UiSpriteFactoryInternal.h"
#include "Services/Visual/SpriteUtils.h"
#include <algorithm>
#include <cstddef>
#include <type_traits>

namespace MapEditor::Services {

namespace {

using UiSpriteDetail::compositeGridParts;
using UiSpriteDetail::DecodedGridPart;

bool gatherItemPartsFromLayout(IO::ISpriteSource *src,
                               const ItemSpriteLayout &layout, uint8_t px,
                               uint8_t py, uint8_t pz, int frame,
                               std::vector<DecodedGridPart> &out_parts,
                               std::vector<int> &col_widths,
                               std::vector<int> &row_heights,
                               std::vector<bool> &occupied) {
  out_parts.clear();
  const int w = std::max<int>(1, layout.width);
  const int h = std::max<int>(1, layout.height);
  const int layers = std::max<int>(1, layout.layers);
  col_widths.assign(static_cast<size_t>(w), 32);
  row_heights.assign(static_cast<size_t>(h), 32);
  occupied.assign(static_cast<size_t>(w) * static_cast<size_t>(h), false);

  bool any_visible = false;
  for (int cy = 0; cy < h; ++cy) {
    for (int cx = 0; cx < w; ++cx) {
      for (int layer = 0; layer < layers; ++layer) {
        const size_t idx = Visual::SpriteUtils::getSpriteIndex(
            layout.width, layout.height, layout.layers, layout.pattern_x,
            layout.pattern_y, layout.pattern_z, layout.frames, cx, cy, layer,
            px, py, pz, frame);
        if (idx >= layout.sprite_count) {
          continue;
        }
        const uint32_t sid = layout.spriteAt(idx);
        if (sid == 0u) {
          continue;
        }
        auto decoded = Visual::SpriteUtils::loadDecodedSprite(src, sid);
        if (!decoded || !decoded->valid() ||
            !UiSpriteFactory::hasVisiblePixels(*decoded)) {
          continue;
        }
        col_widths[static_cast<size_t>(cx)] = std::max(
            col_widths[static_cast<size_t>(cx)],
            static_cast<int>(decoded->width));
        row_heights[static_cast<size_t>(cy)] = std::max(
            row_heights[static_cast<size_t>(cy)],
            static_cast<int>(decoded->height));
        occupied[static_cast<size_t>(cy) * static_cast<size_t>(w) +
                 static_cast<size_t>(cx)] = true;
        out_parts.push_back(DecodedGridPart{cx, cy, std::move(*decoded)});
        any_visible = true;
      }
    }
  }
  return any_visible;
}

} // namespace

ItemSpriteLayout ItemSpriteLayout::fromItemType(const Domain::ItemType &type,
                                                uint8_t pat_x, uint8_t pat_y,
                                                uint8_t pat_z, int frame) {
  ItemSpriteLayout layout;
  layout.width = type.width;
  layout.height = type.height;
  layout.layers = type.layers;
  layout.pattern_x = type.pattern_x;
  layout.pattern_y = type.pattern_y;
  layout.pattern_z = type.pattern_z;
  layout.frames = type.frames;
  layout.ui_pat_x = pat_x;
  layout.ui_pat_y = pat_y;
  layout.ui_pat_z = pat_z;
  layout.requested_frame = frame;
  layout.sprite_count = type.sprite_ids.size();

  const size_t inline_count =
      std::min(layout.sprite_count, kInlineSpriteCapacity);
  for (size_t i = 0; i < inline_count; ++i) {
    layout.inline_sprites[i] = type.sprite_ids[i];
  }
  if (layout.sprite_count > kInlineSpriteCapacity) {
    layout.overflow_sprites.assign(
        type.sprite_ids.begin() +
            static_cast<std::ptrdiff_t>(kInlineSpriteCapacity),
        type.sprite_ids.end());
  }
  return layout;
}

SpriteFrame composeItemFrameFromLayout(IO::ISpriteSource *src,
                                       const ItemSpriteLayout &layout) {
  if (!src || layout.sprite_count == 0u) {
    return {};
  }
  const int safe_frames = std::max<int>(1, layout.frames);
  const int req_frame =
      ((layout.requested_frame % safe_frames) + safe_frames) % safe_frames;

  std::vector<DecodedGridPart> parts;
  std::vector<int> col_widths;
  std::vector<int> row_heights;
  std::vector<bool> occupied;

  uint8_t use_px = layout.ui_pat_x;
  uint8_t use_py = layout.ui_pat_y;
  uint8_t use_pz = layout.ui_pat_z;
  int use_frame = req_frame;
  bool ok =
      gatherItemPartsFromLayout(src, layout, use_px, use_py, use_pz, use_frame,
                                parts, col_widths, row_heights, occupied);
  if (!ok && (use_px != 0u || use_py != 0u || use_pz != 0u)) {
    use_px = use_py = use_pz = 0u;
    ok = gatherItemPartsFromLayout(src, layout, 0u, 0u, 0u, use_frame, parts,
                                   col_widths, row_heights, occupied);
  }
  if (!ok && safe_frames > 1) {
    for (int f = 0; f < safe_frames && !ok; ++f) {
      if (f == use_frame) {
        continue;
      }
      if (gatherItemPartsFromLayout(src, layout, use_px, use_py, use_pz, f,
                                    parts, col_widths, row_heights, occupied)) {
        use_frame = f;
        ok = true;
      }
    }
  }
  if (!ok) {
    return {};
  }

  // For animated multi-tile sprites, union cell occupancy across all frames so icons never jump.
  const int w = std::max<int>(1, layout.width);
  const int h = std::max<int>(1, layout.height);
  if (safe_frames > 1 && (w > 1 || h > 1)) {
    std::vector<DecodedGridPart> tmp_parts;
    std::vector<int> tmp_cw;
    std::vector<int> tmp_rh;
    std::vector<bool> tmp_occ;
    for (int f = 0; f < safe_frames; ++f) {
      if (f == use_frame) {
        continue;
      }
      if (gatherItemPartsFromLayout(src, layout, use_px, use_py, use_pz, f,
                                    tmp_parts, tmp_cw, tmp_rh, tmp_occ)) {
        for (size_t i = 0; i < occupied.size(); ++i) {
          occupied[i] = occupied[i] || tmp_occ[i];
          if (i < col_widths.size()) {
            col_widths[i] = std::max(col_widths[i], tmp_cw[i]);
          }
          if (i < row_heights.size()) {
            row_heights[i] = std::max(row_heights[i], tmp_rh[i]);
          }
        }
      }
    }
  }

  const auto bounds =
      UiSpriteFactory::computeOccupiedGridBounds(col_widths, row_heights,
                                                 occupied);
  return compositeGridParts(parts, col_widths, row_heights, bounds);
}

UiSpriteAsyncCompositor::UiSpriteAsyncCompositor(
    std::shared_ptr<IO::ISpriteSource> sprite_source)
    : sprite_source_(std::move(sprite_source)) {}

UiSpriteAsyncCompositor::~UiSpriteAsyncCompositor() {
  {
    std::scoped_lock lock(mutex_);
    stop_ = true;
    ++cancel_epoch_;
    high_prio_jobs_.clear();
    normal_prio_jobs_.clear();
    in_flight_keys_.clear();
    completed_.clear();
  }
  cv_.notify_all();
  for (auto &worker : workers_) {
    if (worker.joinable()) {
      worker.join();
    }
  }
  workers_.clear();
  workers_started_.store(false, std::memory_order_release);
}

bool UiSpriteAsyncCompositor::canRunAsync() const noexcept {
  return sprite_source_ != nullptr &&
         sprite_source_->asyncPreviewDecodeMode() !=
             IO::AsyncPreviewDecodeMode::SynchronousOnly;
}

void UiSpriteAsyncCompositor::startWorkersLocked() {
  if (!workers_.empty()) {
    return;
  }
  const size_t thread_count =
      std::clamp<size_t>(std::thread::hardware_concurrency() / 2u, 2u, 8u);
  workers_.reserve(thread_count);
  for (size_t i = 0; i < thread_count; ++i) {
    workers_.emplace_back([this]() { workerLoop(); });
  }
  workers_started_.store(true, std::memory_order_release);
}

void UiSpriteAsyncCompositor::enqueueJob(uint64_t key, JobPayload payload,
                                         bool high_priority) {
  if (!canRunAsync()) {
    return;
  }
  {
    std::scoped_lock lock(mutex_);
    if (stop_ || in_flight_keys_.contains(key)) {
      return;
    }
    startWorkersLocked();

    while (high_prio_jobs_.size() + normal_prio_jobs_.size() >=
           kMaxPendingJobs) {
      if (!normal_prio_jobs_.empty()) {
        in_flight_keys_.erase(normal_prio_jobs_.front().key);
        normal_prio_jobs_.pop_front();
      } else if (!high_prio_jobs_.empty()) {
        in_flight_keys_.erase(high_prio_jobs_.front().key);
        high_prio_jobs_.pop_front();
      } else {
        break;
      }
    }

    in_flight_keys_.insert(key);
    Job job{.key = key, .epoch = cancel_epoch_, .payload = std::move(payload)};
    if (high_priority) {
      high_prio_jobs_.push_back(std::move(job));
    } else {
      normal_prio_jobs_.push_back(std::move(job));
    }
  }
  cv_.notify_one();
}

void UiSpriteAsyncCompositor::enqueueItem(uint64_t key, ItemSpriteLayout layout,
                                          bool high_priority) {
  enqueueJob(key, std::move(layout), high_priority);
}

void UiSpriteAsyncCompositor::enqueueOutfit(uint64_t key,
                                            OutfitComposeSpec spec,
                                            bool high_priority) {
  enqueueJob(key, std::move(spec), high_priority);
}

void UiSpriteAsyncCompositor::drainCompleted(
    std::vector<CompletedFrame> &out) {
  out.clear();
  std::scoped_lock lock(mutex_);
  if (!completed_.empty()) {
    out.swap(completed_);
  }
}

void UiSpriteAsyncCompositor::cancelAll() {
  std::scoped_lock lock(mutex_);
  ++cancel_epoch_;
  high_prio_jobs_.clear();
  normal_prio_jobs_.clear();
  in_flight_keys_.clear();
  completed_.clear();
}

void UiSpriteAsyncCompositor::workerLoop() {
  std::unique_ptr<IO::ISpriteSource> local_reader;
  IO::ISpriteSource *active_source = sprite_source_.get();
  if (sprite_source_->asyncPreviewDecodeMode() ==
      IO::AsyncPreviewDecodeMode::ThreadLocalReaderWorkers) {
    local_reader = sprite_source_->createThreadLocalReader();
    if (local_reader) {
      active_source = local_reader.get();
    }
  }

  for (;;) {
    Job job;
    {
      std::unique_lock lock(mutex_);
      cv_.wait(lock, [this]() {
        return stop_ || !high_prio_jobs_.empty() || !normal_prio_jobs_.empty();
      });
      if (stop_) {
        return;
      }
      if (!high_prio_jobs_.empty()) {
        job = std::move(high_prio_jobs_.front());
        high_prio_jobs_.pop_front();
      } else {
        job = std::move(normal_prio_jobs_.front());
        normal_prio_jobs_.pop_front();
      }
    }

    SpriteFrame frame = std::visit(
        [active_source](const auto &spec) -> SpriteFrame {
          using T = std::decay_t<decltype(spec)>;
          if constexpr (std::is_same_v<T, ItemSpriteLayout>) {
            return composeItemFrameFromLayout(active_source, spec);
          } else {
            return UiOutfitSpriteCompositor::composeFromSpec(active_source,
                                                             spec);
          }
        },
        job.payload);

    {
      std::scoped_lock lock(mutex_);
      if (stop_) {
        return;
      }
      if (job.epoch == cancel_epoch_) {
        in_flight_keys_.erase(job.key);
        completed_.push_back(
            CompletedFrame{.key = job.key, .frame = std::move(frame)});
      }
    }
  }
}

} // namespace MapEditor::Services
