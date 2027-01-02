#pragma once

#include "Core/Tooltips/MapCardFilterSlot.h"
#include <algorithm>
#include <array>
#include <cstdint>

namespace MapEditor::Core::Tooltips {

struct MapCardChordResult {
  bool toggle_master = false;
  std::array<uint8_t, 2> toggled_slots{};
  uint8_t toggled_count = 0;

  constexpr void pushSlot(uint8_t slot) noexcept {
    if (toggled_count < toggled_slots.size()) {
      toggled_slots[toggled_count++] = slot;
    }
  }
};

class MapCardChordTracker {
public:
  static constexpr double kMultiDigitWindowSec = 0.280;
  static constexpr double kHoldHudDelaySec = 0.180;
  static constexpr double kPostToggleHudLingerSec = 0.650;

  void onTriggerDown(double now_sec) noexcept {
    if (trigger_held_) {
      return;
    }
    trigger_held_ = true;
    trigger_down_sec_ = now_sec;
    pending_prefix_ = 0u;
    chord_consumed_ = false;
  }

  [[nodiscard]] MapCardChordResult onDigitPressed(uint8_t digit,
                                                    uint8_t max_slot,
                                                    double now_sec) noexcept {
    MapCardChordResult res;
    if (!trigger_held_ || digit > 9u) {
      return res;
    }
    const uint8_t clamped_max =
        std::clamp(max_slot, kMinMapCardSlot, kMaxMapCardSlot);

    if (pending_prefix_ == 0u) {
      if (digit == 0u) {
        return res;
      }
      chord_consumed_ = true;
      if (digit > clamped_max) {
        return res;
      }
      if (static_cast<uint16_t>(digit) * 10u > clamped_max) {
        res.pushSlot(digit);
      } else {
        pending_prefix_ = digit;
        pending_since_sec_ = now_sec;
      }
      return res;
    }

    const uint16_t combined =
        static_cast<uint16_t>(pending_prefix_) * 10u + digit;
    chord_consumed_ = true;
    if (combined >= kMinMapCardSlot && combined <= clamped_max) {
      pending_prefix_ = 0u;
      res.pushSlot(static_cast<uint8_t>(combined));
      return res;
    }

    res.pushSlot(pending_prefix_);
    pending_prefix_ = 0u;
    if (digit != 0u && digit <= clamped_max) {
      if (static_cast<uint16_t>(digit) * 10u > clamped_max) {
        res.pushSlot(digit);
      } else {
        pending_prefix_ = digit;
        pending_since_sec_ = now_sec;
      }
    }
    return res;
  }

  [[nodiscard]] MapCardChordResult onTick(double now_sec) noexcept {
    MapCardChordResult res;
    if (trigger_held_ && pending_prefix_ > 0u &&
        (now_sec - pending_since_sec_) >= kMultiDigitWindowSec) {
      res.pushSlot(pending_prefix_);
      pending_prefix_ = 0u;
    }
    return res;
  }

  [[nodiscard]] MapCardChordResult onTriggerUp(double now_sec) noexcept {
    MapCardChordResult res;
    if (!trigger_held_) {
      return res;
    }
    if (pending_prefix_ > 0u) {
      res.pushSlot(pending_prefix_);
      pending_prefix_ = 0u;
    } else if (!chord_consumed_ &&
               (now_sec - trigger_down_sec_) < kHoldHudDelaySec) {
      res.toggle_master = true;
    }
    trigger_held_ = false;
    chord_consumed_ = false;
    return res;
  }

  void recordHudClick(uint8_t slot) noexcept {
    chord_consumed_ = true;
    last_toggled_slot_ = slot;
  }

  void recordLastToggle(uint8_t slot, bool enabled, double now_sec) noexcept {
    last_toggled_slot_ = slot;
    last_toggled_enabled_ = enabled;
    if ((now_sec - trigger_down_sec_) < kHoldHudDelaySec) {
      last_toggle_sec_ = now_sec;
    }
  }

  void cancel() noexcept {
    trigger_held_ = false;
    chord_consumed_ = false;
    pending_prefix_ = 0u;
  }

  [[nodiscard]] MapCardChordHudState
  buildHudState(double now_sec) const noexcept {
    const bool hold_visible =
        trigger_held_ &&
        (chord_consumed_ || (now_sec - trigger_down_sec_) >= kHoldHudDelaySec);
    const bool linger_visible =
        last_toggled_slot_ != 0u &&
        (now_sec - last_toggle_sec_) < kPostToggleHudLingerSec;
    return MapCardChordHudState{
        .visible = hold_visible || linger_visible,
        .pending_prefix = trigger_held_ ? pending_prefix_ : uint8_t{0u},
        .last_toggled_slot = last_toggled_slot_,
        .last_toggled_enabled = last_toggled_enabled_,
    };
  }

  [[nodiscard]] bool isTriggerHeld() const noexcept { return trigger_held_; }

private:
  bool trigger_held_ = false;
  bool chord_consumed_ = false;
  uint8_t pending_prefix_ = 0u;
  uint8_t last_toggled_slot_ = 0u;
  bool last_toggled_enabled_ = true;
  double trigger_down_sec_ = 0.0;
  double pending_since_sec_ = 0.0;
  double last_toggle_sec_ = -1e9;
};

} // namespace MapEditor::Core::Tooltips
