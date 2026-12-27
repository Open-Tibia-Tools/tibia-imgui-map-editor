#pragma once

#include <string>
#include <utility>

namespace MapEditor {
namespace UI {

/**
 * Generic confirmation dialog for destructive operations.
 * Shows a warning message and OK/Cancel buttons.
 */
class ConfirmationDialog {
public:
    enum class Result {
        None,       // Dialog still open
        Confirmed,  // User clicked OK/Confirm
        Cancelled   // User clicked Cancel
    };

    /**
     * Show the confirmation dialog.
     * @param title Dialog title
     * @param message Warning message to display
     * @param confirm_label Label for confirm button (default: "OK")
     * @param destructive Style confirm CTA in destructive red when true
     * @param confirm_icon Optional FontAwesome glyph prefix (e.g. ICON_FA_PLAY)
     */
    void show(const std::string& title, 
              const std::string& message,
              const std::string& confirm_label = "OK",
              bool destructive = false,
              const std::string& confirm_icon = {});
    
    /**
     * Reset pending/open dialog state without invoking confirmation.
     */
    void reset() noexcept {
        if (is_open_ && !title_.empty()) {
            pending_close_title_ = std::move(title_);
        }
        should_open_ = false;
        is_open_ = false;
        destructive_ = false;
        title_.clear();
        message_.clear();
        confirm_label_.clear();
        confirm_icon_.clear();
    }
    
    /**
     * Render the dialog. Call every frame.
     * @return Result of user action
     */
    Result render();
    
    /**
     * Check if dialog is open
     */
    bool isOpen() const { return is_open_; }

private:
    bool should_open_ = false;
    bool is_open_ = false;
    bool destructive_ = false;
    std::string title_;
    std::string message_;
    std::string confirm_label_;
    std::string confirm_icon_;
    std::string pending_close_title_;
};

} // namespace UI
} // namespace MapEditor
