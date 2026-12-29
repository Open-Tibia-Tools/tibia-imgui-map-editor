#pragma once

#include "UI/Preferences/PreferencesEditorContext.h"

namespace MapEditor::UI {

/**
 * Renders the "Selection" section of Preferences -> Editor.
 */
class PreferencesSelectionSection {
public:
  void render(const PreferencesEditorContext &ctx) const;

private:
  void renderCoreOptions(Domain::SelectionSettings &settings,
                         const PreferencesEditorContext &ctx) const;
  void renderAutoBorderOptions(Domain::SelectionSettings &settings,
                               const PreferencesEditorContext &ctx) const;
  void renderMagicWandOptions(Domain::SelectionSettings &settings,
                              const PreferencesEditorContext &ctx) const;
};

} // namespace MapEditor::UI
