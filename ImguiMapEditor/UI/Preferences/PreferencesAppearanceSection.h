#pragma once

#include "UI/Preferences/PreferencesEditorContext.h"

namespace MapEditor::UI {

/**
 * Renders the "Theme & Appearance" section of Preferences -> Editor,
 * including the theme selector and side-by-side Tile / Slot Style preview.
 */
class PreferencesAppearanceSection {
public:
  void render(const PreferencesEditorContext &ctx) const;

private:
  void renderThemeSelector(const PreferencesEditorContext &ctx) const;
  void renderSlotStyleSelector(const PreferencesEditorContext &ctx) const;
};

} // namespace MapEditor::UI
