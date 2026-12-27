#include "ConfirmationDialog.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <format>
#include <imgui.h>
#include <string>
#include <string_view>

namespace MapEditor {
namespace UI {

namespace {

namespace SC = SemanticColors;

constexpr float kMinModalWidth = 360.0f;
constexpr float kMaxModalWidth = 540.0f;
constexpr float kMaxThreeButtonModalWidth = 620.0f;
constexpr float kMaxModalHeight = 460.0f;
constexpr float kMaxInlineMessageHeight = 260.0f;

[[nodiscard]] std::string buildConfirmButtonLabel(std::string_view icon,
                                                  std::string_view label) {
  const std::string_view base = label.empty() ? std::string_view("OK") : label;
  if (icon.empty()) {
    return std::string(base);
  }
  std::string out;
  out.reserve(icon.size() + base.size() + 1u);
  out.append(icon);
  if (icon.back() != ' ' && base.front() != ' ') {
    out.push_back(' ');
  }
  out.append(base);
  return out;
}

} // namespace

void ConfirmationDialog::show(const std::string &title,
                              const std::string &message,
                              const std::string &confirm_label,
                              bool destructive,
                              const std::string &cancel_label,
                              const std::string &extra_action_label,
                              const std::string &confirm_icon) {
  if (pending_close_title_ == title) {
    pending_close_title_.clear();
  }
  title_ = title;
  message_ = message;
  confirm_label_ = confirm_label.empty() ? std::string("OK") : confirm_label;
  cancel_label_ = cancel_label.empty() ? std::string("Cancel") : cancel_label;
  extra_action_label_ = extra_action_label;
  confirm_icon_ = confirm_icon;
  destructive_ = destructive;
  should_open_ = true;
}

ConfirmationDialog::Result ConfirmationDialog::render() {
  Utils::drainPendingPopupModalClose(pending_close_title_);

  if (!should_open_ && !is_open_) {
    return Result::None;
  }

  Result result = Result::None;

  if (should_open_) {
    ImGui::OpenPopup(title_.c_str());
    should_open_ = false;
    is_open_ = true;
  }

  const bool has_extra = !extra_action_label_.empty();
  const float max_modal_w =
      has_extra ? kMaxThreeButtonModalWidth : kMaxModalWidth;

  // Center dialog and cap dimensions so long summaries scroll instead of
  // pushing footer CTAs off-screen.
  const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
  ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSizeConstraints(ImVec2(kMinModalWidth, 0.0f),
                                      ImVec2(max_modal_w, kMaxModalHeight));

  if (ImGui::BeginPopupModal(
          title_.c_str(), nullptr,
          ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoResize)) {
    {
      Typography::ScopedFont body_font(Typography::Role::Body);

      const ImGuiStyle &style = ImGui::GetStyle();
      const float icon_w = ImGui::CalcTextSize(ICON_FA_TRIANGLE_EXCLAMATION).x;
      const float inner_max_w =
          std::max(260.0f, max_modal_w - style.WindowPadding.x * 2.0f);
      const float text_col_max_w =
          std::max(220.0f, inner_max_w - icon_w - style.ItemSpacing.x);
      const float measure_wrap_w =
          std::max(200.0f, text_col_max_w - style.ScrollbarSize - 4.0f);
      const ImVec2 msg_size = ImGui::CalcTextSize(
          message_.data(), message_.data() + message_.size(), false,
          measure_wrap_w);

      // Warning icon and message (bounded scrollable body for long summaries)
      ImGui::TextColored(destructive_ ? SC::DangerText() : SC::WarningText(),
                         "%s", ICON_FA_TRIANGLE_EXCLAMATION);
      ImGui::SameLine();

      if (msg_size.y > kMaxInlineMessageHeight) {
        if (ImGui::BeginChild("##ConfirmMessageScroll",
                              ImVec2(text_col_max_w, kMaxInlineMessageHeight),
                              ImGuiChildFlags_None)) {
          ImGui::PushTextWrapPos(0.0f);
          ImGui::TextUnformatted(message_.data(),
                                 message_.data() + message_.size());
          ImGui::PopTextWrapPos();
        }
        ImGui::EndChild();
      } else {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + text_col_max_w);
        ImGui::TextUnformatted(message_.data(),
                               message_.data() + message_.size());
        ImGui::PopTextWrapPos();
      }

      ImGui::Spacing();
      ImGui::Separator();
      ImGui::Spacing();

      // Pattern A right-aligned equal-width cluster:
      // [Confirm] [Extra (optional)] [Cancel]
      const float pad_x = style.FramePadding.x * 2.0f + 16.0f;
      const std::string confirm_btn_label =
          buildConfirmButtonLabel(confirm_icon_, confirm_label_);
      const std::string cancel_text =
          std::format("{} {}", ICON_FA_XMARK, cancel_label_);

      float widest = std::max(ImGui::CalcTextSize(confirm_btn_label.c_str()).x,
                              ImGui::CalcTextSize(cancel_text.c_str()).x);
      if (has_extra) {
        widest = std::max(widest,
                          ImGui::CalcTextSize(extra_action_label_.c_str()).x);
      }
      const float spacing = style.ItemSpacing.x;
      const int button_count = has_extra ? 3 : 2;
      const float desired_w = std::max(100.0f, widest + pad_x);
      const float max_btn_w = std::max(
          100.0f, (inner_max_w - spacing * static_cast<float>(button_count - 1)) /
                      static_cast<float>(button_count));
      const float button_width = std::min(desired_w, max_btn_w);
      const float frame_h = ImGui::GetFrameHeight();
      const float total_width =
          button_width * static_cast<float>(button_count) +
          spacing * static_cast<float>(button_count - 1);
      const float start_x =
          std::max(0.0f, ImGui::GetContentRegionAvail().x - total_width);

      ImGui::SetCursorPosX(ImGui::GetCursorPosX() + start_x);

      // 1. Primary / destructive CTA on the left
      const ImVec4 accent = destructive_ ? SC::DANGER : SC::INFO;
      ImGui::PushStyleColor(ImGuiCol_Button, accent);
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(accent));
      ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(accent));
      ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(accent));
      if (ImGui::Button(confirm_btn_label.c_str(),
                        ImVec2(button_width, frame_h))) {
        result = Result::Confirmed;
        ImGui::CloseCurrentPopup();
        is_open_ = false;
      }
      ImGui::PopStyleColor(4);
      Utils::SetTooltipOnHover("Confirm action");

      // 2. Optional middle secondary utility button (e.g. "Go To Conflict")
      if (has_extra) {
        ImGui::SameLine(0.0f, spacing);
        if (ImGui::Button(extra_action_label_.c_str(),
                          ImVec2(button_width, frame_h))) {
          result = Result::ExtraAction;
          ImGui::CloseCurrentPopup();
          is_open_ = false;
        }
        Utils::SetTooltipOnHover(extra_action_label_);
      }

      // 3. Subtle neutral escape / cancel button strictly last on the right
      ImGui::SameLine(0.0f, spacing);
      ImVec4 cancel_bg = ImGui::GetStyleColorVec4(ImGuiCol_Button);
      cancel_bg.w *= 0.45f;
      ImGui::PushStyleColor(ImGuiCol_Button, cancel_bg);
      ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
      if (ImGui::Button(cancel_text.c_str(), ImVec2(button_width, frame_h))) {
        result = Result::Cancelled;
        ImGui::CloseCurrentPopup();
        is_open_ = false;
      }
      ImGui::PopStyleVar(1);
      ImGui::PopStyleColor(1);
      Utils::SetTooltipOnHover("Cancel action (Esc)");

      // Safe Esc -> Cancelled
      if (result == Result::None &&
          ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
          !ImGui::IsAnyItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        result = Result::Cancelled;
        ImGui::CloseCurrentPopup();
        is_open_ = false;
      }
    }

    ImGui::EndPopup();
  } else if (is_open_) {
    is_open_ = false;
    result = Result::Cancelled;
  }

  return result;
}

} // namespace UI
} // namespace MapEditor
