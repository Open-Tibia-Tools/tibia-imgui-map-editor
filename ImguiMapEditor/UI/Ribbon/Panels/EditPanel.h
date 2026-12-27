#pragma once
#include "../Interfaces/IRibbonPanel.h"
#include <cstddef>
#include <functional>
#include <limits>
#include <string>

namespace MapEditor {
namespace Core {
class IActiveSessionProvider;
}
namespace UI {
namespace Ribbon {

/**
 * Edit operations panel for the ribbon.
 * Provides Undo, Redo, Cut, Copy, Paste, Delete, Deselect, and Replace Items buttons.
 */
class EditPanel : public IRibbonPanel {
public:
    using ActionCallback = std::function<void()>;

    explicit EditPanel(Core::IActiveSessionProvider* session_provider);
    ~EditPanel() override = default;

    // IRibbonPanel interface
    const char* GetPanelName() const override { return "Edit"; }
    const char* GetPanelID() const override { return "Edit###RibbonEdit"; }
    void Render() override;

    void SetReplaceItemsCallback(ActionCallback cb) {
        on_replace_items_ = std::move(cb);
    }

private:
    void updateSelectionTooltips(size_t selection_count);
    void updatePasteTooltip(size_t clipboard_count);

    Core::IActiveSessionProvider* session_provider_;
    ActionCallback on_replace_items_;

    // Pre-reserved scratch buffers to achieve 0 heap allocations per frame.
    std::string cut_tooltip_;
    std::string copy_tooltip_;
    std::string delete_tooltip_;
    std::string paste_tooltip_;
    size_t cached_selection_count_ = std::numeric_limits<size_t>::max();
    size_t cached_clipboard_count_ = std::numeric_limits<size_t>::max();
};

} // namespace Ribbon
} // namespace UI
} // namespace MapEditor
