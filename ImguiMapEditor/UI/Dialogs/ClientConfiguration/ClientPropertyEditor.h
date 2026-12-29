#pragma once

#include "Core/IFileDialogService.h"
#include "UI/Dialogs/ClientConfiguration/ClientAssetPathsSection.h"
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
        asset_paths_section_.setFileDialogService(service);
    }
    void cancelPendingFileDialogs() noexcept {
        asset_paths_section_.cancelPendingFileDialogs();
    }
    void render(Services::ClientConfig::IClientConfigEditorModel& model,
                PropertyEditorRequests& requests);

private:
    struct TextScratchBuffers {
        std::string name;
        std::string description;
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
    void renderCompatibilitySection(Services::ClientConfig::IClientConfigEditorModel& model,
                                    const Services::ClientConfig::ClientConfigDraft& draft);
    void renderFeaturesSection(Services::ClientConfig::IClientConfigEditorModel& model,
                               const Services::ClientConfig::ClientConfigDraft& draft);
    void renderDefaultClientSection(Services::ClientConfig::IClientConfigEditorModel& model,
                                    const Services::ClientConfig::ClientConfigDraft& draft);

    bool focus_inspector_once_ = false;
    TextScratchBuffers scratch_;
    ClientAssetPathsSection asset_paths_section_;
};

} // namespace UI
} // namespace MapEditor
