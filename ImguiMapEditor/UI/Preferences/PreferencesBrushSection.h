#pragma once

#include "UI/Preferences/PreferencesEditorContext.h"

namespace MapEditor::UI {

/**
 * Renders the "Brushes" section of Preferences -> Editor.
 */
class PreferencesBrushSection {
public:
  void render(const PreferencesEditorContext &ctx) const;

private:
  void renderPaletteAnimationControl(const PreferencesEditorContext &ctx) const;
  void renderBrushBehaviorOptions(const PreferencesEditorContext &ctx) const;
};

} // namespace MapEditor::UI
