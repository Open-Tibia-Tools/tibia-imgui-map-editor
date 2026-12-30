#include "UI/Dialogs/ProgressModal.h"

#include "Core/Config.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <imgui.h>
#include <string>
#include <string_view>

namespace MapEditor::UI {

namespace SC = SemanticColors;

ProgressModal::RenderResult ProgressModal::render(
    const Core::UserFeedback::ProgressSnapshot &snapshot,
    bool should_be_open) {
  RenderResult result{};

  if (!should_be_open) {
    Utils::drainPendingPopupModalClose(pending_close_popup_id_,
                                       ImGuiWindowFlags_NoSavedSettings);
    if (is_open_ && !active_popup_id_.empty()) {
      pending_close_popup_id_ = std::move(active_popup_id_);
      active_popup_id_.clear();
      Utils::drainPendingPopupModalClose(pending_close_popup_id_,
                                         ImGuiWindowFlags_NoSavedSettings);
    }
    is_open_ = false;
    return result;
  }

  const std::string safe_title = Utils::escapeImGuiLabel(
      snapshot.title.empty() ? std::string_view("Working")
                             : std::string_view(snapshot.title));
  const std::string desired_popup_id =
      std::format("{}###ProgressModal", safe_title);

  if (Utils::sameImGuiWindowId(pending_close_popup_id_, desired_popup_id)) {
    pending_close_popup_id_.clear();
  }
  Utils::drainPendingPopupModalClose(pending_close_popup_id_,
                                     ImGuiWindowFlags_NoSavedSettings);

  if (!is_open_) {
    active_popup_id_ = desired_popup_id;
    ImGui::OpenPopup(active_popup_id_.c_str());
    is_open_ = true;
  } else {
    if (active_popup_id_ != desired_popup_id) {
      // Keep stable ###ProgressModal identity while updating visible title bar.
      active_popup_id_ = desired_popup_id;
    }
    if (!ImGui::IsPopupOpen(active_popup_id_.c_str())) {
      // Self-healing guard: re-open if evicted from level-0 popup stack.
      ImGui::OpenPopup(active_popup_id_.c_str());
    }
  }

  Typography::ScopedFont body_font(Typography::Role::Body);
  const ImGuiViewport *vp = ImGui::GetMainViewport();
  const ImGuiStyle &style = ImGui::GetStyle();
  const float dpi = std::max(1.0f, style.FontScaleDpi);
  const float modal_w =
      std::min(std::max(440.0f, 440.0f * dpi), vp->WorkSize.x * 0.90f);

  ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Always,
                          ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(modal_w, 0.0f), ImGuiCond_Always);

  constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_AlwaysAutoResize |
                                      ImGuiWindowFlags_NoResize |
                                      ImGuiWindowFlags_NoMove |
                                      ImGuiWindowFlags_NoCollapse |
                                      ImGuiWindowFlags_NoSavedSettings;

  if (ImGui::BeginPopupModal(active_popup_id_.c_str(), nullptr, kFlags)) {
    result.is_open = true;

    const std::string_view stage_text =
        snapshot.stage.empty() ? std::string_view("Working...")
                               : std::string_view(snapshot.stage);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(stage_text.data(),
                           stage_text.data() + stage_text.size());
    ImGui::PopTextWrapPos();

    ImGui::Spacing();

    const float bar_h = std::max(ImGui::GetFrameHeight(), 22.0f * dpi);
    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, SC::ProgressBarFill());

    if (snapshot.determinate) {
      const float clamped =
          std::isfinite(snapshot.fraction)
              ? std::clamp(snapshot.fraction, 0.0f, 1.0f)
              : 0.0f;
      const int pct = static_cast<int>(std::lround(clamped * 100.0f));
      const std::string overlay =
          snapshot.detail.empty()
              ? std::format("{}%", pct)
              : std::format("{}% | {}", pct, snapshot.detail);
      ImGui::ProgressBar(clamped, ImVec2(-1.0f, bar_h), overlay.c_str());
    } else {
      // Negative fraction activates Dear ImGui's animated indeterminate bar;
      // base offset ensures the moving segment is visible immediately on frame 0.
      const float anim = -0.35f - 0.55f * static_cast<float>(ImGui::GetTime());
      ImGui::ProgressBar(anim, ImVec2(-1.0f, bar_h), "");
    }

    ImGui::PopStyleColor();

    if (snapshot.cancellable) {
      ImGui::Spacing();
      ImGui::Separator();
      ImGui::Spacing();

      const char *btn_label =
          snapshot.cancel_requested ? "Cancelling..."
                                    : ICON_FA_XMARK " Cancel";
      const float cancel_w =
          ImGui::CalcTextSize(ICON_FA_XMARK " Cancel").x +
          style.FramePadding.x * 2.0f + 16.0f;
      const float cancelling_w =
          ImGui::CalcTextSize("Cancelling...").x +
          style.FramePadding.x * 2.0f + 16.0f;
      const float btn_w = std::ceil(
          std::max({Config::UI::MODAL_BUTTON_W, cancel_w, cancelling_w}));
      const ImVec2 btn_size(btn_w, ImGui::GetFrameHeight());

      Utils::alignRightCluster(1u, btn_w);
      if (Utils::renderSubtleDismissButton(btn_label, btn_size,
                                           snapshot.cancel_requested)) {
        result.cancel_requested = true;
      }
      Utils::SetTooltipOnHover(
          snapshot.cancel_requested
              ? "Cancellation requested; waiting for current step to finish safely"
              : "Cancel operation (Esc)",
          ImGuiHoveredFlags_AllowWhenDisabled);

      if (!snapshot.cancel_requested && !ImGui::IsWindowAppearing() &&
          ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
          ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        result.cancel_requested = true;
      }
    }

    ImGui::EndPopup();
  }

  return result;
}

} // namespace MapEditor::UI
