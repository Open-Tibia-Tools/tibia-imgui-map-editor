#pragma once

#include "Domain/Replace/ReplaceTypes.h"
#include "Services/Replace/RuleModel.h"
#include "UI/Dialogs/Replace/ReplaceDialogTypes.h"
#include "UI/Dialogs/Replace/RuleChanceEditor.h"
#include "UI/Widgets/PaletteSlotRenderer.h"
#include "UI/Widgets/PaletteTooltipCard.h"

#include <cstddef>
#include <cstdint>
#include <optional>

namespace MapEditor::UI::Dialogs {

/**
 * Column 2 (RULE BUILDER) of the Replace Tool.
 * Renders the IF FOUND / ACTION / THEN rule table, P01 telemetry badges,
 * P02 inline chance budget bar + scrub + popover, external/internal DnD
 * ("TME_ITEM_DRAG" / "TME_RULE_CELL"), D13-safe '+' slots, and all 5 RMB
 * context menus.
 */
class RuleBuilderWidget {
public:
  RuleBuilderWidget() = default;
  ~RuleBuilderWidget() = default;

  void resetSessionState() noexcept;

  void emitDeleteSelectedCell(const Services::Replace::RuleModel *model,
                              ReplaceActionList &actions_out) const;
  void emitDuplicateSelectedRow(const Services::Replace::RuleModel *model,
                                ReplaceActionList &actions_out) const;

  void render(const ReplaceDialogRenderContext &ctx,
              ReplaceDialogViewSettings &settings, bool *settings_dirty_out,
              ReplaceActionList &actions_out);

private:
  struct CellSelection {
    size_t row = 0u;
    Services::Replace::CellColumn column =
        Services::Replace::CellColumn::Source;
    size_t index = 0u;
  };

  void clampSelection(const Services::Replace::RuleModel *model) noexcept;
  void renderToolbar(const ReplaceDialogRenderContext &ctx,
                     ReplaceDialogViewSettings &settings,
                     bool *settings_dirty_out, ReplaceActionList &actions_out);
  void renderColumnHeader() const;
  void renderRuleRow(size_t row, const Domain::Replace::RuleGroup &group,
                     const ReplaceDialogRenderContext &ctx,
                     const ReplaceDialogViewSettings &settings,
                     const PaletteSlotColors &slot_colors, int64_t anim_ms,
                     uint16_t &hovered_item_out,
                     ReplaceActionList &actions_out);
  void renderSourceCell(size_t row, size_t idx, uint16_t item_id,
                        float icon_sz, bool show_labels,
                        const ReplaceDialogRenderContext &ctx,
                        const PaletteSlotColors &slot_colors, int64_t anim_ms,
                        uint16_t &hovered_item_out,
                        ReplaceActionList &actions_out);
  void renderTargetCell(size_t row, size_t idx,
                        const Domain::Replace::RuleGroup &group, float icon_sz,
                        bool show_labels, const ReplaceDialogRenderContext &ctx,
                        const PaletteSlotColors &slot_colors, int64_t anim_ms,
                        uint16_t &hovered_item_out,
                        ReplaceActionList &actions_out);
  void renderAddSlot(size_t row, Services::Replace::DropZone zone,
                     bool remove_mode, float icon_sz,
                     const PaletteSlotColors &slot_colors,
                     ReplaceActionList &actions_out);
  void renderActionPill(size_t row, const Domain::Replace::RuleGroup &group,
                        ReplaceActionList &actions_out);
  void renderNewRuleDropZone(bool empty_rules,
                             const PaletteSlotColors &slot_colors,
                             ReplaceActionList &actions_out);
  void renderHoverTooltip(const ReplaceDialogRenderContext &ctx,
                          const PaletteSlotColors &slot_colors,
                          uint16_t hovered_item_id, int64_t anim_ms);

  std::optional<CellSelection> selection_{};
  RuleChanceEditor chance_editor_;
  PaletteTooltipCard tooltip_card_;
};

} // namespace MapEditor::UI::Dialogs
