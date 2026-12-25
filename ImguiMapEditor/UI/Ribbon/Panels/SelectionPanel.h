#pragma once
#include "../Interfaces/IRibbonPanel.h"
#include "Domain/SelectionSettings.h"
namespace MapEditor {
namespace Core {
class IActiveSessionProvider;
}
namespace Services {
struct ViewSettings;
}
namespace UI {
namespace Ribbon {

/**
 * Selection controls panel for the ribbon.
 * Provides selection mode options and selection actions.
 */
class SelectionPanel : public IRibbonPanel {
public:
    SelectionPanel(Domain::SelectionSettings& selection_settings, 
                   Core::IActiveSessionProvider* session_provider,
                   const Services::ViewSettings* view_settings = nullptr);
    ~SelectionPanel() override = default;
    
    // IRibbonPanel interface
    const char* GetPanelName() const override { return "Selection"; }
    const char* GetPanelID() const override { return "Selection###RibbonSelection"; }
    void Render() override;

private:
    Domain::SelectionSettings& selection_settings_;
    Core::IActiveSessionProvider* session_provider_;
    const Services::ViewSettings* view_settings_ = nullptr;
};

} // namespace Ribbon
} // namespace UI
} // namespace MapEditor
