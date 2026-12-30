#pragma once

#include "Core/IActiveSessionProvider.h"
#include "Core/IEditorSessionView.h"
#include <cstdint>

namespace MapEditor::Core {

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

  [[nodiscard]] IEditorSessionView *
  findSessionById(uint64_t session_id, int *out_tab_index = nullptr) {
    if (out_tab_index) {
      *out_tab_index = -1;
    }
    if (session_id == 0u) {
      return nullptr;
    }
    const int count = getTabCount();
    for (int i = 0; i < count; ++i) {
      if (auto *s = getSession(i); s && s->getID() == session_id) {
        if (out_tab_index) {
          *out_tab_index = i;
        }
        return s;
      }
    }
    return nullptr;
  }

  [[nodiscard]] const IEditorSessionView *
  findSessionById(uint64_t session_id, int *out_tab_index = nullptr) const {
    if (out_tab_index) {
      *out_tab_index = -1;
    }
    if (session_id == 0u) {
      return nullptr;
    }
    const int count = getTabCount();
    for (int i = 0; i < count; ++i) {
      if (const auto *s = getSession(i); s && s->getID() == session_id) {
        if (out_tab_index) {
          *out_tab_index = i;
        }
        return s;
      }
    }
    return nullptr;
  }

protected:
  ISessionTabProvider() = default;
  ISessionTabProvider(const ISessionTabProvider &) = default;
  ISessionTabProvider &operator=(const ISessionTabProvider &) = default;
  ISessionTabProvider(ISessionTabProvider &&) = default;
  ISessionTabProvider &operator=(ISessionTabProvider &&) = default;
};

} // namespace MapEditor::Core
