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

} // namespace MapEditor::Rendering::CreatureAnimation
