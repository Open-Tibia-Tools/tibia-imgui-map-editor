#pragma once

#include "Domain/Replace/ReplaceTypes.h"

namespace MapEditor::UI::Dialogs {

/**
 * Stateless P01 telemetry badge renderer for RuleBuilderWidget rows.
 * Renders compact theme-adaptive badges: [DUP #row], [!GND], and [N hits].
 */
class RuleTelemetryBadges {
public:
  /**
   * Renders active telemetry badges inline from the current ImGui cursor position.
   * When `same_line_before` is true, issues SameLine only if at least one badge
   * is rendered so callers keep deterministic cursor positioning.
   */
  static void render(const Domain::Replace::RuleRowTelemetry &telemetry,
                     Domain::Replace::ReplaceScope scope,
                     bool same_line_before = false,
                     float same_line_spacing = 8.0f);
};

} // namespace MapEditor::UI::Dialogs
