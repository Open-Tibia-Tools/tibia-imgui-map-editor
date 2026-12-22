#include "ConfirmationDialog.h"
#include "UI/Core/Theme.h"
#include "UI/Utils/UIUtils.h"
#include <IconsFontAwesome6.h>
#include <algorithm>
#include <imgui.h>

namespace MapEditor {
namespace UI {

namespace SC = SemanticColors;

void ConfirmationDialog::show(const std::string& title,
                               const std::string& message,
                               const std::string& confirm_label,
                               bool destructive) {
    if (pending_close_title_ == title) {
        pending_close_title_.clear();
    }
    title_ = title;
    message_ = message;
    confirm_label_ = confirm_label;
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

    // Center dialog
    ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));

    if (ImGui::BeginPopupModal(title_.c_str(), nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoResize)) {
        // Warning icon and message
        ImGui::TextColored(destructive_ ? SC::DangerText() : SC::WarningText(),
                           ICON_FA_TRIANGLE_EXCLAMATION);
        ImGui::SameLine();
        ImGui::TextWrapped("%s", message_.c_str());

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // Pattern A right-aligned equal-width cluster: [Confirm] [Cancel]
        const ImGuiStyle& style = ImGui::GetStyle();
        const float pad_x = style.FramePadding.x * 2.0f + 16.0f;
        const char* cancel_label = ICON_FA_XMARK " Cancel";
        const float button_width = std::max(
            100.0f,
            std::max(ImGui::CalcTextSize(confirm_label_.c_str()).x,
                     ImGui::CalcTextSize(cancel_label).x) +
                pad_x);
        const float spacing = style.ItemSpacing.x;
        const float total_width = button_width * 2.0f + spacing;
        const float start_x =
            std::max(0.0f, ImGui::GetContentRegionAvail().x - total_width);

        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + start_x);

        // Primary / destructive CTA first on left
        const ImVec4 accent = destructive_ ? SC::DANGER : SC::INFO;
        ImGui::PushStyleColor(ImGuiCol_Button, accent);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(accent));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(accent));
        ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(accent));
        if (ImGui::Button(confirm_label_.c_str(), ImVec2(button_width, 0))) {
            result = Result::Confirmed;
            ImGui::CloseCurrentPopup();
            is_open_ = false;
        }
        ImGui::PopStyleColor(4);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Confirm action");
        }

        ImGui::SameLine();

        // Neutral dismissal last on right
        if (ImGui::Button(cancel_label, ImVec2(button_width, 0))) {
            result = Result::Cancelled;
            ImGui::CloseCurrentPopup();
            is_open_ = false;
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Cancel action (Esc)");
        }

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
