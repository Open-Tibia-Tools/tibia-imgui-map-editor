#pragma once

#include <cstdint>

namespace MapEditor {
namespace Presentation {
class ClientConfigurationController;
struct ClientConfigDraft;
} // namespace Presentation

namespace UI {

struct PropertyEditorRequests {
    bool open_custom_version_modal = false;
};

class ClientPropertyEditor {
public:
    void requestFocusInspector() { focus_inspector_once_ = true; }
    void render(Presentation::ClientConfigurationController& controller,
                PropertyEditorRequests& requests);

private:
    bool renderFatalAndWarnings(const Presentation::ClientConfigDraft& draft);
    void renderIdentitySection(Presentation::ClientConfigurationController& controller,
                               const Presentation::ClientConfigDraft& draft,
                               PropertyEditorRequests& requests);
    void renderFilesSection(Presentation::ClientConfigurationController& controller,
                            const Presentation::ClientConfigDraft& draft);
    void renderCompatibilitySection(Presentation::ClientConfigurationController& controller,
                                    const Presentation::ClientConfigDraft& draft);
    void renderFeaturesSection(Presentation::ClientConfigurationController& controller,
                               const Presentation::ClientConfigDraft& draft);
    void renderDefaultClientSection(Presentation::ClientConfigurationController& controller,
                                    const Presentation::ClientConfigDraft& draft);

    bool focus_inspector_once_ = false;
};

} // namespace UI
} // namespace MapEditor
