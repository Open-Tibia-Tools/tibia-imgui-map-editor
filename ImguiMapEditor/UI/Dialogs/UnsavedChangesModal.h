#pragma once

#include <functional>
#include <string>
#include <string_view>

namespace MapEditor {
namespace UI {

/**
 * ImGui modal for confirming unsaved changes (maps, replace rule sets, etc.).
 * Supports configurable unique popup IDs so multiple modal instances can coexist
 * safely in DialogContainer without Dear ImGui popup-ID collisions.
 */
class UnsavedChangesModal {
public:
  enum class Result {
    None,    // Modal still open or not shown
    Save,    // User chose to save
    Discard, // User chose to discard changes
    Cancel   // User cancelled the operation
  };

  using SaveCallback = std::function<void()>;

  explicit UnsavedChangesModal(std::string popup_id = "###UnsavedChangesModal");

  /**
   * Configure a unique Dear ImGui popup ID suffix (e.g. "###ReplaceUnsavedRulesModal").
   */
  void setPopupId(std::string popup_id);
  [[nodiscard]] const std::string &getPopupId() const noexcept {
    return popup_id_;
  }

  /**
   * Show the modal for a specific map (preserves existing map-close flow).
   * @param map_name Display name of the map (e.g. filename)
   */
  void show(const std::string &map_name);

  /**
   * Show the modal with custom title, primary message, and optional detail line.
   */
  void showCustom(std::string_view title, std::string_view message,
                  std::string_view detail_line = {});

  /**
   * Safely reset open/pending modal state without invoking Save/Discard callbacks.
   * Schedules a deferred popup close drained on the next render() call.
   */
  void reset() noexcept;

  /**
   * Render the modal. Call this every frame.
   * @return Result of user action, or None if still pending
   */
  Result render();

  /**
   * Check if modal is currently shown
   */
  [[nodiscard]] bool isOpen() const noexcept { return is_open_; }

  /**
   * Set callback to invoke when user chooses Save
   */
  void setSaveCallback(SaveCallback cb) { on_save_ = std::move(cb); }

  /**
   * Set callback to invoke when user chooses Discard
   */
  void setDiscardCallback(SaveCallback cb) { on_discard_ = std::move(cb); }

private:
  [[nodiscard]] std::string buildPopupTitle() const;

  bool is_open_ = false;
  bool should_open_ = false;
  std::string popup_id_ = "###UnsavedChangesModal";
  std::string title_ = "Unsaved Changes";
  std::string message_;
  std::string detail_line_;
  std::string active_popup_title_;
  std::string pending_close_title_;
  SaveCallback on_save_;
  SaveCallback on_discard_;
};

} // namespace UI
} // namespace MapEditor
