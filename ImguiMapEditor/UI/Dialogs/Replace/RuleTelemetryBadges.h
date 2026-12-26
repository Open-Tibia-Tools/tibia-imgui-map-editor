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
   * Computes total horizontal width required to render active badges on one line.
   */
  [[nodiscard]] static float
  measureWidth(const Domain::Replace::RuleRowTelemetry &telemetry,
               Domain::Replace::ReplaceScope scope);

  /**
   * Renders active telemetry badges inline from the current ImGui cursor position.
   */
  static void render(const Domain::Replace::RuleRowTelemetry &telemetry,
                     Domain::Replace::ReplaceScope scope);
};

} // namespace MapEditor::UI::Dialogs
