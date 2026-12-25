#pragma once

namespace MapEditor::Services {
class ClipboardService;
}

namespace MapEditor::Core {

class IMapDocumentView;
class ISessionHistoryView;
class ISessionPasteView;

/**
 * Narrow access interface to the active editor session's role views and shared
 * clipboard, implemented by AppLogic::MapTabManager.
 * Decouples UI ribbon panels from concrete Application/MapTabManager and the
 * composite IEditorSessionView.
 */
class IActiveSessionProvider {
public:
  virtual ~IActiveSessionProvider() = default;

  [[nodiscard]] virtual IMapDocumentView *getActiveDocumentView() = 0;
  [[nodiscard]] virtual const IMapDocumentView *
  getActiveDocumentView() const = 0;
  [[nodiscard]] virtual ISessionHistoryView *getActiveHistoryView() = 0;
  [[nodiscard]] virtual const ISessionHistoryView *
  getActiveHistoryView() const = 0;
  [[nodiscard]] virtual ISessionPasteView *getActivePasteView() = 0;
  [[nodiscard]] virtual const ISessionPasteView *
  getActivePasteView() const = 0;
  [[nodiscard]] virtual Services::ClipboardService *getClipboardService() = 0;
  [[nodiscard]] virtual const Services::ClipboardService *
  getClipboardService() const = 0;

protected:
  IActiveSessionProvider() = default;
  IActiveSessionProvider(const IActiveSessionProvider &) = default;
  IActiveSessionProvider &operator=(const IActiveSessionProvider &) = default;
  IActiveSessionProvider(IActiveSessionProvider &&) = default;
  IActiveSessionProvider &operator=(IActiveSessionProvider &&) = default;
};

} // namespace MapEditor::Core
