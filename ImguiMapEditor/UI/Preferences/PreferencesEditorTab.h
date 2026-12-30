#pragma once

#include "UI/Preferences/PreferencesAppearanceSection.h"
#include "UI/Preferences/PreferencesBrushSection.h"
#include "UI/Preferences/PreferencesEditorContext.h"
#include "UI/Preferences/PreferencesSelectionSection.h"

namespace MapEditor::UI {

/**
 * Coordinates all sections inside the Preferences -> Editor tab.
 */
class PreferencesEditorTab {
public:
  void render(const PreferencesEditorContext &ctx) const;

private:
  void renderStartupSection(const PreferencesEditorContext &ctx) const;
  void renderTypographySection(const PreferencesEditorContext &ctx) const;
  void renderMapSafetySection(const PreferencesEditorContext &ctx) const;
  void renderPropertiesSection(const PreferencesEditorContext &ctx) const;
  void renderPaletteTooltipSection(const PreferencesEditorContext &ctx) const;
  void renderMinimapSection(const PreferencesEditorContext &ctx) const;
  void renderIngamePreviewSection(const PreferencesEditorContext &ctx) const;

  PreferencesAppearanceSection appearance_section_;
  PreferencesBrushSection brush_section_;
  PreferencesSelectionSection selection_section_;
};

} // namespace MapEditor::UI
