#include "ItemAnimation.h"
#include "Core/Config.h"
#include <algorithm>
#include <cstdlib>

namespace MapEditor {
namespace Rendering {
namespace {

[[nodiscard]] uint64_t hashTilePosition(int tile_x, int tile_y,
                                        int tile_z) noexcept {
  uint64_t h =
      (static_cast<uint64_t>(static_cast<uint32_t>(tile_x)) *
       0x9E3779B185EBCA87ULL) ^
      (static_cast<uint64_t>(static_cast<uint32_t>(tile_y)) *
       0xC2B2AE3D27D4EB4FULL) ^
      (static_cast<uint64_t>(static_cast<uint32_t>(tile_z)) *
       0x165667B19E3779F9ULL);
  h ^= h >> 33;
  h *= 0xFF51AFD7ED558CCDULL;
  h ^= h >> 33;
  h *= 0xC4CEB9FE1A85EC53ULL;
  h ^= h >> 33;
  return h;
}

} // namespace

int64_t ItemAnimation::euclideanModulo(int64_t a, int64_t m) noexcept {
  if (m <= 0) {
    return 0;
  }
  int64_t r = a % m;
  if (r < 0) {
    r += m;
  }
  return r;
}

int64_t ItemAnimation::phaseDuration(
    const std::vector<std::pair<uint32_t, uint32_t>> &durations,
    size_t phase) noexcept {
  if (phase >= durations.size()) {
    return Config::Rendering::LEGACY_ITEM_FRAME_MS;
  }
  const auto &d = durations[phase];
  const uint64_t avg =
      (static_cast<uint64_t>(d.first) + static_cast<uint64_t>(d.second)) / 2u;
  return static_cast<int64_t>(avg);
}

int ItemAnimation::getPingPongPhase(int64_t raw_phase, int frames) noexcept {
  if (frames <= 1) {
    return 0;
  }
  const int64_t cycle = static_cast<int64_t>(frames) * 2 - 2;
  const int64_t mod = euclideanModulo(raw_phase, cycle);
  return static_cast<int>(mod >= frames ? (cycle - mod) : mod);
}

bool ItemAnimation::isAsync(const Domain::ItemType &item) noexcept {
  return item.frames > 1 && item.has_animation_data &&
         !item.frame_durations.empty() && item.animation_mode == 0;
}

int ItemAnimation::getPhaseFromAnimation(
    int frames, bool has_animation_data, uint8_t animation_mode,
    int32_t loop_count, uint8_t start_frame,
    const std::vector<std::pair<uint32_t, uint32_t>> &durations,
    uint32_t total_duration, int64_t global_ms, int tile_x, int tile_y,
    int tile_z) noexcept {
  if (frames <= 1) {
    return 0;
  }

  constexpr int64_t kLegacyStepMs = Config::Rendering::LEGACY_ITEM_FRAME_MS;
  const bool use_explicit = has_animation_data && !durations.empty();
  const bool is_async = use_explicit && (animation_mode == 0);
  const int64_t raw_tile_hash =
      std::llabs(static_cast<int64_t>(tile_x) * 17 +
                 static_cast<int64_t>(tile_y) * 31 +
                 static_cast<int64_t>(tile_z) * 7);
  const int64_t tile_offset = is_async ? raw_tile_hash : 0;

  // Sentinel start_frame values:
  // - 255 (0xFF / -1): automatic/random start phase (DAT AnimPhaseAutomatic / Protobuf randomStartPhase)
  // - 254 (0xFE / -2): random start phase sentinel (AnimPhaseRandom)
  // In synchronized mode (!is_async), sentinels resolve to phase 0 so all
  // tiles and borders stay in exact lockstep without 255/254 % frames bias.
  // In asynchronous mode (is_async), sentinels hash tile position deterministically
  // so neighboring tiles decorrelate across all phases without flickering.
  const bool is_random_sentinel = (start_frame == 255u || start_frame == 254u);
  const int start_phase =
      is_random_sentinel
          ? (is_async
                 ? static_cast<int>(hashTilePosition(tile_x, tile_y, tile_z) %
                                    static_cast<uint64_t>(frames))
                 : 0)
          : ((start_frame > 0) ? (start_frame % frames) : 0);

  const int64_t safe_ms = std::max<int64_t>(0, global_ms);

  // Finite loop termination (loop_count > 0) holds terminal frame (frames - 1)
  if (!use_explicit) {
    const int64_t tick = safe_ms / kLegacyStepMs;
    if (loop_count == -1) {
      return getPingPongPhase(tick + tile_offset + start_phase, frames);
    }
    if (loop_count > 0) {
      const int64_t max_ticks =
          static_cast<int64_t>(loop_count) * static_cast<int64_t>(frames);
      if (tick >= max_ticks) {
        return frames - 1;
      }
    }
    return static_cast<int>(
        euclideanModulo(tick + tile_offset + start_phase, frames));
  }

  const size_t num_phases = durations.size();
  int64_t computed_total = static_cast<int64_t>(total_duration);
  if (computed_total <= 0) {
    computed_total = 0;
    for (size_t i = 0; i < num_phases; ++i) {
      computed_total += phaseDuration(durations, i);
    }
  }
  if (computed_total <= 0) {
    // All durations zero: fall back cleanly to legacy fixed step instead of freezing
    const int64_t tick = safe_ms / kLegacyStepMs;
    return static_cast<int>(
        euclideanModulo(tick + tile_offset + start_phase, frames));
  }

  if (loop_count == -1) {
    // Explicit ping-pong without fixed phase cap: forward 0..N-1 then backward N-2..1
    int64_t cycle_length = computed_total;
    for (size_t i = num_phases > 1 ? num_phases - 1 : 0; i > 1; --i) {
      cycle_length += phaseDuration(durations, i - 1);
    }
    if (cycle_length <= 0) {
      return start_phase;
    }

    int64_t start_offset = 0;
    for (int i = 0; i < start_phase && static_cast<size_t>(i) < num_phases;
         ++i) {
      start_offset += phaseDuration(durations, static_cast<size_t>(i));
    }

    const int64_t time_offset = is_async ? (tile_offset * kLegacyStepMs) : 0;
    int64_t elapsed =
        euclideanModulo(safe_ms + time_offset + start_offset, cycle_length);

    for (size_t i = 0; i < num_phases; ++i) {
      const int64_t dur = phaseDuration(durations, i);
      if (elapsed < dur) {
        return static_cast<int>(i % static_cast<size_t>(frames));
      }
      elapsed -= dur;
    }
    for (size_t i = num_phases > 1 ? num_phases - 1 : 0; i > 1; --i) {
      const size_t phase = i - 1;
      const int64_t dur = phaseDuration(durations, phase);
      if (elapsed < dur) {
        return static_cast<int>(phase % static_cast<size_t>(frames));
      }
      elapsed -= dur;
    }
    return 0;
  }

  if (loop_count > 0) {
    const int64_t max_ms = static_cast<int64_t>(loop_count) * computed_total;
    if (safe_ms >= max_ms) {
      return frames - 1;
    }
  }

  const int64_t time_offset = is_async ? (tile_offset * kLegacyStepMs) : 0;
  int64_t elapsed = euclideanModulo(safe_ms + time_offset, computed_total);

  // Walk starting from start_phase so each phase receives its own duration
  const size_t start_idx =
      static_cast<size_t>(start_phase) % num_phases;
  for (size_t i = 0; i < num_phases; ++i) {
    const size_t phase = (start_idx + i) % num_phases;
    const int64_t dur = phaseDuration(durations, phase);
    if (elapsed < dur) {
      return static_cast<int>(phase % static_cast<size_t>(frames));
    }
    elapsed -= dur;
  }
  return start_phase;
}

int ItemAnimation::getPhase(const Domain::ItemType &item, int64_t global_ms,
                            int tile_x, int tile_y, int tile_z) {
  const int frames = std::max<int>(item.frames, 1);
  return getPhaseFromAnimation(frames, item.has_animation_data,
                               item.animation_mode, item.loop_count,
                               item.start_frame, item.frame_durations,
                               item.total_duration, global_ms, tile_x, tile_y,
                               tile_z);
}

int ItemAnimation::getPhaseFromFrames(
    int frames, int64_t global_ms,
    const std::vector<std::pair<uint32_t, uint32_t>> *durations,
    uint32_t total_dur) noexcept {
  if (frames <= 1) {
    return 0;
  }
  const int64_t safe_ms = std::max<int64_t>(0, global_ms);
  if (durations && !durations->empty() && total_dur > 0) {
    int64_t elapsed = euclideanModulo(safe_ms, total_dur);
    for (size_t phase = 0; phase < durations->size(); ++phase) {
      const int64_t dur = phaseDuration(*durations, phase);
      if (elapsed < dur) {
        return static_cast<int>(phase % static_cast<size_t>(frames));
      }
      elapsed -= dur;
    }
    return 0;
  }
  return static_cast<int>(
      euclideanModulo(safe_ms / Config::Rendering::LEGACY_ITEM_FRAME_MS,
                      frames));
}

} // namespace Rendering
} // namespace MapEditor
