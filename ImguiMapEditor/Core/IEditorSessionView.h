#pragma once

#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Core/ISessionPasteView.h"
#include "Core/ISessionUiState.h"

namespace MapEditor::Core {

/**
 * Thin composite session interface for full-canvas orchestrators (MapPanel,
 * MapPanelInput, EditorSession). Single-concern consumers should depend only
 * on the narrow role interface(s) they actually require: IMapDocumentView,
 * ISessionHistoryView, ISessionPasteView, or ISessionUiState.
 */
class IEditorSessionView : public IMapDocumentView,
                           public ISessionHistoryView,
                           public ISessionPasteView,
                           public ISessionUiState {
public:
  ~IEditorSessionView() override = default;

protected:
  IEditorSessionView() = default;
  IEditorSessionView(const IEditorSessionView &) = default;
  IEditorSessionView &operator=(const IEditorSessionView &) = default;
  IEditorSessionView(IEditorSessionView &&) = default;
  IEditorSessionView &operator=(IEditorSessionView &&) = default;
};

} // namespace MapEditor::Core
