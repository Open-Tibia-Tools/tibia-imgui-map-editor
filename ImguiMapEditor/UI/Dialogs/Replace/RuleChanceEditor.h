#pragma once

#include "Domain/Replace/ReplaceTypes.h"
#include "UI/Dialogs/Replace/ReplaceDialogTypes.h"

#include <cstddef>
#include <cstdint>
#include <imgui.h>
#include <span>
#include <vector>

namespace MapEditor::UI {
struct PaletteSlotColors;
} // namespace MapEditor::UI

namespace MapEditor::UI::Dialogs {

/**
 * Interactive inline probability editor for RuleBuilderWidget:
 *  - 6px segmented 0..100% budget bar beneath target slots
 *  - Horizontal mouse scrub on per-target '%' labels with single-Undo coalescing
 *  - Anchored ICON_FA_SLIDERS popover with per-target sliders, ICON_FA_LOCK,
 *    [Even Split], [From Brush], [Fill to 100%], and Pattern A [Close] footer.
 */
class RuleChanceEditor {
public:
  RuleChanceEditor() = default;
  ~RuleChanceEditor() = default;

  void reset() noexcept;

  /**
   * Draws a 6px segmented 0..100% probability budget bar beneath a row's targets.
   */
  void renderInlineBudgetBar(size_t row,
                             const Domain::Replace::RuleGroup &group,
                             float width) const;

  /**
   * Draws a scrubbable / clickable percentage label underneath one target slot.
   * Sets `open_popover_out = true` when plain-clicked without dragging.
   */
  void renderTargetPercentPill(size_t row, size_t target_idx,
                               const Domain::Replace::RuleGroup &group,
                               float width, bool dimmed,
                               bool &open_popover_out,
                               ReplaceActionList &actions_out);

  /**
   * Requests opening the anchored live-edit chance popover for `row`.
   */
  void openPopover(size_t row, ImVec2 anchor_pos) noexcept;

  /**
   * Renders the anchored chance popover when open. Call once per frame after rows.
   */
  void renderPopover(const ReplaceDialogRenderContext &ctx,
                     ReplaceActionList &actions_out);

private:
  [[nodiscard]] bool isTargetLocked(size_t idx) const noexcept;
  void toggleTargetLock(size_t idx);
  [[nodiscard]] bool
  queryHasBrushWeightsCached(const ReplaceDialogRenderContext &ctx, size_t row,
                             std::span<const uint16_t> target_ids);
  void renderPopoverTargetRow(size_t idx, uint16_t item_id, float frame_h,
                              const ReplaceDialogRenderContext &ctx,
                              const PaletteSlotColors &slot_colors,
                              std::span<const int32_t> current_probs,
                              ReplaceActionList &actions_out);
  void renderPopoverFooter(const ReplaceDialogRenderContext &ctx,
                           const Domain::Replace::RuleGroup &group,
                           std::span<const int32_t> current_probs,
                           int32_t total, ReplaceActionList &actions_out);

  // Inline horizontal scrub state (coalesced to one Undo snapshot per gesture)
  bool scrubbing_ = false;
  size_t scrub_row_ = 0u;
  size_t scrub_target_idx_ = 0u;
  float scrub_start_x_ = 0.0f;
  int32_t scrub_start_val_ = 0;
  bool scrub_dragged_ = false;
  bool scrub_undo_pushed_ = false;
  std::vector<int32_t> scrub_base_probs_;

  // Anchored popover state
  bool popover_open_requested_ = false;
  bool popover_active_ = false;
  size_t popover_row_ = 0u;
  size_t popover_target_count_ = 0u;
  ImVec2 popover_anchor_{0.0f, 0.0f};
  std::vector<uint8_t> locked_flags_;
  bool popover_slider_undo_pushed_ = false;
  std::vector<int32_t> probs_scratch_;
  std::vector<uint16_t> brush_ids_scratch_;

  // Cached brush-weight availability for the active popover row
  bool brush_weights_cache_valid_ = false;
  bool cached_has_brush_weights_ = false;
  size_t cached_brush_weights_row_ = 0u;
  uint64_t cached_brush_weights_rules_rev_ = 0u;
  uint64_t cached_brush_weights_brush_epoch_ = 0u;
  uint64_t cached_brush_weights_catalog_epoch_ = 0u;
  const void *cached_brush_weights_item_store_ = nullptr;
  const void *cached_brush_weights_registry_ = nullptr;
};

} // namespace MapEditor::UI::Dialogs
