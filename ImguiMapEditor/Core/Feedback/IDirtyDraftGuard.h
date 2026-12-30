#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace MapEditor::Core::UserFeedback {

enum class DraftGuardScope : uint8_t {
  AppWide,
  SessionScoped,
};

struct DirtyDraftInfo {
  std::string display_name;        // e.g. "Client Configuration", "Replace Rules"
  std::string detail_line;         // e.g. "2 unsaved profile changes"
  std::string save_label = "Save"; // "Apply" for Map/Entity Properties
  bool can_save = true;
};

/**
 * Narrow interface implemented by heavy editors/dialogs with uncommitted draft
 * state so CloseFlowCoordinator can guard unsaved changes uniformly before
 * closing tabs, switching clients, or exiting the application.
 */
class IDirtyDraftGuard {
public:
  virtual ~IDirtyDraftGuard() = default;

  [[nodiscard]] virtual DraftGuardScope guardScope() const noexcept = 0;

  [[nodiscard]] virtual std::optional<DirtyDraftInfo>
  inspectDirtyDraft(std::optional<uint64_t> session_id_filter) const = 0;

  virtual void saveDirtyDraft(std::optional<uint64_t> session_id_filter,
                              std::function<void(bool saved)> on_done) = 0;
  virtual void
  discardDirtyDraft(std::optional<uint64_t> session_id_filter) = 0;
};

} // namespace MapEditor::Core::UserFeedback
