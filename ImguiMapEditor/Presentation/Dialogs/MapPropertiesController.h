#pragma once

#include <cstdint>

namespace MapEditor {

namespace Core {
class IMapDocumentView;
class ISessionHistoryView;
} // namespace Core

namespace Domain {
class ChunkedMap;
} // namespace Domain

namespace Services {
class ClientVersionRegistry;
} // namespace Services

namespace UI {
class MapPropertiesDialog;
} // namespace UI

namespace Presentation {

/**
 * Value-ownable Presentation controller for the non-modal MapPropertiesDialog.
 * Binds open edits to SessionID so tab switches, closes, or map reloads can
 * never apply metadata to the wrong map, and commits via MapPropertyService
 * (recording MapPropertiesDelta undo history + marking the document dirty).
 */
class MapPropertiesController {
public:
  using SessionID = uint64_t;

  struct OpenContext {
    UI::MapPropertiesDialog *dialog = nullptr;
    const Domain::ChunkedMap *map = nullptr;
    const Services::ClientVersionRegistry *versions = nullptr;
    SessionID session_id = 0;
  };

  struct ProcessContext {
    UI::MapPropertiesDialog *dialog = nullptr;
    Core::IMapDocumentView *document = nullptr;
    Core::ISessionHistoryView *history = nullptr;
    SessionID active_session_id = 0;
    bool show_notifications = true;
  };

  [[nodiscard]] bool open(const OpenContext &ctx);

  void cancel(UI::MapPropertiesDialog *dialog = nullptr) noexcept;

  void cancelIfSession(SessionID session_id,
                       UI::MapPropertiesDialog *dialog = nullptr) noexcept;

  void processFrame(const ProcessContext &ctx);

  [[nodiscard]] bool isOpen() const noexcept { return open_; }
  [[nodiscard]] SessionID activeSessionId() const noexcept {
    return session_id_;
  }

private:
  bool open_ = false;
  SessionID session_id_ = 0;
  UI::MapPropertiesDialog *active_dialog_ = nullptr;
};

} // namespace Presentation
} // namespace MapEditor
