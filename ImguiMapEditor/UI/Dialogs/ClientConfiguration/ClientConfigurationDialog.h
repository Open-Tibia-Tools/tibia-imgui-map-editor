#pragma once

#include "Core/IFileDialogService.h"
#include "UI/Dialogs/ClientConfiguration/ClientListPanel.h"
#include "UI/Dialogs/ClientConfiguration/ClientPropertyEditor.h"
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

private:
    void renderReloadBanner(Services::ClientConfig::IClientConfigEditorModel& model);
    void renderFooter(Services::ClientConfig::IClientConfigEditorModel& model);
    void renderRootSubModals(Services::ClientConfig::IClientConfigEditorModel& model);
    void renderValidationErrorModal(Services::ClientConfig::IClientConfigEditorModel& model);
    void renderUnsavedChangesModal(Services::ClientConfig::IClientConfigEditorModel& model);
    void renderConfirmDeleteModal(Services::ClientConfig::IClientConfigEditorModel& model);
    void renderCustomVersionModal(Services::ClientConfig::IClientConfigEditorModel& model);
    void renderExportProfileModal(Services::ClientConfig::IClientConfigEditorModel& model);

    ClientListPanel list_panel_;
    ClientPropertyEditor property_editor_;

    // Root-scoped modal request flags (hoisted out of BeginChild scopes - fixes C1)
    bool pending_validation_error_ = false;
    bool pending_unsaved_changes_ = false;
    bool reopen_unsaved_next_frame_ = false;
    bool pending_confirm_delete_ = false;
    bool pending_custom_version_ = false;
    bool pending_export_modal_ = false;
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
