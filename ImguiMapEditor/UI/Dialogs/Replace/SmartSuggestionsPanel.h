#pragma once

#include "UI/Dialogs/Replace/ReplaceDialogTypes.h"
#include "UI/Dialogs/Replace/ReplaceItemGridWidget.h"

namespace MapEditor::UI::Dialogs {

/**
 * Column 3 (SMART SUGGESTIONS) of the Replace Tool.
 * Hosts a shared toolbar (with P01 % score chip toggle), P01 indexing progress
 * bar, the 3 classic Redux tabs (No filter, Similar properties, Exact
 * properties), and the P08 4th tab ("OKLab Hybrid") with Wariant B Match & Sort
 * selectors plus tuning dialog toggle. Clicking results NEVER re-triggers
 * suggestions (Redux parity).
 */
class SmartSuggestionsPanel {
public:
  SmartSuggestionsPanel() = default;
  ~SmartSuggestionsPanel() = default;

  void reset() noexcept;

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
  ReplaceItemGridWidget grid_none_;
  ReplaceItemGridWidget grid_similar_;
  ReplaceItemGridWidget grid_exact_;
  ReplaceItemGridWidget grid_oklab_;
};

} // namespace MapEditor::UI::Dialogs
