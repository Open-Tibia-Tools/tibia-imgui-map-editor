#include "UI/Dialogs/ClientConfiguration/ClientConfigurationDialog.h"
#include "UI/Dialogs/ClientConfiguration/ClientPropertyEditorInternal.h"
#include "Services/ClientConfig/IClientConfigEditorModel.h"
#include "UI/Core/Theme.h"
#include "UI/Utils/UIUtils.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <IconsFontAwesome6.h>
#include <algorithm>
#include <array>
#include <cfloat>
#include <filesystem>
#include <imgui.h>
#include <string>

namespace MapEditor {
namespace UI {

namespace {

constexpr const char* kMainModalId = "Client Configuration###ClientConfigModal";
constexpr const char* kValidationModalId = "Validation Error###ValidationErrorModal";
constexpr const char* kUnsavedModalId = "Unsaved Changes###UnsavedChangesModal";
constexpr const char* kConfirmDeleteModalId = "Confirm Delete###ConfirmDeleteModal";
constexpr const char* kCustomVersionModalId = "Custom Client Version###CustomVersionModal";
constexpr const char* kExportModalId = "Export Client Profile###ExportProfileModal";

std::string sanitizeFilename(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (const char ch : raw) {
        if (MapEditor::Utils::isAsciiAlnum(ch) || ch == '-' || ch == '_' || ch == '.') out.push_back(ch);
        else if (ch == ' ') out.push_back('_');
    }
    return out.empty() ? "client_profile" : out;
}

} // namespace

void ClientConfigurationDialog::render(Services::ClientConfig::IClientConfigEditorModel& model) {
    const auto st = model.status();
    if (!st.is_open) {
        file_dialog_owner_.cancelPending();
        property_editor_.cancelPendingFileDialogs();
        return;
    }

    const bool was_popup_open = ImGui::IsPopupOpen(kMainModalId);
    if (!was_popup_open) {
        ImGui::OpenPopup(kMainModalId);
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 init_size(std::min(1120.0f, vp->WorkSize.x * 0.90f),
                           std::min(740.0f, vp->WorkSize.y * 0.90f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(860.0f, 520.0f), ImVec2(FLT_MAX, FLT_MAX));
    if (!reopen_unsaved_next_frame_) {
        ImGui::SetNextWindowSize(init_size, ImGuiCond_Appearing);
        ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    }

    bool modal_open = true;
    if (!ImGui::BeginPopupModal(kMainModalId, &modal_open, ImGuiWindowFlags_NoSavedSettings)) {
        if (was_popup_open && !modal_open) {
            if (st.has_dirty) {
                reopen_unsaved_next_frame_ = true;
                ImGui::OpenPopup(kMainModalId);
            } else {
                reopen_unsaved_next_frame_ = false;
                file_dialog_owner_.cancelPending();
                property_editor_.cancelPendingFileDialogs();
                model.close();
            }
        }
        return;
    }

    if (reopen_unsaved_next_frame_) {
        reopen_unsaved_next_frame_ = false;
        pending_unsaved_changes_ = true;
    }

    const bool allow_shortcuts =
        ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        !ImGui::IsAnyItemActive() &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);

    if (allow_shortcuts && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        if (st.has_dirty) {
            pending_unsaved_changes_ = true;
        } else {
            file_dialog_owner_.cancelPending();
            property_editor_.cancelPendingFileDialogs();
            model.close();
            ImGui::CloseCurrentPopup();
        }
    }
    if (allow_shortcuts && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S)) {
        if (model.saveAll()) {
            status_notice_ = "Saved.";
            status_notice_is_error_ = false;
        } else {
            pending_validation_error_ = true;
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
    const ClientListActions list_actions = list_panel_.render(model, list_w);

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
                if (!res.isSelected() || !model.status().is_open) {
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
                    pending_validation_error_ = true;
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
        pending_export_modal_ = true;
    }
    if (list_actions.request_delete.has_value()) {
        if (const auto* d = model.getDraft(*list_actions.request_delete)) {
            pending_delete_index_ = *list_actions.request_delete;
            pending_delete_name_ = d->client.getName().empty() ? "<Unnamed>" : d->client.getName();
            pending_confirm_delete_ = true;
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
        pending_custom_version_ = true;
    }

    ImGui::EndChild();
    ImGui::PopStyleColor(1);
    renderFooter(model);

    renderRootSubModals(model);

    if (!model.status().is_open) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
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
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(),
                                  ImGui::GetWindowContentRegionMax().x - btn_w));
    {
        ScopedAccentButton accent(SemanticColors::WARNING);
        if (ImGui::Button(btn_label, ImVec2(btn_w, 0.0f))) {
            if (!model.status().has_dirty || model.saveAll()) model.requestReloadActiveClient();
            else pending_validation_error_ = true;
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
    const float frame_h = ImGui::GetFrameHeight();
    const char* apply_lbl = ICON_FA_FLOPPY_DISK " Apply";
    const char* save_lbl = ICON_FA_CHECK " Save";
    const char* cancel_lbl = dirty ? (ICON_FA_XMARK " Cancel###FooterCancel")
                                   : (ICON_FA_XMARK " Close###FooterCancel");
    const char* cancel_vis = dirty ? (ICON_FA_XMARK " Cancel") : (ICON_FA_XMARK " Close");

    const float btn_w = computeClusterButtonWidth({apply_lbl, save_lbl, cancel_vis}, 96.0f);
    const float buttons_w = btn_w * 3.0f + sp * 2.0f;
    const float left_w = std::max(80.0f, ImGui::GetContentRegionAvail().x - buttons_w - sp * 2.0f);

    renderFooterStatusCluster(model, left_w, status_notice_, status_notice_is_error_);

    ImGui::SameLine();
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(),
                                  ImGui::GetWindowContentRegionMax().x - buttons_w));

    // Footer button order: [Apply] -> [Save] -> [Close/Cancel] (uniform width & height)
    ImGui::BeginDisabled(!dirty);
    if (ImGui::Button(apply_lbl, ImVec2(btn_w, frame_h))) {
        if (model.saveAll()) {
            status_notice_ = "Saved.";
            status_notice_is_error_ = false;
        } else {
            pending_validation_error_ = true;
        }
    }
    ImGui::EndDisabled();
    Utils::SetTooltipOnHover(dirty ? "Save all changes to TOML and keep dialog open (Ctrl+S)"
                                   : "No unsaved changes to save",
                             ImGuiHoveredFlags_AllowWhenDisabled);

    ImGui::SameLine();
    {
        ScopedAccentButton accent(SemanticColors::INFO);
        if (ImGui::Button(save_lbl, ImVec2(btn_w, frame_h))) {
            if (!dirty || model.saveAll()) {
                file_dialog_owner_.cancelPending();
                property_editor_.cancelPendingFileDialogs();
                model.close();
            }
            else pending_validation_error_ = true;
        }
    }
    Utils::SetTooltipOnHover("Save all changes to TOML and close Client Configuration");

    ImGui::SameLine();
    if (ImGui::Button(cancel_lbl, ImVec2(btn_w, frame_h))) {
        if (dirty) pending_unsaved_changes_ = true;
        else {
            file_dialog_owner_.cancelPending();
            property_editor_.cancelPendingFileDialogs();
            model.close();
        }
    }
    Utils::SetTooltipOnHover(dirty ? "Cancel and discard unsaved changes" : "Close Client Configuration");
}

void ClientConfigurationDialog::renderRootSubModals(
    Services::ClientConfig::IClientConfigEditorModel& model) {
    if (pending_validation_error_) { pending_validation_error_ = false; ImGui::OpenPopup(kValidationModalId); }
    if (pending_unsaved_changes_)  { pending_unsaved_changes_ = false;  ImGui::OpenPopup(kUnsavedModalId); }
    if (pending_confirm_delete_)   { pending_confirm_delete_ = false;   ImGui::OpenPopup(kConfirmDeleteModalId); }
    if (pending_custom_version_)   { pending_custom_version_ = false;   ImGui::OpenPopup(kCustomVersionModalId); }
    if (pending_export_modal_)     { pending_export_modal_ = false;     ImGui::OpenPopup(kExportModalId); }

    renderValidationErrorModal(model);
    renderUnsavedChangesModal(model);
    renderConfirmDeleteModal(model);
    renderCustomVersionModal(model);
    renderExportProfileModal(model);
}

void ClientConfigurationDialog::renderValidationErrorModal(
    Services::ClientConfig::IClientConfigEditorModel& model) {
    ImGui::SetNextWindowSize(ImVec2(440.0f, 0.0f), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal(kValidationModalId, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }

    ImGui::TextColored(SemanticColors::DangerText(), ICON_FA_CIRCLE_EXCLAMATION "  Cannot Save Configuration");
    ImGui::Spacing();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
    ImGui::TextUnformatted(model.validationError().empty()
                               ? "Please resolve invalid fields before saving."
                               : model.validationError().c_str());
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    const float frame_h = ImGui::GetFrameHeight();
    const float btn_w = computeClusterButtonWidth({"OK"});
    alignClusterRight(1u, btn_w);
    {
        ScopedAccentButton accent(SemanticColors::INFO);
        if (ImGui::Button("OK", ImVec2(btn_w, frame_h)) ||
            ImGui::IsKeyPressed(ImGuiKey_Escape) ||
            ImGui::IsKeyPressed(ImGuiKey_Enter)) {
            ImGui::CloseCurrentPopup();
        }
    }
    ImGui::EndPopup();
}

void ClientConfigurationDialog::renderUnsavedChangesModal(
    Services::ClientConfig::IClientConfigEditorModel& model) {
    if (!ImGui::BeginPopupModal(kUnsavedModalId, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }

    ImGui::TextColored(SemanticColors::WarningText(), ICON_FA_TRIANGLE_EXCLAMATION "  You have unsaved changes.");
    ImGui::Spacing();
    ImGui::TextUnformatted("Would you like to save or discard your changes before closing?");
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    const float frame_h = ImGui::GetFrameHeight();
    const float btn_w = computeClusterButtonWidth({"Save", "Discard", "Cancel"});
    alignClusterRight(3u, btn_w);
    {
        ScopedAccentButton accent(SemanticColors::INFO);
        if (ImGui::Button("Save", ImVec2(btn_w, frame_h))) {
            if (model.saveAll()) {
                file_dialog_owner_.cancelPending();
                property_editor_.cancelPendingFileDialogs();
                model.close();
                ImGui::CloseCurrentPopup();
            } else {
                ImGui::CloseCurrentPopup();
                pending_validation_error_ = true;
            }
        }
    }
    ImGui::SameLine();
    {
        ScopedAccentButton accent(SemanticColors::DANGER);
        if (ImGui::Button("Discard", ImVec2(btn_w, frame_h))) {
            model.discardChanges();
            file_dialog_owner_.cancelPending();
            property_editor_.cancelPendingFileDialogs();
            model.close();
            ImGui::CloseCurrentPopup();
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(btn_w, frame_h)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void ClientConfigurationDialog::renderConfirmDeleteModal(
    Services::ClientConfig::IClientConfigEditorModel& model) {
    if (!ImGui::BeginPopupModal(kConfirmDeleteModalId, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }

    ImGui::TextColored(SemanticColors::DangerText(), ICON_FA_TRASH "  Delete \"%s\"?", pending_delete_name_.c_str());
    ImGui::Spacing();
    ImGui::TextUnformatted("This removes the client profile from your configuration.");
    ImGui::TextColored(SemanticColors::MutedText(), "Client files on disk will NOT be deleted.");
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    const float frame_h = ImGui::GetFrameHeight();
    const float btn_w = computeClusterButtonWidth({"Delete", "Cancel"});
    alignClusterRight(2u, btn_w);
    {
        ScopedAccentButton accent(SemanticColors::DANGER);
        if (ImGui::Button("Delete", ImVec2(btn_w, frame_h))) {
            if (pending_delete_index_.has_value()) {
                model.deleteClient(*pending_delete_index_);
                pending_delete_index_.reset();
            }
            ImGui::CloseCurrentPopup();
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(btn_w, frame_h)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        pending_delete_index_.reset();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void ClientConfigurationDialog::renderCustomVersionModal(
    Services::ClientConfig::IClientConfigEditorModel& model) {
    ImGui::SetNextWindowSize(ImVec2(360.0f, 0.0f), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal(kCustomVersionModalId, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }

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

    const float frame_h = ImGui::GetFrameHeight();
    const float btn_w = computeClusterButtonWidth({"OK", "Cancel"});
    alignClusterRight(2u, btn_w);
    ImGui::BeginDisabled(!valid_ver);
    bool ok_clicked = false;
    {
        ScopedAccentButton accent(SemanticColors::INFO, valid_ver);
        ok_clicked = ImGui::Button("OK", ImVec2(btn_w, frame_h));
    }
    ImGui::EndDisabled();
    if (!valid_ver) {
        Utils::SetTooltipOnHover("Enter a positive version number", ImGuiHoveredFlags_AllowWhenDisabled);
    }
    if ((ok_clicked || submitted_enter) && valid_ver) {
        model.setIntField(Services::ClientConfig::ClientConfigIntField::CustomVersion,
                          custom_version_input_);
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(btn_w, frame_h)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void ClientConfigurationDialog::renderExportProfileModal(
    Services::ClientConfig::IClientConfigEditorModel& model) {
    ImGui::SetNextWindowSize(ImVec2(420.0f, 0.0f), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal(kExportModalId, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }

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

    const char* export_lbl = ICON_FA_FILE_EXPORT " Export";
    const float frame_h = ImGui::GetFrameHeight();
    const float btn_w = computeClusterButtonWidth({export_lbl, "Cancel"});
    alignClusterRight(2u, btn_w);
    {
        ScopedAccentButton accent(SemanticColors::INFO);
        if (ImGui::Button(export_lbl, ImVec2(btn_w, frame_h)) && file_dialog_service_) {
            Core::SaveFileDialogOptions opts;
            opts.filters = {{"Client Profile (TOML)", "toml"}};
            opts.default_filename = sanitizeFilename(prof_name) + ".toml";
            const bool strip_paths = export_strip_local_paths_;
            const uint32_t target_client_index = draft ? draft->client.getIndex() : 0u;
            file_dialog_service_->showSaveFileDialog(
                opts, file_dialog_owner_.token(),
                [this, &model, strip_paths, target_client_index](const Core::FileDialogResult& res) {
                    if (!res.isSelected() || !model.status().is_open) {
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
                    }
                });
            ImGui::CloseCurrentPopup();
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(btn_w, frame_h)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

} // namespace UI
} // namespace MapEditor
