#pragma once

#include "Core/IFileDialogService.h"
#include "UI/Dialogs/ClientConfiguration/ClientListPanel.h"
#include "UI/Dialogs/ClientConfiguration/ClientPropertyEditor.h"
#include "UI/Utils/UIUtils.h"
#include <cstdint>
#include <optional>
#include <string>

namespace MapEditor {
namespace Services::ClientConfig {
class IClientConfigEditorModel;
} // namespace Services::ClientConfig

namespace UI {

class ClientConfigurationDialog {
public:
    ClientConfigurationDialog() = default;
    ~ClientConfigurationDialog() = default;

    // Public contract with RenderOrchestrator / DialogContainer
    void render(Services::ClientConfig::IClientConfigEditorModel& model);
    void setFileDialogService(Core::IFileDialogService* service) noexcept {
        file_dialog_service_ = service;
        property_editor_.setFileDialogService(service);
    }
    void cancelPendingFileDialogs() noexcept {
        file_dialog_owner_.cancelPending();
        property_editor_.cancelPendingFileDialogs();
    }

private:
    [[nodiscard]] bool isAnySubDialogOpen() const noexcept {
        return show_validation_error_ || show_unsaved_changes_ ||
               show_confirm_delete_ || show_custom_version_ ||
               show_export_modal_;
    }
    void renderReloadBanner(Services::ClientConfig::IClientConfigEditorModel& model);
    void renderFooter(Services::ClientConfig::IClientConfigEditorModel& model);
    void renderRootSubDialogs(Services::ClientConfig::IClientConfigEditorModel& model);
    void renderValidationErrorDialog(Services::ClientConfig::IClientConfigEditorModel& model);
    void renderUnsavedChangesDialog(Services::ClientConfig::IClientConfigEditorModel& model);
    void renderConfirmDeleteDialog(Services::ClientConfig::IClientConfigEditorModel& model);
    void renderCustomVersionDialog(Services::ClientConfig::IClientConfigEditorModel& model);
    void renderExportProfileDialog(Services::ClientConfig::IClientConfigEditorModel& model);
    void resetSubModalState() noexcept;

    ClientListPanel list_panel_;
    ClientPropertyEditor property_editor_;

    // Root-scoped sub-dialog visibility & one-shot focus flags (ImGui::Begin windows)
    bool was_open_ = false;
    bool show_validation_error_ = false;
    bool focus_validation_error_ = false;
    bool show_unsaved_changes_ = false;
    bool focus_unsaved_changes_ = false;
    bool show_confirm_delete_ = false;
    bool focus_confirm_delete_ = false;
    bool show_custom_version_ = false;
    bool focus_custom_version_ = false;
    bool show_export_modal_ = false;
    bool focus_export_modal_ = false;

    Utils::DialogEscapeGuard escape_guard_{};
    Utils::DialogEscapeGuard sub_escape_guard_{};
    std::optional<uint32_t> pending_delete_index_;
    std::string pending_delete_name_;

    // Custom Version modal member state (no static buffers - fixes C2)
    int custom_version_input_ = 860;
    bool custom_version_focus_ = false;

    // Export modal member state
    bool export_strip_local_paths_ = true;

    // Transient feedback message shown in footer
    std::string status_notice_;
    bool status_notice_is_error_ = false;

    Core::IFileDialogService* file_dialog_service_ = nullptr;
    Core::ScopedFileDialogOwner file_dialog_owner_;
};

} // namespace UI
} // namespace MapEditor
