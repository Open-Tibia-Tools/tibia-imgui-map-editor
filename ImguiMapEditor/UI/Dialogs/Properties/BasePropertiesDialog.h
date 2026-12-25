#pragma once
#include <algorithm>
#include <functional>
#include <string>
#include <imgui.h>
#include "Core/Config.h"
#include "UI/Core/Theme.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

namespace MapEditor::UI {

/**
 * Base class for non-modal properties windows to enforce consistent look and
 * feel and reduce code duplication. Handles the window shell, state management,
 * and Pattern A right-aligned Save/Cancel buttons.
 */
class BasePropertiesDialog {
public:
    using SaveCallback = std::function<void()>;

    virtual ~BasePropertiesDialog() = default;

    /**
     * Programmatically close the dialog and clear all entity references.
     */
    void close() {
        is_open_ = false;
        onClose();
    }

    /**
     * Render the dialog. Call each frame.
     * @param title Window title
     * @param min_size Minimum window size (default: auto)
     */
    void render(const char* title, const ImVec2& min_size = ImVec2(0, 0)) {
        if (!is_open_) return;

        if (min_size.x > 0 || min_size.y > 0) {
            ImGui::SetNextWindowSize(min_size, ImGuiCond_FirstUseEver);
        }

        if (ImGui::Begin(title, &is_open_, ImGuiWindowFlags_AlwaysAutoResize)) {
            // Derived class renders specific content (may close dialog if target became stale)
            renderContent();

            if (is_open_) {
                ImGui::Separator();

                // Pattern A footer: right-aligned equal-width/height [Save] [Cancel]
                const ImGuiStyle& style = ImGui::GetStyle();
                constexpr const char* kSaveLabel = ICON_FA_FLOPPY_DISK " Save";
                constexpr const char* kCancelLabel = ICON_FA_XMARK " Cancel";
                const float pad_x = style.FramePadding.x * 2.0f + 16.0f;
                const float button_width = std::max(
                    Config::UI::DIALOG_BUTTON_WIDTH,
                    std::max(ImGui::CalcTextSize(kSaveLabel).x,
                             ImGui::CalcTextSize(kCancelLabel).x) + pad_x);
                const float button_height = ImGui::GetFrameHeight();
                const ImVec2 button_size(button_width, button_height);
                const float spacing = style.ItemSpacing.x;
                const float total_width = button_width * 2.0f + spacing;
                const float avail_width = ImGui::GetContentRegionAvail().x;
                if (avail_width > total_width) {
                    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (avail_width - total_width));
                }

                // Primary CTA on left
                const ImVec4 accent = SemanticColors::INFO;
                ImGui::PushStyleColor(ImGuiCol_Button, accent);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SemanticColors::Lighten(accent));
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, SemanticColors::Darken(accent));
                ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::AccentButtonText(accent));
                if (ImGui::Button(kSaveLabel, button_size)) {
                    if (onSave() && save_callback_) {
                        save_callback_();
                    }
                    is_open_ = false;
                }
                ImGui::PopStyleColor(4);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Save changes");

                ImGui::SameLine(0.0f, spacing);

                // Neutral dismissal strictly rightmost
                if (ImGui::Button(kCancelLabel, button_size)) {
                    is_open_ = false;
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Discard changes");

                if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
                    !ImGui::IsAnyItemActive() &&
                    ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                    is_open_ = false;
                }
            }
        }
        ImGui::End();

        if (!is_open_) {
            onClose();
        }
    }

    [[nodiscard]] bool isOpen() const noexcept { return is_open_; }

protected:
    /**
     * Implement this to render the specific form fields.
     */
    virtual void renderContent() = 0;

    /**
     * Implement this to apply changes to the underlying object.
     * Called when "Save" is clicked.
     * @return true if changes were persisted and save_callback_ should fire.
     */
    virtual bool onSave() = 0;

    /**
     * Called when the dialog is closed (either via Save, Cancel, Window X, or close()).
     * Useful for clearing pointers to avoid dangling references.
     */
    virtual void onClose() {
        save_callback_ = nullptr;
    }

    bool is_open_ = false;
    SaveCallback save_callback_;
};

} // namespace MapEditor::UI
