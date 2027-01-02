#pragma once

#include "Domain/HotkeyActionIds.h"
#include "Services/ViewSettings.h"
#include <array>
#include <string_view>

namespace MapEditor::Services {

struct ViewOverlayToggleBinding {
  const char *action_id = nullptr;
  bool ViewSettings::*flag = nullptr;
  const char *disabled_reason = nullptr;
};

// Single declarative source of truth binding view-overlay actions to
// ViewSettings flags. SHOW_TOOLTIPS toggles the Map Cards Master Switch;
// SHOW_HOUSES, SHOW_ZONES, SHOW_TOWNS, and SHOW_WAYPOINTS toggle canvas
// tile/shader/indicator overlays (independent of the macro map cards).
// Shared by HotkeyController and MenuBarActionRegistrar.
inline constexpr std::array<ViewOverlayToggleBinding, 5>
    kViewOverlayToggleBindings{{
        {Domain::Actions::SHOW_TOOLTIPS, &ViewSettings::show_tooltips, nullptr},
        {Domain::Actions::SHOW_HOUSES, &ViewSettings::show_houses, nullptr},
        {Domain::Actions::SHOW_ZONES, &ViewSettings::show_zones,
         "Requires a map with a zone system (Canary or TFS)."},
        {Domain::Actions::SHOW_TOWNS, &ViewSettings::show_towns, nullptr},
        {Domain::Actions::SHOW_WAYPOINTS, &ViewSettings::show_waypoints,
         nullptr},
    }};

[[nodiscard]] inline const ViewOverlayToggleBinding *
findViewOverlayToggleBinding(std::string_view action_id) noexcept {
  for (const auto &binding : kViewOverlayToggleBindings) {
    if (binding.action_id && action_id == binding.action_id) {
      return &binding;
    }
  }
  return nullptr;
}

[[nodiscard]] inline bool
handleViewOverlayToggleAction(std::string_view action_id,
                              ViewSettings &settings) noexcept {
  if (const auto *binding = findViewOverlayToggleBinding(action_id);
      binding && binding->flag) {
    settings.*(binding->flag) = !(settings.*(binding->flag));
    return true;
  }
  return false;
}

} // namespace MapEditor::Services
