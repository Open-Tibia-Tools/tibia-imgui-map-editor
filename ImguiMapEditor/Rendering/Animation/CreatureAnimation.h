#pragma once

#include "IO/Loader/SourceFragments.h"
#include <cstdint>

namespace MapEditor::Rendering {

struct ResolvedCreatureFrame {
  bool use_walking_group = false;
  int frame = 0;
  int frame_count = 1;
};

namespace CreatureAnimation {

inline constexpr int64_t kWalkStepSlowMs = 205;
inline constexpr int64_t kWalkStepMultiMs = 80;

[[nodiscard]] int64_t walkStepMs(int walk_frames) noexcept;

[[nodiscard]] bool isAnimated(const IO::DatItemFragment &outfit_data) noexcept;

[[nodiscard]] ResolvedCreatureFrame
resolveStandingFrame(const IO::DatItemFragment &outfit_data, bool animate,
                     int64_t elapsed_ms) noexcept;

} // namespace CreatureAnimation
} // namespace MapEditor::Rendering
