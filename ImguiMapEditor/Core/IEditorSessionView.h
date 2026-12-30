#pragma once

#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Core/ISessionPasteView.h"
#include "Core/ISessionUiState.h"
#include <cstddef>
#include <cstdint>
#include <string>

namespace MapEditor::Core {

/**
 * Thin composite session interface for full-canvas orchestrators (MapPanel,
 * MapPanelInput, MainWindow, MenuBar, WorkspaceController, EditorSession).
 * Single-concern consumers should depend only on the narrow role interface(s)
 * they actually require: IMapDocumentView, ISessionHistoryView,
 * ISessionPasteView, or ISessionUiState.
 */
class IEditorSessionView : public IMapDocumentView,
                           public ISessionHistoryView,
                           public ISessionPasteView,
                           public ISessionUiState {
public:
  using SessionID = uint64_t;

  ~IEditorSessionView() override = default;

  // Session identity & metadata
  [[nodiscard]] virtual SessionID getID() const noexcept = 0;
  [[nodiscard]] virtual std::string getDisplayName() const = 0;
  [[nodiscard]] virtual bool isModified() const = 0;

  // Session-level search/index maintenance after bulk map mutations
  virtual void reconcileTrackedSearchResults() = 0;
  virtual void invalidateUniquenessIndex() noexcept = 0;
  virtual void notifyFormatProfileChanged() {}

  // Session-level selection transforms
  virtual size_t borderizeSelection() = 0;
  virtual size_t randomizeSelection() = 0;
  virtual size_t rotateSelection(bool clockwise = true) = 0;

protected:
  IEditorSessionView() = default;
  IEditorSessionView(const IEditorSessionView &) = default;
  IEditorSessionView &operator=(const IEditorSessionView &) = default;
  IEditorSessionView(IEditorSessionView &&) = default;
  IEditorSessionView &operator=(IEditorSessionView &&) = default;
};

} // namespace MapEditor::Core
