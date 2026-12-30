#include "UI/Dialogs/ClientConfiguration/ClientConfigurationDialog.h"
#include "UI/Dialogs/ClientConfiguration/ClientPropertyEditorInternal.h"
#include "Services/ClientConfig/IClientConfigEditorModel.h"
#include "UI/Core/Theme.h"
#include "UI/Utils/UIUtils.h"
#include "Utils/PathUtf8.h"
#include <IconsFontAwesome6.h>
#include <algorithm>
#include <array>
#include <cfloat>
#include <filesystem>
#include <format>
#include <imgui.h>
#include <string>

namespace MapEditor {
namespace UI {

namespace {

constexpr const char* kMainModalId = "Client Configuration###ClientConfigModal";
constexpr const char* kUnsavedModalId = "Unsaved Changes###ClientConfigUnsavedModal";
constexpr const char* kConfirmDeleteModalId = "Confirm Delete###ConfirmDeleteModal";
constexpr const char* kCustomVersionModalId = "Custom Client Version###CustomVersionModal";
constexpr const char* kExportModalId = "Export Client Profile###ExportProfileModal";

[[nodiscard]] std::string validationModalPopupId(
    const Services::ClientConfig::IClientConfigEditorModel& model) {
    const std::string_view title =
        Services::ClientConfig::clientConfigErrorTitle(model.validationErrorContext());
    return std::format("{}###ValidationErrorModal", title);
}

std::string sanitizeFilename(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (const char ch : raw) {
        if (MapEditor::Utils::isOsIllegalFilenameChar(ch)) {
            continue;
        }
        out.push_back(ch == ' ' ? '_' : ch);
    }
    while (!out.empty() && out.back() == '.') {
        out.pop_back();
    }
    return out.empty() ? "client_profile" : out;
}

} // namespace

void ClientConfigurationDialog::render(Services::ClientConfig::IClientConfigEditorModel& model) {
    const auto st = model.status();
    if (!st.is_open) {
        was_open_ = false;
        resetSubModalState();
        escape_guard_.reset();
        file_dialog_owner_.cancelPending();
        property_editor_.cancelPendingFileDialogs();
        return;
    }

    const bool just_opened = !was_open_;
    was_open_ = true;

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 init_size(std::min(1120.0f, vp->WorkSize.x * 0.90f),
                           std::min(740.0f, vp->WorkSize.y * 0.90f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(860.0f, 520.0f), ImVec2(FLT_MAX, FLT_MAX));
    Utils::prepareCenteredDialogWindow(init_size, just_opened,
                                       ImGuiCond_Appearing, ImGuiCond_Appearing);

    bool keep_open = true;
    const bool sub_open_before = isAnySubDialogOpen();
    if (ImGui::Begin(kMainModalId, &keep_open, Utils::kWorkDialogWindowFlags)) {
        ImGui::BeginDisabled(sub_open_before);
        const bool popup_open =
            sub_open_before ||
            ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
        const bool esc_close = escape_guard_.consumeEscapeIfSafe(sub_open_before);
        const bool titlebar_close = !keep_open && !popup_open;

        if (esc_close || titlebar_close) {
            if (st.has_dirty) {
                show_unsaved_changes_ = true;
                focus_unsaved_changes_ = true;
                sub_escape_guard_.reset();
            } else {
                cancelPendingFileDialogs();
                model.close();
            }
        }

        const bool allow_save_shortcut =
            !ImGui::IsWindowAppearing() &&
            ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
            !ImGui::IsAnyItemActive() && !popup_open;
        if (allow_save_shortcut && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S)) {
            if (model.saveAll()) {
                status_notice_ = "Saved.";
                status_notice_is_error_ = false;
            } else {
                show_validation_error_ = true;
                focus_validation_error_ = true;
                sub_escape_guard_.reset();
            }
        }

        if (model.status().reload_required) {
            renderReloadBanner(model);
            ImGui::Spacing();
        }

        const float footer_h = ImGui::GetFrameHeightWithSpacing() + 18.0f;
        const float body_h = std::max(160.0f, ImGui::GetContentRegionAvail().y - footer_h);
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
        ImGui::BeginChild("##client_cfg_body", ImVec2(0.0f, body_h), ImGuiChildFlags_None);

        const float list_w = std::clamp(ImGui::GetContentRegionAvail().x * 0.33f, 300.0f, 380.0f);
        const ClientListActions list_actions =
            list_panel_.render(model, list_w, file_dialog_service_ != nullptr);

        if (list_actions.added_client) {
            status_notice_.clear();
            property_editor_.requestFocusInspector();
        }
        if (list_actions.request_import && file_dialog_service_) {
            Core::OpenFileDialogOptions opts;
            opts.filters = {{"Client Profile (TOML)", "toml"}};
            file_dialog_service_->showOpenFileDialog(
                opts, file_dialog_owner_.token(),
                [this, &model](const Core::FileDialogResult& res) {
                    if (!model.status().is_open) {
                        return;
                    }
                    if (res.outcome == Core::FileDialogOutcome::Error) {
                        status_notice_ = res.error.empty()
                            ? "Failed to open import file dialog."
                            : res.error;
                        status_notice_is_error_ = true;
                        return;
                    }
                    if (!res.isSelected()) {
                        return;
                    }
                    std::string err;
                    if (model.importProfile(res.firstPath(), &err)) {
                        status_notice_ = "Imported profile (unsaved draft).";
                        status_notice_is_error_ = false;
                        list_panel_.requestScrollToSelected();
                    } else {
                        status_notice_ = err;
                        status_notice_is_error_ = true;
                        show_validation_error_ = true;
                        focus_validation_error_ = true;
                        sub_escape_guard_.reset();
                    }
                });
        }
        if (list_actions.request_duplicate.has_value()) {
            model.duplicateClient(*list_actions.request_duplicate);
            status_notice_.clear();
            list_panel_.requestScrollToSelected();
        }
        if (list_actions.request_export.has_value()) {
            model.selectClient(*list_actions.request_export);
            show_export_modal_ = true;
            focus_export_modal_ = true;
            sub_escape_guard_.reset();
        }
        if (list_actions.request_delete.has_value()) {
            if (const auto* d = model.getDraft(*list_actions.request_delete)) {
                pending_delete_index_ = *list_actions.request_delete;
                pending_delete_name_ = d->client.getName().empty() ? "<Unnamed>" : d->client.getName();
                show_confirm_delete_ = true;
                focus_confirm_delete_ = true;
                sub_escape_guard_.reset();
            }
        }

        ImGui::SameLine();
        ImGui::BeginChild("##client_cfg_inspector", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders);
        PropertyEditorRequests editor_requests;
        property_editor_.render(model, editor_requests);
        ImGui::EndChild();

        if (editor_requests.open_custom_version_modal) {
            const auto* d = model.getSelectedDraft();
            custom_version_input_ = (d && d->client.getVersion() > 0u)
                ? static_cast<int>(d->client.getVersion()) : 860;
            custom_version_focus_ = true;
            show_custom_version_ = true;
            focus_custom_version_ = true;
            sub_escape_guard_.reset();
        }

        ImGui::EndChild();
        ImGui::PopStyleColor(1);
        renderFooter(model);
        ImGui::EndDisabled();
    }
    ImGui::End();

    if (model.status().is_open) {
        renderRootSubDialogs(model);
    }
}

void ClientConfigurationDialog::renderReloadBanner(
    Services::ClientConfig::IClientConfigEditorModel& model) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, SemanticColors::BadgeBg(SemanticColors::WARNING));
    ImGui::BeginChild("##reload_banner", ImVec2(0.0f, 0.0f),
                      ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);

    const char* btn_label = ICON_FA_ARROWS_ROTATE " Reload Client Now";
    const float btn_w = ImGui::CalcTextSize(btn_label).x + ImGui::GetStyle().FramePadding.x * 2.0f + 8.0f;

    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(SemanticColors::WarningText(),
                       ICON_FA_TRIANGLE_EXCLAMATION
                       " Active client settings changed. Reload the client to apply runtime changes.");
    ImGui::SameLine();
    const float right_edge = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), right_edge - btn_w));
    {
        ScopedAccentButton accent(SemanticColors::WARNING);
        if (ImGui::Button(btn_label, ImVec2(btn_w, 0.0f))) {
            if (!model.status().has_dirty || model.saveAll()) model.requestReloadActiveClient();
            else {
                show_validation_error_ = true;
                focus_validation_error_ = true;
                sub_escape_guard_.reset();
            }
        }
    }

    ImGui::EndChild();
    ImGui::PopStyleColor(1);
}

void ClientConfigurationDialog::renderFooter(
    Services::ClientConfig::IClientConfigEditorModel& model) {
    ImGui::Separator();
    ImGui::Spacing();

    const bool dirty = model.status().has_dirty;
    if (dirty && !status_notice_is_error_ && status_notice_ == "Saved.") {
        status_notice_.clear();
    }

    const float sp = ImGui::GetStyle().ItemSpacing.x;
    const char* apply_lbl = ICON_FA_FLOPPY_DISK " Apply";
    const char* save_lbl = ICON_FA_CHECK " Save";
    const char* cancel_lbl = dirty ? (ICON_FA_XMARK " Cancel###FooterCancel")
                                   : (ICON_FA_XMARK " Close###FooterCancel");

    const std::array<Utils::ModalButtonSpec, 3> footer_buttons{{
        {
            .label = apply_lbl,
            .emphasis = Utils::ModalButtonEmphasis::SecondaryNeutral,
            .disabled = !dirty,
            .enabled_tooltip = "Save all changes to TOML and keep dialog open (Ctrl+S)",
            .disabled_tooltip = "No unsaved changes to save",
        },
        {
            .label = save_lbl,
            .emphasis = Utils::ModalButtonEmphasis::PrimaryAccent,
            .enabled_tooltip = "Save all changes to TOML and close Client Configuration",
        },
        {
            .label = cancel_lbl,
            .emphasis = Utils::ModalButtonEmphasis::SubtleDismiss,
            .enabled_tooltip = dirty ? "Cancel and discard unsaved changes"
                                     : "Close Client Configuration",
        },
    }};
    const float buttons_w = Utils::computePatternAFooterMinWidth(footer_buttons, 96.0f) -
                            ImGui::GetStyle().WindowPadding.x * 2.0f;
    const float left_w = std::max(80.0f, ImGui::GetContentRegionAvail().x - buttons_w - sp * 2.0f);

    renderFooterStatusCluster(model, left_w, status_notice_, status_notice_is_error_);

    ImGui::SameLine();
    // Footer button order: [Apply] -> [Save] -> [Close/Cancel] (uniform width & height)
    const int clicked = Utils::renderPatternAFooter(footer_buttons, nullptr, 96.0f);
    if (clicked == 0) {
        if (model.saveAll()) {
            status_notice_ = "Saved.";
            status_notice_is_error_ = false;
        } else {
            show_validation_error_ = true;
            focus_validation_error_ = true;
            sub_escape_guard_.reset();
        }
    } else if (clicked == 1) {
        if (!dirty || model.saveAll()) {
            cancelPendingFileDialogs();
            model.close();
        } else {
            show_validation_error_ = true;
            focus_validation_error_ = true;
            sub_escape_guard_.reset();
        }
    } else if (clicked == 2) {
        if (dirty) {
            show_unsaved_changes_ = true;
            focus_unsaved_changes_ = true;
            sub_escape_guard_.reset();
        } else {
            cancelPendingFileDialogs();
            model.close();
        }
    }
}

void ClientConfigurationDialog::resetSubModalState() noexcept {
    show_validation_error_ = false;
    focus_validation_error_ = false;
    show_unsaved_changes_ = false;
    focus_unsaved_changes_ = false;
    show_confirm_delete_ = false;
    focus_confirm_delete_ = false;
    show_custom_version_ = false;
    focus_custom_version_ = false;
    show_export_modal_ = false;
    focus_export_modal_ = false;
    sub_escape_guard_.reset();
    pending_delete_index_.reset();
    pending_delete_name_.clear();
    custom_version_input_ = 860;
    custom_version_focus_ = false;
    export_strip_local_paths_ = true;
}

void ClientConfigurationDialog::renderRootSubDialogs(
    Services::ClientConfig::IClientConfigEditorModel& model) {
    renderValidationErrorDialog(model);
    renderUnsavedChangesDialog(model);
    renderConfirmDeleteDialog(model);
    renderCustomVersionDialog(model);
    renderExportProfileDialog(model);
}

void ClientConfigurationDialog::renderValidationErrorDialog(
    Services::ClientConfig::IClientConfigEditorModel& model) {
    if (!show_validation_error_) {
        return;
    }
    const std::string_view title =
        Services::ClientConfig::clientConfigErrorTitle(model.validationErrorContext());
    const std::string popup_id = validationModalPopupId(model);
    const std::array<Utils::ModalButtonSpec, 1> buttons{{
        {
            .label = ICON_FA_CHECK " OK",
            .emphasis = Utils::ModalButtonEmphasis::PrimaryAccent,
            .enabled_tooltip = "Dismiss error (Enter / Esc)",
        },
    }};
    const float dpi = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
    const float modal_w =
        std::max(440.0f * dpi, Utils::computePatternAFooterMinWidth(buttons, 96.0f));
    const bool just_opened = std::exchange(focus_validation_error_, false);
    Utils::prepareCenteredDialogWindow(ImVec2(modal_w, 0.0f), just_opened,
                                       ImGuiCond_Appearing, ImGuiCond_Appearing);
    constexpr ImGuiWindowFlags kFlags = Utils::kWorkDialogWindowFlags |
                                        ImGuiWindowFlags_AlwaysAutoResize |
                                        ImGuiWindowFlags_NoResize;
    if (ImGui::Begin(popup_id.c_str(), nullptr, kFlags)) {
        ImGui::TextColored(SemanticColors::DangerText(), "%s  %.*s",
                           ICON_FA_CIRCLE_EXCLAMATION,
                           static_cast<int>(title.size()), title.data());
        ImGui::Spacing();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
        ImGui::TextUnformatted(model.validationError().empty()
                                   ? "Please resolve invalid fields before saving."
                                   : model.validationError().c_str());
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        const int clicked = Utils::renderPatternAFooter(buttons, nullptr, 96.0f);
        const bool esc = sub_escape_guard_.consumeEscapeIfSafe();
        const bool enter =
            !ImGui::IsWindowAppearing() &&
            !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) &&
            ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
            !ImGui::IsAnyItemActive() &&
            (ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
             ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false));
        if (clicked == 0 || esc || enter) {
            show_validation_error_ = false;
            sub_escape_guard_.reset();
        }
    }
    ImGui::End();
}

void ClientConfigurationDialog::renderUnsavedChangesDialog(
    Services::ClientConfig::IClientConfigEditorModel& model) {
    if (!show_unsaved_changes_) {
        return;
    }
    const bool just_opened = std::exchange(focus_unsaved_changes_, false);
    Utils::prepareCenteredDialogWindow(ImVec2(0.0f, 0.0f), just_opened,
                                       ImGuiCond_Appearing, ImGuiCond_Appearing);
    constexpr ImGuiWindowFlags kFlags = Utils::kWorkDialogWindowFlags |
                                        ImGuiWindowFlags_AlwaysAutoResize |
                                        ImGuiWindowFlags_NoResize;
    if (ImGui::Begin(kUnsavedModalId, nullptr, kFlags)) {
        ImGui::TextColored(SemanticColors::WarningText(), ICON_FA_TRIANGLE_EXCLAMATION "  You have unsaved changes.");
        ImGui::Spacing();
        ImGui::TextUnformatted("Would you like to save or discard your changes before closing?");
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        const std::array<Utils::ModalButtonSpec, 3> buttons{{
            {
                .label = ICON_FA_FLOPPY_DISK " Save",
                .emphasis = Utils::ModalButtonEmphasis::PrimaryAccent,
                .enabled_tooltip = "Save all changes and close",
            },
            {
                .label = ICON_FA_TRASH " Discard",
                .emphasis = Utils::ModalButtonEmphasis::SecondaryNeutral,
                .enabled_tooltip = "Discard unsaved changes and close",
            },
            {
                .label = ICON_FA_XMARK " Cancel",
                .emphasis = Utils::ModalButtonEmphasis::SubtleDismiss,
                .enabled_tooltip = "Return to Client Configuration (Esc)",
            },
        }};
        const int clicked = Utils::renderPatternAFooter(buttons, nullptr, 96.0f);
        const bool esc = sub_escape_guard_.consumeEscapeIfSafe();
        if (clicked == 0) {
            if (model.saveAll()) {
                cancelPendingFileDialogs();
                model.close();
                show_unsaved_changes_ = false;
                sub_escape_guard_.reset();
            } else {
                show_unsaved_changes_ = false;
                show_validation_error_ = true;
                focus_validation_error_ = true;
                sub_escape_guard_.reset();
            }
        } else if (clicked == 1) {
            model.discardChanges();
            cancelPendingFileDialogs();
            model.close();
            show_unsaved_changes_ = false;
            sub_escape_guard_.reset();
        } else if (clicked == 2 || esc) {
            show_unsaved_changes_ = false;
            sub_escape_guard_.reset();
        }
    }
    ImGui::End();
}

void ClientConfigurationDialog::renderConfirmDeleteDialog(
    Services::ClientConfig::IClientConfigEditorModel& model) {
    if (!show_confirm_delete_) {
        return;
    }
    const bool just_opened = std::exchange(focus_confirm_delete_, false);
    Utils::prepareCenteredDialogWindow(ImVec2(0.0f, 0.0f), just_opened,
                                       ImGuiCond_Appearing, ImGuiCond_Appearing);
    constexpr ImGuiWindowFlags kFlags = Utils::kWorkDialogWindowFlags |
                                        ImGuiWindowFlags_AlwaysAutoResize |
                                        ImGuiWindowFlags_NoResize;
    if (ImGui::Begin(kConfirmDeleteModalId, nullptr, kFlags)) {
        ImGui::TextColored(SemanticColors::DangerText(), ICON_FA_TRASH "  Delete \"%s\"?", pending_delete_name_.c_str());
        ImGui::Spacing();
        ImGui::TextUnformatted("This removes the client profile from your configuration.");
        ImGui::TextColored(SemanticColors::MutedText(), "Client files on disk will NOT be deleted.");
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        const std::array<Utils::ModalButtonSpec, 2> buttons{{
            {
                .label = ICON_FA_TRASH " Delete",
                .emphasis = Utils::ModalButtonEmphasis::DestructiveAccent,
                .enabled_tooltip = "Remove this client profile from configuration",
            },
            {
                .label = ICON_FA_XMARK " Cancel",
                .emphasis = Utils::ModalButtonEmphasis::SubtleDismiss,
                .enabled_tooltip = "Keep this client profile (Esc)",
            },
        }};
        const int clicked = Utils::renderPatternAFooter(buttons, nullptr, 96.0f);
        const bool esc = sub_escape_guard_.consumeEscapeIfSafe();
        if (clicked == 0) {
            if (pending_delete_index_.has_value()) {
                model.deleteClient(*pending_delete_index_);
            }
            pending_delete_index_.reset();
            pending_delete_name_.clear();
            show_confirm_delete_ = false;
            sub_escape_guard_.reset();
        } else if (clicked == 1 || esc) {
            pending_delete_index_.reset();
            pending_delete_name_.clear();
            show_confirm_delete_ = false;
            sub_escape_guard_.reset();
        }
    }
    ImGui::End();
}

void ClientConfigurationDialog::renderCustomVersionDialog(
    Services::ClientConfig::IClientConfigEditorModel& model) {
    if (!show_custom_version_) {
        return;
    }
    const float dpi = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
    const bool just_opened = std::exchange(focus_custom_version_, false);
    Utils::prepareCenteredDialogWindow(ImVec2(360.0f * dpi, 0.0f), just_opened,
                                       ImGuiCond_Appearing, ImGuiCond_Appearing);
    constexpr ImGuiWindowFlags kFlags = Utils::kWorkDialogWindowFlags |
                                        ImGuiWindowFlags_AlwaysAutoResize |
                                        ImGuiWindowFlags_NoResize;
    if (ImGui::Begin(kCustomVersionModalId, nullptr, kFlags)) {
        ImGui::TextUnformatted("Enter a custom numeric client version (e.g. 860, 1098, 1340):");
        ImGui::Spacing();
        if (custom_version_focus_) {
            ImGui::SetKeyboardFocusHere();
            custom_version_focus_ = false;
        }
        ImGui::SetNextItemWidth(-1.0f);
        const bool submitted_enter = ImGui::InputInt(
            "##custom_version_val", &custom_version_input_, 1, 10, ImGuiInputTextFlags_EnterReturnsTrue);
        const bool valid_ver = (custom_version_input_ > 0 && custom_version_input_ <= 99999);
        if (!valid_ver) {
            ImGui::TextColored(SemanticColors::DangerText(), "Version must be between 1 and 99999.");
        } else {
            ImGui::TextColored(SemanticColors::MutedText(), "Display label: Custom (%d)", custom_version_input_);
        }
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        const std::array<Utils::ModalButtonSpec, 2> buttons{{
            {
                .label = ICON_FA_CHECK " OK",
                .emphasis = Utils::ModalButtonEmphasis::PrimaryAccent,
                .disabled = !valid_ver,
                .enabled_tooltip = "Apply custom client version (Enter)",
                .disabled_tooltip = "Enter a version number between 1 and 99999",
            },
            {
                .label = ICON_FA_XMARK " Cancel",
                .emphasis = Utils::ModalButtonEmphasis::SubtleDismiss,
                .enabled_tooltip = "Cancel without changing version (Esc)",
            },
        }};
        const int clicked = Utils::renderPatternAFooter(buttons, nullptr, 96.0f);
        const bool esc = sub_escape_guard_.consumeEscapeIfSafe();
        const bool popup_blocking =
            ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
        if ((clicked == 0 || (!ImGui::IsWindowAppearing() && !popup_blocking && submitted_enter)) &&
            valid_ver) {
            model.setIntField(Services::ClientConfig::ClientConfigIntField::CustomVersion,
                              custom_version_input_);
            show_custom_version_ = false;
            custom_version_focus_ = false;
            sub_escape_guard_.reset();
        } else if (clicked == 1 || esc) {
            show_custom_version_ = false;
            custom_version_focus_ = false;
            sub_escape_guard_.reset();
        }
    }
    ImGui::End();
}

void ClientConfigurationDialog::renderExportProfileDialog(
    Services::ClientConfig::IClientConfigEditorModel& model) {
    if (!show_export_modal_) {
        return;
    }
    const float dpi = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
    const bool just_opened = std::exchange(focus_export_modal_, false);
    Utils::prepareCenteredDialogWindow(ImVec2(420.0f * dpi, 0.0f), just_opened,
                                       ImGuiCond_Appearing, ImGuiCond_Appearing);
    constexpr ImGuiWindowFlags kFlags = Utils::kWorkDialogWindowFlags |
                                        ImGuiWindowFlags_AlwaysAutoResize |
                                        ImGuiWindowFlags_NoResize;
    if (ImGui::Begin(kExportModalId, nullptr, kFlags)) {
        const auto* draft = model.getSelectedDraft();
        const std::string prof_name = draft ? draft->client.getName() : "";
        ImGui::TextColored(SemanticColors::HeaderText(), "Export \"%s\" to TOML", prof_name.c_str());
        ImGui::Spacing();
        ImGui::Checkbox("Strip local folder and absolute file paths", &export_strip_local_paths_);
        ImGui::TextColored(SemanticColors::MutedText(),
                           "Recommended when sharing a client profile with other machines.");
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        const bool can_export = (file_dialog_service_ != nullptr);
        const std::array<Utils::ModalButtonSpec, 2> buttons{{
            {
                .label = ICON_FA_FILE_EXPORT " Export",
                .emphasis = Utils::ModalButtonEmphasis::PrimaryAccent,
                .disabled = !can_export,
                .enabled_tooltip = "Choose a destination .toml file to export",
                .disabled_tooltip = "File dialog service is unavailable",
            },
            {
                .label = ICON_FA_XMARK " Cancel",
                .emphasis = Utils::ModalButtonEmphasis::SubtleDismiss,
                .enabled_tooltip = "Cancel export (Esc)",
            },
        }};
        const int clicked = Utils::renderPatternAFooter(buttons, nullptr, 96.0f);
        const bool esc = sub_escape_guard_.consumeEscapeIfSafe();
        if (clicked == 0 && file_dialog_service_) {
            Core::SaveFileDialogOptions opts;
            opts.filters = {{"Client Profile (TOML)", "toml"}};
            opts.default_filename = sanitizeFilename(prof_name) + ".toml";
            const bool strip_paths = export_strip_local_paths_;
            const uint32_t target_client_index = draft ? draft->client.getIndex() : 0u;
            file_dialog_service_->showSaveFileDialog(
                opts, file_dialog_owner_.token(),
                [this, &model, strip_paths, target_client_index](const Core::FileDialogResult& res) {
                    if (!model.status().is_open) {
                        return;
                    }
                    if (res.outcome == Core::FileDialogOutcome::Error) {
                        status_notice_ = res.error.empty()
                            ? "Failed to open export file dialog."
                            : res.error;
                        status_notice_is_error_ = true;
                        return;
                    }
                    if (!res.isSelected()) {
                        return;
                    }
                    if (target_client_index != 0u) {
                        model.selectClient(target_client_index);
                    }
                    std::string err;
                    if (model.exportActiveProfile(res.firstPath(), strip_paths, &err)) {
                        status_notice_ = "Exported profile to TOML.";
                        status_notice_is_error_ = false;
                    } else {
                        status_notice_ = err;
                        status_notice_is_error_ = true;
                        show_validation_error_ = true;
                        focus_validation_error_ = true;
                        sub_escape_guard_.reset();
                    }
                });
            show_export_modal_ = false;
            sub_escape_guard_.reset();
        } else if (clicked == 1 || esc) {
            show_export_modal_ = false;
            sub_escape_guard_.reset();
        }
    }
    ImGui::End();
}

} // namespace UI
} // namespace MapEditor
