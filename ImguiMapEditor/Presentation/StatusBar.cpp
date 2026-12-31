#include "Presentation/StatusBar.h"

#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <imgui_internal.h>

namespace MapEditor::Presentation {

void StatusBar::render(const StatusBarContext &ctx) {
  if (ctx.feedback != nullptr) {
    (void)ctx.feedback->syncStatusSnapshot(cached_status_version_,
                                           cached_status_);
  } else {
    cached_status_version_ = 0u;
    cached_status_.reset();
  }

  UI::Typography::ScopedFont body_font(UI::Typography::Role::Body);
  constexpr float kPadY = 3.0f;
  const float bar_h = std::ceil(ImGui::GetFrameHeight() + kPadY * 2.0f);

  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, kPadY));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);

  constexpr ImGuiWindowFlags kBarFlags =
      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
      ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNavFocus |
      ImGuiWindowFlags_NoBringToFrontOnFocus;

  if (ImGui::BeginViewportSideBar(kWindowName, ImGui::GetMainViewport(),
                                  ImGuiDir_Down, bar_h, kBarFlags)) {
    const float inner_h = std::max(1.0f, bar_h - kPadY * 2.0f);
    const ImVec2 content_min = ImGui::GetCursorScreenPos();
    const float avail_w = std::max(0.0f, ImGui::GetContentRegionAvail().x);
    const float text_y =
        ImGui::GetCursorPosY() +
        std::max(0.0f, (inner_h - ImGui::GetTextLineHeight()) * 0.5f);

    const char *icon = ICON_FA_CIRCLE_CHECK;
    ImVec4 icon_col = SemanticColors::MutedText();
    std::string_view text = ctx.baseline_text.empty()
                                ? std::string_view("Ready")
                                : ctx.baseline_text;
    if (cached_status_.has_value()) {
      icon = UI::Utils::severityIcon(cached_status_->severity);
      icon_col = UI::Utils::severityTextColor(cached_status_->severity);
      text = cached_status_->summary;
    }

    if (avail_w > 4.0f) {
      const float full_w =
          ImGui::CalcTextSize(icon).x + 6.0f +
          ImGui::CalcTextSize(text.data(), text.data() + text.size()).x;

      ImGui::PushClipRect(
          content_min,
          ImVec2(content_min.x + avail_w, content_min.y + bar_h), true);
      ImGui::SetCursorPosY(text_y);
      ImGui::TextColored(icon_col, "%s", icon);
      ImGui::SameLine(0.0f, 6.0f);
      ImGui::TextUnformatted(text.data(), text.data() + text.size());
      ImGui::PopClipRect();

      if (full_w > avail_w &&
          ImGui::IsWindowHovered(
              ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
          ImGui::IsMouseHoveringRect(
              content_min,
              ImVec2(content_min.x + avail_w, content_min.y + inner_h))) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 36.0f);
        ImGui::TextUnformatted(text.data(), text.data() + text.size());
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
      }
    }
  }
  ImGui::End();
  ImGui::PopStyleVar(3);
}

} // namespace MapEditor::Presentation
