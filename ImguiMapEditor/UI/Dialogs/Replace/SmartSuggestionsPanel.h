#pragma once

#include "UI/Dialogs/Replace/ReplaceDialogTypes.h"
#include "UI/Dialogs/Replace/ReplaceItemGridWidget.h"

namespace MapEditor::UI::Dialogs {

/**
 * Column 3 (SMART SUGGESTIONS) of the Replace Tool.
 * Hosts a shared toolbar (with P01 % score chip toggle), P01 indexing progress
 * bar, the unified OKLab Hybrid (Auto 2-Pass) Sort selector + tuning dialog
 * toggle button, and a single virtualized results grid. Clicking results NEVER
 * re-triggers suggestions (Redux parity).
 */
class SmartSuggestionsPanel {
public:
  SmartSuggestionsPanel() = default;
  ~SmartSuggestionsPanel() = default;

  void reset() noexcept;
  bool clearMultiSelection() noexcept;

  void render(const ReplaceDialogRenderContext &ctx,
              ReplaceDialogViewSettings &settings,
              bool *settings_dirty_out, ReplaceActionList &actions_out);

private:
  void syncToolbarFromSettings(const ReplaceDialogViewSettings &settings);
  void syncSettingsFromToolbar(ReplaceDialogViewSettings &settings) const;
  void renderIndexingProgressBar(
      const Domain::Replace::VisualIndexingProgress &progress) const;
  void renderOklabControls(const ReplaceDialogRenderContext &ctx,
                           ReplaceActionList &actions_out) const;

  ReplaceGridToolbarState toolbar_{};
  ReplaceItemGridWidget grid_;
};

} // namespace MapEditor::UI::Dialogs
