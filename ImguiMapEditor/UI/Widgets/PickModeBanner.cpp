#include "UI/Widgets/PickModeBanner.h"

#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace MapEditor::UI::Widgets {

bool renderPickModeBanner(const PickModeBannerOptions &opts) {
  namespace SC = SemanticColors;
  const char *window_id =
      (opts.window_id && opts.window_id[0] != '\0') ? opts.window_id
                                                    : "##PickModeBanner";
  if (ImGuiWindow *existing = ImGui::FindWindowByName(window_id);
      existing != nullptr &&
      existing->LastFrameActive == ImGui::GetFrameCount()) {
    return false;
  }

  const char *icon =
      (opts.icon && opts.icon[0] != '\0') ? opts.icon : ICON_FA_CROSSHAIRS;
  const char *cancel_label =
      (opts.cancel_label && opts.cancel_label[0] != '\0') ? opts.cancel_label
                                                          : "Cancel";

  const ImGuiViewport *vp = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(
      ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + 14.0f),
      ImGuiCond_Always, ImVec2(0.5f, 0.0f));
  ImGui::PushStyleColor(ImGuiCol_WindowBg, SC::BadgeBg(SC::INFO));
  ImGui::PushStyleColor(ImGuiCol_Border, SC::INFO);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.5f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f);

  bool cancel_requested = false;
  constexpr ImGuiWindowFlags kFlags =
      ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
      ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
      ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoDocking;
  if (ImGui::Begin(window_id, nullptr, kFlags)) {
    Typography::ScopedFont body_font(Typography::Role::Body);
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(SC::InfoText(), "%s", icon);
    if (!opts.prompt.empty()) {
      ImGui::SameLine(0.0f, 6.0f);
      ImGui::PushStyleColor(ImGuiCol_Text, SC::InfoText());
      ImGui::TextUnformatted(opts.prompt.data(),
                             opts.prompt.data() + opts.prompt.size());
      ImGui::PopStyleColor(1);
    }
    ImGui::SameLine();
    if (Utils::renderSubtleDismissButton(cancel_label, ImVec2(0.0f, 0.0f))) {
      cancel_requested = true;
    }
    Utils::SetTooltipOnHover("Cancel pick mode (Esc)");
  }
  ImGui::End();
  ImGui::PopStyleVar(2);
  ImGui::PopStyleColor(2);

  if (!cancel_requested && opts.handle_escape_key && !opts.modal_popup_open &&
      !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) &&
      ImGui::IsKeyPressed(ImGuiKey_Escape)) {
    cancel_requested = true;
  }
  return cancel_requested;
}

} // namespace MapEditor::UI::Widgets
