#pragma once

#include "Core/IFileDialogService.h"
#include <cstdint>
#include <string>

namespace MapEditor {
namespace Services::ClientConfig {
class IClientConfigEditorModel;
struct ClientConfigDraft;
} // namespace Services::ClientConfig

namespace UI {

struct PropertyEditorRequests {
    bool open_custom_version_modal = false;
};

class ClientPropertyEditor {
public:
    void requestFocusInspector() { focus_inspector_once_ = true; }
    void setFileDialogService(Core::IFileDialogService* service) noexcept {
        file_dialog_service_ = service;
    }
    void cancelPendingFileDialogs() noexcept {
        file_dialog_owner_.cancelPending();
    }
    void render(Services::ClientConfig::IClientConfigEditorModel& model,
                PropertyEditorRequests& requests);

private:
    struct TextScratchBuffers {
        std::string name;
        std::string description;
        std::string client_path;
        std::string metadata_file;
        std::string sprites_file;
        std::string items_db;
        std::string items_xml;
        std::string data_dir;
        std::string dat_signature;
        std::string spr_signature;
    };

    bool renderFatalAndWarnings(const Services::ClientConfig::ClientConfigDraft& draft);
    void renderIdentitySection(Services::ClientConfig::IClientConfigEditorModel& model,
                               const Services::ClientConfig::ClientConfigDraft& draft,
                               PropertyEditorRequests& requests);
    void renderVersionAndDatFormatRow(Services::ClientConfig::IClientConfigEditorModel& model,
                                      const Services::ClientConfig::ClientConfigDraft& draft,
                                      PropertyEditorRequests& requests);
    void renderFilesSection(Services::ClientConfig::IClientConfigEditorModel& model,
                            const Services::ClientConfig::ClientConfigDraft& draft);
    void renderCompatibilitySection(Services::ClientConfig::IClientConfigEditorModel& model,
                                    const Services::ClientConfig::ClientConfigDraft& draft);
    void renderFeaturesSection(Services::ClientConfig::IClientConfigEditorModel& model,
                               const Services::ClientConfig::ClientConfigDraft& draft);
    void renderDefaultClientSection(Services::ClientConfig::IClientConfigEditorModel& model,
                                    const Services::ClientConfig::ClientConfigDraft& draft);

    bool focus_inspector_once_ = false;
    TextScratchBuffers scratch_;
    Core::IFileDialogService* file_dialog_service_ = nullptr;
    Core::ScopedFileDialogOwner file_dialog_owner_;
    uint32_t last_selected_client_index_ = 0;
};

} // namespace UI
} // namespace MapEditor
