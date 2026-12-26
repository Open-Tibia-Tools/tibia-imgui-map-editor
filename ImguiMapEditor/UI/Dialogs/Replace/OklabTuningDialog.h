#pragma once

#include "Domain/Replace/ReplaceTypes.h"

#include <cstddef>

namespace MapEditor::UI::Dialogs {

struct OklabTuningDialogRenderContext {
  Domain::Replace::OklabTuningParams params{};
  size_t last_rerank_gate_count = 0u;
  size_t oklab_result_count = 0u;
};

struct OklabTuningDialogResult {
  bool params_changed = false;
  Domain::Replace::OklabTuningParams updated_params{};
  bool closed = false;
};

/**
 * Non-modal floating Wariant B tuning window for OKLab Hybrid V2:
 *   - Stage 1: Candidate Retrieval (Match Mode, Min Score, Class Affinity,
 *     Color vs Shape Bias)
 *   - Stage 2: Instant Re-Rank (< 0.05 ms) (Sort Mode, Re-Rank Gate)
 *   - Live Test Options (Badge % Shows, Hard Filter)
 * Every edit emits immediately so the Smart Suggestions grid updates live.
 */
class OklabTuningDialog {
public:
  OklabTuningDialog() = default;
  ~OklabTuningDialog() = default;

  void open() noexcept;
  void close() noexcept;
  void toggle() noexcept;
  void raise() noexcept;

  [[nodiscard]] bool isOpen() const noexcept { return is_open_; }

  [[nodiscard]] OklabTuningDialogResult
  render(const OklabTuningDialogRenderContext &ctx);

private:
  bool renderStage1Section(Domain::Replace::OklabTuningParams &params,
                           float label_col_w, float tag_col_w) const;
  bool renderStage2Section(Domain::Replace::OklabTuningParams &params,
                           size_t last_rerank_gate_count,
                           size_t oklab_result_count,
                           float label_col_w, float tag_col_w) const;
  bool renderLiveTestSection(Domain::Replace::OklabTuningParams &params,
                             float label_col_w) const;
  void renderFooter(Domain::Replace::OklabTuningParams &params,
                    OklabTuningDialogResult &result);

  bool is_open_ = false;
  bool focus_requested_ = false;
  float copied_feedback_seconds_ = 0.0f;
};

} // namespace MapEditor::UI::Dialogs
