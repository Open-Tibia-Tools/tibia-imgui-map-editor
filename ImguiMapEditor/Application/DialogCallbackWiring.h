#pragma once

#include "Application/AppWiringContext.h"

namespace MapEditor {

namespace Core {
class IEditorSessionView;
} // namespace Core

/**
 * Dedicated Application-layer wiring collaborator for dialog controllers,
 * modal open helpers, preferences/file-dialog setup, and secondary-client
 * preference callbacks.
 */
class DialogCallbackWiring {
public:
  static void wire(const AppWiringContext &ctx);
  static void openClientConfiguration(AppStateManager *state_manager,
                                      ClientVersionManager *version_manager,
                                      DialogContainer *dialogs);
  static void openMapProperties(const AppWiringContext &ctx);
  static void openExportMinimap(const AppWiringContext &ctx);
  static void bindParityValidatorSession(const AppWiringContext &ctx,
                                         Core::IEditorSessionView *session);
};

} // namespace MapEditor
