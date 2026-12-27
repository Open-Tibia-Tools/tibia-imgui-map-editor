#pragma once

#include "UI/Core/Theme.h"

#include <imgui.h>

namespace MapEditor::UI::Utils {

struct ScoreTierStyle {
  ImVec4 bg{};
  ImVec4 border{};
  ImVec4 fg{};
};

[[nodiscard]] inline ScoreTierStyle resolveScoreTierStyle(int score_pct) {
  namespace SC = SemanticColors;
  if (score_pct >= 85) {
    const ImVec4 fg = SC::SuccessText();
    return {SC::BadgeBg(SC::SAVED), ImVec4(fg.x, fg.y, fg.z, 0.55f), fg};
  }
  if (score_pct >= 70) {
    const ImVec4 fg = SC::InfoText();
    return {SC::BadgeBg(SC::INFO), ImVec4(fg.x, fg.y, fg.z, 0.55f), fg};
  }
  if (score_pct >= 50) {
    const ImVec4 fg = SC::WarningText();
    return {SC::BadgeBg(SC::WARNING), ImVec4(fg.x, fg.y, fg.z, 0.55f), fg};
  }
  return {SC::FieldTint(SC::MUTED, 0.10f),
          ImGui::GetStyleColorVec4(ImGuiCol_Border), SC::BadgeMutedText()};
}

} // namespace MapEditor::UI::Utils
