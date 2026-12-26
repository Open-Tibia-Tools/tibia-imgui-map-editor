#pragma once

#include "Services/Selection/BulkSpawnOperations.h"
#include <cstddef>
#include <cstdint>
#include <string>

namespace MapEditor::UI {

/**
 * Pure ImGui modal dialog for Selection bulk spawn operations
 * ("Change Spawn Size" and "Change Spawn Timer").
 *
 * Uses Pattern A right-aligned equal-width/height footer: [Apply] [Cancel],
 * global Verdana typography (Body + Small), ASCII-safe text, Enter/Esc
 * keyboard ergonomics, and deferred popup-close draining on reset().
 */
class BulkSpawnValueDialog {
public:
  enum class Result : uint8_t {
    None = 0,
    Confirmed,
    Cancelled,
  };

  enum class ValueHintKind : uint8_t {
    None = 0,
    SpawnRadiusArea,
    SpawnTimerSeconds,
  };

  struct Options {
    std::string title;
    std::string summary;
    std::string field_label;
    std::string input_tooltip;
    int32_t min_value = Services::Selection::kMinSpawnSize;
    int32_t max_value = Services::Selection::kDefaultMaxSpawnSize;
    int32_t initial_value = Services::Selection::kMinSpawnSize;
    bool values_differ = false;
    ValueHintKind hint_kind = ValueHintKind::None;

    // Optional OTBM5 split-spawn radius target selector (Spawn Size only)
    bool show_split_target_selector = false;
    Services::Selection::BulkSpawnSizeTarget initial_target =
        Services::Selection::BulkSpawnSizeTarget::Both;
    size_t monster_spawn_count = 0;
    size_t npc_spawn_count = 0;
    int32_t monster_initial_value = Services::Selection::kMinSpawnSize;
    int32_t npc_initial_value = Services::Selection::kMinSpawnSize;
    bool monster_values_differ = false;
    bool npc_values_differ = false;

    // Optional Canary weighted alternatives checkbox (Spawn Timer only)
    size_t alternative_monster_count = 0;
    bool initial_include_alternatives = false;
  };

  void open(Options options);
  void reset() noexcept;

  [[nodiscard]] Result render();

  [[nodiscard]] bool isOpen() const noexcept {
    return is_open_ || should_open_;
  }
  [[nodiscard]] int32_t getValue() const noexcept { return value_; }
  void setValue(int32_t value) noexcept;

  [[nodiscard]] Services::Selection::BulkSpawnSizeTarget
  getSizeTarget() const noexcept {
    return size_target_;
  }
  void setSizeTarget(Services::Selection::BulkSpawnSizeTarget target) noexcept;

  [[nodiscard]] bool includeAlternatives() const noexcept {
    return include_alternatives_;
  }
  void setIncludeAlternatives(bool include) noexcept {
    include_alternatives_ =
        options_.alternative_monster_count > 0u && include;
  }

  [[nodiscard]] bool valuesDiffer() const noexcept {
    return current_values_differ_;
  }
  [[nodiscard]] const Options &getOptions() const noexcept { return options_; }

  // Deterministic programmatic triggers for headless UI tests
  void requestConfirmForTest() noexcept {
    if (is_open_ || should_open_) {
      pending_test_result_ = Result::Confirmed;
    }
  }
  void requestCancelForTest() noexcept {
    if (is_open_ || should_open_) {
      pending_test_result_ = Result::Cancelled;
    }
  }

private:
  void applyTargetDefaults(
      Services::Selection::BulkSpawnSizeTarget target) noexcept;
  void renderSplitTargetOption(Services::Selection::BulkSpawnSizeTarget target,
                               bool enabled);
  void renderFooterButtons(bool &apply_clicked, bool &cancel_clicked) const;

  bool should_open_ = false;
  bool is_open_ = false;
  bool focus_input_on_open_ = false;
  Result pending_test_result_ = Result::None;
  Options options_{};
  int32_t value_ = Services::Selection::kMinSpawnSize;
  bool current_values_differ_ = false;
  Services::Selection::BulkSpawnSizeTarget size_target_ =
      Services::Selection::BulkSpawnSizeTarget::Both;
  bool include_alternatives_ = false;
  std::string alternatives_checkbox_label_;
  std::string pending_close_title_;
};

} // namespace MapEditor::UI
