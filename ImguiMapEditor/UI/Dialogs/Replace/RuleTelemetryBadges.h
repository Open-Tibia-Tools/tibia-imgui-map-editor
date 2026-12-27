#pragma once

#include "Domain/Replace/ReplaceTypes.h"
#include "UI/Dialogs/Replace/ReplaceDialogTypes.h"

namespace MapEditor::UI::Dialogs {

/**
 * Stateless telemetry badge renderer for RuleBuilderWidget rows.
 * Renders compact theme-adaptive badges: [DUP #row], [!GND], [0%],
 * [NO TARGET], and [N hits] / clickable [? hits].
 */
class RuleTelemetryBadges {
public:
  /**
   * Renders active telemetry badges inline from the current ImGui cursor position.
   * When `same_line_before` is true, issues SameLine only if at least one badge
   * is rendered so callers keep deterministic cursor positioning.
   * When `actions_out` is provided, the "? hits" badge in All Map scope is
   * clickable and emits TriggerManualDryRunCountAction.
   */
  static void render(const Domain::Replace::RuleRowTelemetry &telemetry,
                     Domain::Replace::ReplaceScope scope,
                     Domain::Replace::RuleAction action =
                         Domain::Replace::RuleAction::Replace,
                     bool same_line_before = false,
                     float same_line_spacing = 8.0f,
                     ReplaceActionList *actions_out = nullptr);
};

} // namespace MapEditor::UI::Dialogs
