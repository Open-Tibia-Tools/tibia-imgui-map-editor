#include "UnsavedChangesModal.h"
#include "UI/Core/Theme.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <imgui.h>

namespace MapEditor {
namespace UI {

namespace SC = SemanticColors;

void UnsavedChangesModal::show(const std::string& map_name) {
    map_name_ = map_name;
    should_open_ = true;
}

UnsavedChangesModal::Result UnsavedChangesModal::render() {
    Result result = Result::None;

    // Open the modal if requested
    if (should_open_) {
        ImGui::OpenPopup("Unsaved Changes###UnsavedChangesModal");
        should_open_ = false;
        is_open_ = true;
    }

    // Center the modal
    ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));

    if (ImGui::BeginPopupModal("Unsaved Changes###UnsavedChangesModal", nullptr,
                                ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove)) {
        // Warning icon and message
        ImGui::TextColored(SC::WarningText(), ICON_FA_TRIANGLE_EXCLAMATION);
        ImGui::SameLine();
        ImGui::Text("The map \"%s\" has unsaved changes.", map_name_.c_str());
        ImGui::Spacing();
        ImGui::TextUnformatted("Do you want to save before closing?");
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // Buttons - CTA-first: Save (Primary) -> Discard (Secondary) -> Cancel
        const ImGuiStyle& style = ImGui::GetStyle();
        const float pad_x = style.FramePadding.x * 2.0f + 16.0f;
        const char* save_label = ICON_FA_FLOPPY_DISK " Save";
        const char* discard_label = ICON_FA_TRASH " Discard";
        const char* cancel_label = ICON_FA_XMARK " Cancel";
        const float max_label_w = std::max(
            ImGui::CalcTextSize(save_label).x,
            std::max(ImGui::CalcTextSize(discard_label).x,
                     ImGui::CalcTextSize(cancel_label).x));
        const float button_width = std::max(100.0f, max_label_w + pad_x);
        const float spacing = style.ItemSpacing.x;
        const float total_width = button_width * 3.0f + spacing * 2.0f;
        const float start_x =
            std::max(0.0f, (ImGui::GetContentRegionAvail().x - total_width) * 0.5f);

        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + start_x);

        // Primary CTA: Save
        ImGui::PushStyleColor(ImGuiCol_Button, SC::INFO);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::INFO));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::INFO));
        ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::INFO));
        if (ImGui::Button(save_label, ImVec2(button_width, 0))) {
            result = Result::Save;
            if (on_save_) on_save_();
            ImGui::CloseCurrentPopup();
            is_open_ = false;
        }
        ImGui::PopStyleColor(4);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Save changes to disk");

        ImGui::SameLine();

        // Secondary destructive action: Discard
        ImGui::PushStyleColor(ImGuiCol_Button, SC::DANGER);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::DANGER));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::DANGER));
        ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::DANGER));
        if (ImGui::Button(discard_label, ImVec2(button_width, 0))) {
            result = Result::Discard;
            if (on_discard_) on_discard_();
            ImGui::CloseCurrentPopup();
            is_open_ = false;
        }
        ImGui::PopStyleColor(4);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Lose unsaved changes");

        ImGui::SameLine();

        // Neutral dismissal last: Cancel
        if (ImGui::Button(cancel_label, ImVec2(button_width, 0))) {
            result = Result::Cancel;
            ImGui::CloseCurrentPopup();
            is_open_ = false;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Keep editing (Esc)");

        // Allow Escape to cancel
        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
            !ImGui::IsAnyItemActive() &&
            ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            result = Result::Cancel;
            ImGui::CloseCurrentPopup();
            is_open_ = false;
        }

        ImGui::EndPopup();
    } else {
        // Modal was closed externally
        if (is_open_) {
            is_open_ = false;
            result = Result::Cancel;
        }
    }

    return result;
}

} // namespace UI
} // namespace MapEditor
