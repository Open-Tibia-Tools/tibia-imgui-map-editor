#pragma once

#include "Core/Config.h"
#include "Domain/FluidColorMap.h"
#include "Domain/Position.h"
#include "Services/Properties/PropertyTypes.h"
#include <array>
#include <cstdint>
#include <imgui.h>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
} // namespace Domain

namespace UI::Properties {

inline constexpr std::array<const char *, 4> kDirectionLabels = {
    "North", "East", "South", "West"};

enum class PropertyCommitMode : uint8_t {
  Buffered = 0,       // Modal dialogs: update buffer live, clamp on deactivate/step
  CommitOnDeactivate, // Dockable inspector: commit & clamp on Enter/blur/step
};

struct FieldEditResult {
  bool changed = false;
  bool committed = false;
};

struct NumericInputOptions {
  int32_t step = 1;
  int32_t step_fast = 10;
  float width = 0.0f; // 0 = auto
  const char *tooltip = nullptr;
  bool disabled = false;
  bool clamp_on_commit = true;
  bool request_focus = false;
  const char *id_override = nullptr;
};

struct PositionInputOptions {
  uint32_t map_width = 0;  // 0 = unbounded (up to Config::Map::MAX_SIZE)
  uint32_t map_height = 0; // 0 = unbounded (up to Config::Map::MAX_SIZE)
  bool allow_eyedropper = true;
  bool eyedropper_active = false;
  bool allow_clear = true;
  bool allow_go_to = true;
  bool can_go_to = true;
  const char *go_to_disabled_tooltip =
      "Set a valid in-bounds destination to jump";
  PropertyCommitMode commit_mode = PropertyCommitMode::Buffered;
  bool compact = false;
  bool focus_x = false;
  const char *id_scope = "PosInput";
};

struct PositionInputResult {
  bool changed = false;
  bool committed = false;
  bool pasted = false;
  bool cleared = false;
  bool go_to_requested = false;
  bool pick_on_map_requested = false;
};

struct WritableTextOptions {
  uint16_t max_text_len = 0;
  bool can_read_text = false;
  bool can_write_text = false;
  bool writable_once = false;
  bool allow_dist_read = false;
  PropertyCommitMode commit_mode = PropertyCommitMode::Buffered;
  float default_height = 220.0f;
  bool fill_available_height = false;
  bool request_focus = false;
  const char *id_scope = "WritableText";
};

struct WritableTextResult {
  bool changed = false;
  bool committed = false;
  bool is_active = false;
};

// Strict mouse-hover-only check (never triggers on keyboard focus/nav alone,
// requires ImGuiHoveredFlags_DelayNormal and mouse cursor inside item rect).
[[nodiscard]] bool isLastItemHoveredByMouse(
    ImGuiHoveredFlags extra_flags = ImGuiHoveredFlags_None) noexcept;

// Shows a tooltip strictly on real mouse hover (never auto-pops on focus).
void setPropertyTooltipOnHover(
    std::string_view text,
    ImGuiHoveredFlags extra_flags = ImGuiHoveredFlags_None);

// Mouse-wheel guard helper: returns true if vertical scroll-wheel input is
// occurring while hovering the last item without active focus (so wheel events
// pass cleanly to the parent scrollable panel and never edit fields/combos).
[[nodiscard]] bool isMouseWheelGuardedOnLastItem() noexcept;

// Range-safe integer input honoring PropertyCommitMode without fighting typing.
[[nodiscard]] FieldEditResult
inputIntRange(const char *label, int32_t &value, int32_t min_val,
              int32_t max_val, PropertyCommitMode mode,
              const NumericInputOptions &opts = {});

// Explicit X:/Y:/Z: position input with Ctrl+V coordinate parsing, Paste,
// FE-3 Eyedropper ("Pick destination on map"), Clear, and Go To icon buttons.
[[nodiscard]] PositionInputResult
inputPositionWithPaste(std::optional<Domain::Position> &pos,
                       const PositionInputOptions &opts = {});

// Fluid type combo matching the active server FluidMapping dialect
// (TFS / Canary / SRV), with color swatches, "None" (0) when
// is_fluid_container, and "Unknown (N)" fallback for non-standard IDs.
[[nodiscard]] bool inputFluidType(const char *label, uint16_t &fluid_type,
                                  bool is_fluid_container,
                                  Domain::FluidMapping fluid_mapping,
                                  float width = 0.0f);

// Depot town combo listing map->getTowns(), "Undefined Town (id:X)" fallback
// when missing, and always appending "No Town" (0).
[[nodiscard]] bool inputDepotTown(const char *label, uint32_t &depot_id,
                                  const Domain::ChunkedMap *map,
                                  float width = 0.0f);

// Resizable multiline text box with len / maxTextLen counter and subtle
// "Read-only in game" badge when can_read_text && !can_write_text.
[[nodiscard]] WritableTextResult
inputWritableText(std::string &text, const WritableTextOptions &opts = {});

// Facing direction dropdown (0=North, 1=East, 2=South, 3=West).
[[nodiscard]] bool inputDirectionCombo(const char *label, int32_t &direction,
                                       float width = 0.0f);

// Renders validation errors/warnings in a theme-aware bordered banner.
void renderValidationBanner(
    std::span<const Services::Properties::PropertyValidationIssue> issues);
void renderValidationBanner(
    const Services::Properties::ValidationResult &validation);

} // namespace UI::Properties
} // namespace MapEditor
