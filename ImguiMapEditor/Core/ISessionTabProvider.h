#pragma once

#include "Core/IActiveSessionProvider.h"

namespace MapEditor::Core {

class IEditorSessionView;

/**
 * Narrow tab & session management interface implemented by
 * AppLogic::MapTabManager. Extends IActiveSessionProvider with tab enumeration,
 * active-tab selection, and composite IEditorSessionView access so Presentation
 * and Controllers layers never include concrete Application/MapTabManager.h or
 * Application/EditorSession.h.
 */
class ISessionTabProvider : public IActiveSessionProvider {
public:
  ~ISessionTabProvider() override = default;

  [[nodiscard]] virtual IEditorSessionView *getActiveSession() = 0;
  [[nodiscard]] virtual const IEditorSessionView *getActiveSession() const = 0;
  [[nodiscard]] virtual int getTabCount() const = 0;
  [[nodiscard]] virtual IEditorSessionView *getSession(int index) = 0;
  [[nodiscard]] virtual const IEditorSessionView *getSession(int index) const = 0;
  [[nodiscard]] virtual int getActiveTabIndex() const = 0;
  virtual void setActiveTab(int index) = 0;

protected:
  ISessionTabProvider() = default;
  ISessionTabProvider(const ISessionTabProvider &) = default;
  ISessionTabProvider &operator=(const ISessionTabProvider &) = default;
  ISessionTabProvider(ISessionTabProvider &&) = default;
  ISessionTabProvider &operator=(ISessionTabProvider &&) = default;
};

} // namespace MapEditor::Core
