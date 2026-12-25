#pragma once
#include "../Interfaces/IRibbonPanel.h"

namespace MapEditor {
namespace Core {
class IActiveSessionProvider;
}
namespace UI {
namespace Ribbon {

/**
 * Edit operations panel for the ribbon.
 * Provides Undo, Redo, Cut, Copy, Paste, and Delete buttons.
 */
class EditPanel : public IRibbonPanel {
public:
    explicit EditPanel(Core::IActiveSessionProvider* session_provider);
    ~EditPanel() override = default;
    
    // IRibbonPanel interface
    const char* GetPanelName() const override { return "Edit"; }
    const char* GetPanelID() const override { return "Edit###RibbonEdit"; }
    void Render() override;

private:
    Core::IActiveSessionProvider* session_provider_;
};

} // namespace Ribbon
} // namespace UI
} // namespace MapEditor
