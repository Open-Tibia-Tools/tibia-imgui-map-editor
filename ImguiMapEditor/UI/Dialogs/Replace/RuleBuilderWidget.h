#pragma once

#include "Domain/Replace/ReplaceTypes.h"
#include "Services/Replace/RuleModel.h"
#include "UI/Dialogs/Replace/ReplaceDialogTypes.h"
#include "UI/Dialogs/Replace/RuleCellRenderer.h"
#include "UI/Dialogs/Replace/RuleChanceEditor.h"
#include "UI/Widgets/PaletteSlotRenderer.h"
#include "UI/Widgets/PaletteTooltipCard.h"

#include <cstddef>
#include <cstdint>
#include <optional>

namespace MapEditor::UI::Dialogs {

/**
 * Column 2 (RULE BUILDER) of the Replace Tool.
 * Renders the IF FOUND / ACTION / THEN rule table, telemetry badges,
 * inline chance budget bar + scrub + popover, external/internal DnD
 * ("TME_ITEM_DRAG" / "TME_RULE_CELL"), '+' drop slots, and all RMB
 * context menus.
 */
class RuleBuilderWidget {
public:
  RuleBuilderWidget() = default;
  ~RuleBuilderWidget() = default;

  void resetSessionState() noexcept;
  void syncSelection(const ReplaceDialogRenderContext &ctx) noexcept;

  [[nodiscard]] std::optional<size_t> getSelectedRow() const noexcept {
    return selection_ ? std::optional<size_t>{selection_->row} : std::nullopt;
  }

  void emitDeleteSelectedCell(const Services::Replace::RuleModel *model,
                              ReplaceActionList &actions_out) const;
  void emitDuplicateSelectedRow(const Services::Replace::RuleModel *model,
                                ReplaceActionList &actions_out) const;

  void render(const ReplaceDialogRenderContext &ctx,
              ReplaceDialogViewSettings &settings, bool *settings_dirty_out,
              ReplaceActionList &actions_out);

private:
  void clampSelection(const Services::Replace::RuleModel *model) noexcept;
  void selectDefaultCellForRow(size_t row,
                               const Domain::Replace::RuleGroup &group) noexcept;
  void renderHeader(const ReplaceDialogRenderContext &ctx) const;
  void renderToolbar(const ReplaceDialogRenderContext &ctx,
                     ReplaceDialogViewSettings &settings,
                     bool *settings_dirty_out, ReplaceActionList &actions_out);
  void renderColumnHeader(float action_col_w, float left_inset,
                          float table_w) const;
  void renderRowHeader(size_t row, const Domain::Replace::RuleGroup &group,
                       float frame_h, const ReplaceDialogRenderContext &ctx,
                       bool &interactive_clicked_out,
                       ReplaceActionList &actions_out);
  void renderRuleRow(size_t row, const Domain::Replace::RuleGroup &group,
                     float action_col_w, const ReplaceDialogRenderContext &ctx,
                     const ReplaceDialogViewSettings &settings,
                     const PaletteSlotColors &slot_colors, int64_t anim_ms,
                     uint16_t &hovered_item_out,
                     ReplaceActionList &actions_out);
  void renderActionPill(size_t row, const Domain::Replace::RuleGroup &group,
                        ReplaceActionList &actions_out);
  void renderHoverTooltip(const ReplaceDialogRenderContext &ctx,
                          const PaletteSlotColors &slot_colors,
                          uint16_t hovered_item_id, int64_t anim_ms);

  std::optional<RuleCellSelection> selection_{};
  size_t prev_rule_count_ = 0u;
  bool has_synced_rules_ = false;
  RuleCellRemoveTracker remove_tracker_{};
  bool scroll_has_vbar_ = false;
  RuleChanceEditor chance_editor_;
  PaletteTooltipCard tooltip_card_;
};

} // namespace MapEditor::UI::Dialogs
