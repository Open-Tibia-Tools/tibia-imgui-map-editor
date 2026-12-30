#pragma once

#include <string_view>

namespace MapEditor::UI::Widgets {

struct PickModeBannerOptions {
  const char *window_id = "##PickModeBanner";
  const char *icon = nullptr; // Defaults to ICON_FA_CROSSHAIRS when null/empty
  std::string_view prompt;
  const char *cancel_label = "Cancel";
  bool modal_popup_open = false;
  bool handle_escape_key = true;
};

/**
 * Renders a compact top-center floating viewport status banner for active
 * map-picking modes (teleport destination pick, town temple pick, etc.) with
 * a subtle Cancel button and optional Esc-key cancellation.
 * Deduplicates per-frame rendering by `window_id` so multiple views sharing
 * one mode never emit duplicate widgets in the same frame.
 *
 * Returns true when Cancel is clicked or Esc is pressed (when enabled and no
 * modal popup is open).
 */
[[nodiscard]] bool renderPickModeBanner(const PickModeBannerOptions &opts);

} // namespace MapEditor::UI::Widgets
