#pragma once

#include "Application/AppWiringContext.h"
#include "Domain/Search/FindItemFilter.h"
#include "Domain/Search/SearchTypes.h"
#include "UI/Dialogs/Search/FindItemDialog.h"
#include "UI/Panels/SearchResultsPanel.h"

namespace MapEditor {

namespace AppLogic {
class EditorSession;
} // namespace AppLogic

namespace Core {
class IEditorSessionView;
} // namespace Core

namespace Services {
class ClientDataService;
} // namespace Services

/**
 * Coordinates wiring, lifecycle hooks, dialog/panel action dispatch, palette
 * brush selection, and safe live-entity property lookup for the Search & Find
 * subsystem. Keeps CallbackMediator and Application lean and focused.
 */
class SearchMediator {
public:
  void wire(const AppWiringContext &ctx);

  void onTabChanged(const AppLogic::EditorSession *session);

  void onSessionBound(const Core::IEditorSessionView *session,
                      const Services::ClientDataService *client_data);

  void onClientUnloaded();

  void openFindItemDialog(Domain::Search::SearchScope scope,
                          Domain::Search::FindItemDefaultAction default_action);

  void handleFindItemResult(UI::Dialogs::FindItemDialogResult &&result);

  void
  handleSearchResultsAction(const UI::Panels::SearchResultsPanelAction &action);

  void selectItemInPalette(const Domain::Search::FindItemSelectionKey &key,
                           bool is_npc = false);

private:
  AppWiringContext ctx_{};
};

} // namespace MapEditor
