#include "CreatureAnimation.h"
#include "Rendering/Animation/ItemAnimation.h"
#include <algorithm>

namespace MapEditor::Rendering::CreatureAnimation {

int64_t walkStepMs(int walk_frames) noexcept {
  return (walk_frames > 2) ? kWalkStepMultiMs : kWalkStepSlowMs;
}

bool isAnimated(const IO::DatItemFragment &outfit_data) noexcept {
  if (outfit_data.has_frame_groups) {
    if (outfit_data.idle_frames > 1) {
      return true;
    }
    return !outfit_data.walk_sprite_ids.empty() && outfit_data.walk_frames > 1;
  }
  return outfit_data.frames > 1;
}

ResolvedCreatureFrame
resolveStandingFrame(const IO::DatItemFragment &outfit_data, bool animate,
                     int64_t elapsed_ms) noexcept {
  const int idle_frames = std::max<int>(
      1, outfit_data.has_frame_groups ? outfit_data.idle_frames
                                      : outfit_data.frames);
  if (!animate) {
    return {false, 0, idle_frames};
  }

  const int64_t safe_ms = std::max<int64_t>(0, elapsed_ms);

  if (outfit_data.has_frame_groups) {
    if (outfit_data.idle_frames > 1) {
      const int frame = ItemAnimation::getPhaseFromAnimation(
          outfit_data.idle_frames, outfit_data.has_animation_data,
          outfit_data.animation_mode, outfit_data.loop_count,
          outfit_data.start_frame, outfit_data.frame_durations,
          outfit_data.total_duration, safe_ms);
      return {false, frame, outfit_data.idle_frames};
    }

    if (!outfit_data.walk_sprite_ids.empty() && outfit_data.walk_frames > 1) {
      const int wf = outfit_data.walk_frames;
      const int64_t step_ms = walkStepMs(wf);
      const int frame = static_cast<int>(
          ItemAnimation::euclideanModulo(safe_ms / step_ms, wf));
      return {true, frame, wf};
    }

    return {false, 0, 1};
  }

  // Pre-10.57 single-group outfit
  const int frames = std::max<int>(1, outfit_data.frames);
  if (frames <= 1) {
    return {false, 0, 1};
  }

  if (outfit_data.has_animation_data && !outfit_data.frame_durations.empty()) {
    const int frame = ItemAnimation::getPhaseFromAnimation(
        frames, true, outfit_data.animation_mode, outfit_data.loop_count,
        outfit_data.start_frame, outfit_data.frame_durations,
        outfit_data.total_duration, safe_ms);
    return {false, frame, frames};
  }

  if (outfit_data.animate_always) {
    const int64_t step_ms =
        std::max<int64_t>(1, (1000 + frames / 2) / frames);
    const int frame = static_cast<int>(
        ItemAnimation::euclideanModulo(safe_ms / step_ms, frames));
    return {false, frame, frames};
  }

  // Classic pre-10.50 outfit: 3-frame skips standing frame 0 (alternates 1, 2 at 205ms)
  const int walk_phases = (frames > 2) ? (frames - 1) : 2;
  const int64_t step_ms = walkStepMs(walk_phases);
  const int64_t tick = safe_ms / step_ms;
  const int frame = (frames > 2)
                        ? (1 + static_cast<int>(tick % walk_phases))
                        : static_cast<int>(tick % 2);
  return {false, frame, frames};
}

ResolvedCreatureFrame
resolveWalkingFrame(const IO::DatItemFragment &outfit_data, bool is_walking,
                    bool is_diagonal_pause, int client_version,
                    int64_t step_duration_ms, int64_t walk_elapsed_ms,
                    int64_t global_elapsed_ms) noexcept {
  const int64_t safe_walk_ms = std::max<int64_t>(0, walk_elapsed_ms);
  const int64_t safe_global_ms = std::max<int64_t>(0, global_elapsed_ms);
  const int64_t safe_step_ms = std::max<int64_t>(0, step_duration_ms);

  // Dual FrameGroup (10.57+ / Protobuf)
  const bool has_walk_group = outfit_data.has_frame_groups &&
                              outfit_data.walk_frames > 0 &&
                              !outfit_data.walk_sprite_ids.empty();
  if (outfit_data.has_frame_groups) {
    if (!is_walking || is_diagonal_pause || !has_walk_group) {
      const int idle_frames = std::max<int>(1, outfit_data.idle_frames);
      if (idle_frames > 1) {
        const int frame = ItemAnimation::getPhaseFromAnimation(
            idle_frames, outfit_data.has_animation_data,
            outfit_data.animation_mode, outfit_data.loop_count,
            outfit_data.start_frame, outfit_data.frame_durations,
            outfit_data.total_duration, safe_global_ms);
        return {false, frame, idle_frames};
      }
      return {false, 0, idle_frames};
    }

    const int wf = std::max<int>(1, outfit_data.walk_frames);
    if (wf <= 1) {
      return {true, 0, 1};
    }

    // When actively walking with a known step duration, match OTClient v8
    // continuous foot-delay cadence across tiles instead of resetting per step.
    if (safe_step_ms > 0) {
      const int64_t max_delay = (wf > 2) ? int64_t{120} : kWalkStepSlowMs;
      const int64_t foot_delay =
          std::clamp((safe_step_ms + 20) / wf, int64_t{20}, max_delay);
      const int frame = static_cast<int>(
          ItemAnimation::euclideanModulo(safe_walk_ms / foot_delay, wf));
      return {true, frame, wf};
    }

    if (!outfit_data.walk_frame_durations.empty()) {
      const int frame = ItemAnimation::getPhaseFromAnimation(
          wf, true, outfit_data.walk_animation_mode,
          outfit_data.walk_loop_count, outfit_data.walk_start_frame,
          outfit_data.walk_frame_durations, outfit_data.walk_total_duration,
          safe_walk_ms);
      return {true, frame, wf};
    }

    const int64_t frame_ms = walkStepMs(wf);
    const int frame = static_cast<int>(
        ItemAnimation::euclideanModulo(safe_walk_ms / frame_ms, wf));
    return {true, frame, wf};
  }

  // Single-group outfits (pre-10.57)
  const int frames = std::max<int>(1, outfit_data.frames);
  if (frames <= 1 || !is_walking || is_diagonal_pause) {
    return {false, 0, frames};
  }

  const bool is_enhanced =
      (client_version >= 1050 && client_version < 1057) ||
      outfit_data.has_animation_data;
  if (is_enhanced) {
    const int divisor =
        std::max(1, static_cast<int>(static_cast<double>(frames) / 1.5));
    const int64_t foot_delay =
        std::clamp(safe_step_ms / divisor, int64_t{30}, int64_t{80});
    const int64_t tick = safe_walk_ms / foot_delay;
    const int frame = (frames > 2)
                          ? (1 + static_cast<int>(tick % (frames - 1)))
                          : static_cast<int>(tick % frames);
    return {false, frame, frames};
  }

  // Legacy single-group (< 10.50)
  const int foot_phases = (frames > 2) ? (frames - 1) : frames;
  const int64_t max_delay = (foot_phases > 2) ? int64_t{80} : int64_t{205};
  const int64_t foot_delay =
      std::clamp(safe_step_ms / std::max(1, foot_phases), int64_t{20}, max_delay);
  const int64_t tick = safe_walk_ms / foot_delay;
  const int frame = (frames > 2)
                        ? (1 + static_cast<int>(tick % foot_phases))
                        : static_cast<int>(tick % frames);
  return {false, frame, frames};
}

} // namespace MapEditor::Rendering::CreatureAnimation
