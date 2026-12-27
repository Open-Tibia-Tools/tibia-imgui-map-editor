#include "ConfirmationDialog.h"
#include "UI/Core/Theme.h"
#include "UI/Utils/UIUtils.h"
#include <IconsFontAwesome6.h>
#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <string>
#include <string_view>

namespace MapEditor {
namespace UI {

namespace {

namespace SC = SemanticColors;

constexpr float kMinModalWidth = 360.0f;
constexpr float kMaxModalWidth = 540.0f;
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

void ConfirmationDialog::show(const std::string& title,
                               const std::string& message,
                               const std::string& confirm_label,
                               bool destructive,
                               const std::string& confirm_icon) {
    if (pending_close_title_ == title) {
        pending_close_title_.clear();
    }
    title_ = title;
    message_ = message;
    confirm_label_ = confirm_label;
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

    // Center dialog and cap dimensions so long summaries scroll instead of
    // pushing footer CTAs off-screen.
    ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(kMinModalWidth, 0.0f),
                                        ImVec2(kMaxModalWidth, kMaxModalHeight));

    if (ImGui::BeginPopupModal(title_.c_str(), nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoResize)) {
        const ImGuiStyle& style = ImGui::GetStyle();
        const float icon_w = ImGui::CalcTextSize(ICON_FA_TRIANGLE_EXCLAMATION).x;
        const float inner_max_w =
            std::max(260.0f, kMaxModalWidth - style.WindowPadding.x * 2.0f);
        const float text_col_max_w =
            std::max(220.0f, inner_max_w - icon_w - style.ItemSpacing.x);
        const float measure_wrap_w =
            std::max(200.0f, text_col_max_w - style.ScrollbarSize - 4.0f);
        const ImVec2 msg_size = ImGui::CalcTextSize(
            message_.data(), message_.data() + message_.size(), false,
            measure_wrap_w);

        // Warning icon and message (bounded scrollable body for long summaries)
        ImGui::TextColored(destructive_ ? SC::DangerText() : SC::WarningText(),
                           ICON_FA_TRIANGLE_EXCLAMATION);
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

        // Pattern A right-aligned equal-width cluster: [Confirm] [Cancel]
        const std::string confirm_btn_label =
            buildConfirmButtonLabel(confirm_icon_, confirm_label_);
        const float pad_x = style.FramePadding.x * 2.0f + 16.0f;
        const char* cancel_label = ICON_FA_XMARK " Cancel";
        const float spacing = style.ItemSpacing.x;
        const float avail_w = ImGui::GetContentRegionAvail().x;
        const float desired_w = std::max(
            100.0f,
            std::max(ImGui::CalcTextSize(confirm_btn_label.c_str()).x,
                     ImGui::CalcTextSize(cancel_label).x) +
                pad_x);
        const float max_btn_w = std::max(100.0f, (inner_max_w - spacing) * 0.5f);
        const float button_width = std::min(desired_w, max_btn_w);
        const float frame_h = ImGui::GetFrameHeight();
        const float total_width = button_width * 2.0f + spacing;
        const float start_x = std::max(0.0f, avail_w - total_width);

        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + start_x);

        // Primary / destructive CTA first on left
        const ImVec4 accent = destructive_ ? SC::DANGER : SC::INFO;
        ImGui::PushStyleColor(ImGuiCol_Button, accent);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(accent));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(accent));
        ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(accent));
        if (ImGui::Button(confirm_btn_label.c_str(), ImVec2(button_width, frame_h))) {
            result = Result::Confirmed;
            ImGui::CloseCurrentPopup();
            is_open_ = false;
        }
        ImGui::PopStyleColor(4);
        Utils::SetTooltipOnHover("Confirm action");

        ImGui::SameLine(0.0f, spacing);

        // Neutral dismissal last on right
        if (ImGui::Button(cancel_label, ImVec2(button_width, frame_h))) {
            result = Result::Cancelled;
            ImGui::CloseCurrentPopup();
            is_open_ = false;
        }
        Utils::SetTooltipOnHover("Cancel action (Esc)");

        // Escape to cancel
        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
            !ImGui::IsAnyItemActive() &&
            ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            result = Result::Cancelled;
            ImGui::CloseCurrentPopup();
            is_open_ = false;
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
