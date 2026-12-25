#pragma once

#include <cstdint>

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
    void render(Services::ClientConfig::IClientConfigEditorModel& model,
                PropertyEditorRequests& requests);

private:
    bool renderFatalAndWarnings(const Services::ClientConfig::ClientConfigDraft& draft);
    void renderIdentitySection(Services::ClientConfig::IClientConfigEditorModel& model,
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
};

} // namespace UI
} // namespace MapEditor
