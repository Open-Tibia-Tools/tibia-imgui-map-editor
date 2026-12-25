#pragma once

namespace MapEditor::Services {
class ClipboardService;
}

namespace MapEditor::Core {

class IEditorSessionView;

/**
 * Narrow read/access interface to the active editor session and shared
 * clipboard, implemented by AppLogic::MapTabManager.
 * Decouples UI ribbon panels from concrete Application/MapTabManager.
 */
class IActiveSessionProvider {
public:
  virtual ~IActiveSessionProvider() = default;

  [[nodiscard]] virtual IEditorSessionView *getActiveSessionView() = 0;
  [[nodiscard]] virtual const IEditorSessionView *
  getActiveSessionView() const = 0;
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
