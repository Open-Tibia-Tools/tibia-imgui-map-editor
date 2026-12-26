#pragma once

#include "Domain/Replace/ReplaceTypes.h"

namespace MapEditor::UI::Dialogs {

struct OklabTuningDialogRenderContext {
  Domain::Replace::SimilarityProfile active_profile =
      Domain::Replace::SimilarityProfile::Balanced;
  Domain::Replace::OklabTuningParams params{};
};

struct OklabTuningDialogResult {
  bool params_changed = false;
  Domain::Replace::OklabTuningParams updated_params{};
  bool closed = false;
};

/**
 * Non-modal floating live tuning window for OKLab Hybrid similarity weights,
 * opaque/transparent class separation, attribute sub-group multipliers, and
 * minimum score threshold. Every slider edit emits immediately for live
 * re-ranking in Smart Suggestions.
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
  bool renderThresholdSection(Domain::Replace::OklabTuningParams &params,
                              float label_col_w, float readout_col_w) const;
  bool renderTransparentSection(Domain::Replace::OklabTuningParams &params,
                                float label_col_w, float readout_col_w) const;
  bool renderOpaqueSection(Domain::Replace::OklabTuningParams &params,
                           float label_col_w, float readout_col_w) const;
  bool renderAttributeSection(Domain::Replace::OklabTuningParams &params,
                              float label_col_w, float readout_col_w) const;
  void renderFooter(Domain::Replace::SimilarityProfile active_profile,
                    Domain::Replace::OklabTuningParams &params,
                    OklabTuningDialogResult &result);

  bool is_open_ = false;
  bool focus_requested_ = false;
  float copied_feedback_seconds_ = 0.0f;
};

} // namespace MapEditor::UI::Dialogs
