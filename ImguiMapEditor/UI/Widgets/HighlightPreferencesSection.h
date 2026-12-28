#pragma once

#include "Core/HighlightSettings.h"

namespace MapEditor::UI::Widgets {

/**
 * Renders the "Highlighting & Previews" CollapsingHeader inside
 * Preferences -> Editor.
 *
 * - Classic mode renders ONLY the mode toggle (zero Modern sub-controls).
 * - Modern mode renders curated color presets, RGB-only custom picker,
 *   inline square reset icon button, pulse animation and translucent brush
 *   preview toggles, and a live Dark Cave vs Bright Snow split preview card
 *   drawn via ImDrawList.
 *
 * Returns true when a change should be persisted immediately via
 * SettingsRegistry (clicks, checkboxes, or ColorEdit3 deactivation).
 */
[[nodiscard]] bool
renderHighlightPreferencesSection(Core::HighlightSettings &settings);

} // namespace MapEditor::UI::Widgets
