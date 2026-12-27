#pragma once

#include <string>
#include <utility>

namespace MapEditor {
namespace UI {

/**
 * Generic modal confirmation dialog for destructive operations and validation
 * warnings. Supports 2-button Pattern A ([Confirm] [Cancel]), optional
 * 3-button Pattern A ([Confirm] [Extra] [Cancel]), optional confirm CTA icon,
 * and bounded scrollable body for long summaries.
 */
class ConfirmationDialog {
public:
  enum class Result {
    None,        // Dialog still open
    Confirmed,   // User clicked primary confirm button
    ExtraAction, // User clicked optional middle utility button
    Cancelled    // User clicked cancel button or pressed Esc
  };

  /**
   * Show the confirmation dialog.
   * @param title Dialog title
   * @param message Warning message to display
   * @param confirm_label Label for confirm button (default: "OK")
   * @param destructive Style confirm CTA in destructive red when true
   * @param cancel_label Label for cancel/escape button (default: "Cancel")
   * @param extra_action_label Optional middle utility button label (hidden if empty)
   * @param confirm_icon Optional FontAwesome glyph prefix for confirm CTA
   */
  void show(const std::string &title, const std::string &message,
            const std::string &confirm_label = "OK", bool destructive = false,
            const std::string &cancel_label = "Cancel",
            const std::string &extra_action_label = "",
            const std::string &confirm_icon = "");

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
    cancel_label_.clear();
    extra_action_label_.clear();
    confirm_icon_.clear();
  }

  /**
   * Render the dialog. Call every frame.
   * @return Result of user action
   */
  [[nodiscard]] Result render();

  [[nodiscard]] bool isOpen() const noexcept { return is_open_; }
  [[nodiscard]] const std::string &getTitle() const noexcept { return title_; }
  [[nodiscard]] const std::string &getMessage() const noexcept {
    return message_;
  }
  [[nodiscard]] const std::string &getConfirmLabel() const noexcept {
    return confirm_label_;
  }
  [[nodiscard]] const std::string &getCancelLabel() const noexcept {
    return cancel_label_;
  }
  [[nodiscard]] const std::string &getExtraActionLabel() const noexcept {
    return extra_action_label_;
  }
  [[nodiscard]] const std::string &getConfirmIcon() const noexcept {
    return confirm_icon_;
  }

private:
  bool should_open_ = false;
  bool is_open_ = false;
  bool destructive_ = false;
  std::string title_;
  std::string message_;
  std::string confirm_label_;
  std::string cancel_label_;
  std::string extra_action_label_;
  std::string confirm_icon_;
  std::string pending_close_title_;
};

} // namespace UI
} // namespace MapEditor
