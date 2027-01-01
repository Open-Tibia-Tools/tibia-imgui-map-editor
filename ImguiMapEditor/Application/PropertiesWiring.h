#pragma once

#include "Application/AppWiringContext.h"
#include "Core/TeleportPreviewTypes.h"
#include "Presentation/Dialogs/EntityPropertiesController.h"
#include "Presentation/MapContextActionDispatcher.h"
#include "Services/Properties/PropertyTypes.h"
#include <cstdint>

namespace MapEditor {

namespace AppLogic {
class EditorSession;
} // namespace AppLogic

namespace Rendering {
struct AnimationTicks;
} // namespace Rendering

/**
 * Dedicated Application-layer wiring collaborator for the Properties subsystem:
 * - Wires dockable BrowseTileWindow callbacks, MapInputController double-click
 *   and FE-3 teleport eyedropper hooks, HotkeyController Esc/Ctrl+B hooks, and
 *   WorkspaceController session-close cleanup.
 * - Builds ProcessContext / MapContextActionDispatcher::Context cleanly.
 * - Cancels all 3 properties controllers on tab switch, tab close, session
 *   destroy, map reload, and client unload.
 */
class PropertiesWiring {
public:
  static void wire(const AppWiringContext &ctx);

  static bool openEntityProperties(
      const AppWiringContext &ctx,
      const Services::Properties::PropertyTarget &target);

  static void cancelAll(DialogContainer *dialogs);

  static void cancelForTabSwitch(DialogContainer *dialogs);

  static void cancelForSession(DialogContainer *dialogs,
                               uint64_t session_id);

  static void flushBrowseTileEdit(const AppWiringContext &ctx,
                                  AppLogic::EditorSession *session);

  static void selectRawBrush(const AppWiringContext &ctx, uint16_t server_id);

  [[nodiscard]] static Core::TeleportPreviewProvider
  buildTeleportPreviewProvider(
      const AppWiringContext &ctx, AppLogic::EditorSession *active,
      const Rendering::AnimationTicks *anim_ticks = nullptr);
  static Core::TeleportPreviewProvider
  buildTeleportPreviewProvider(const AppWiringContext &&,
                               AppLogic::EditorSession *,
                               const Rendering::AnimationTicks * = nullptr) =
      delete;

  [[nodiscard]] static Presentation::EntityPropertiesController::ProcessContext
  buildEntityProcessContext(
      const AppWiringContext &ctx, AppLogic::EditorSession *active,
      const Rendering::AnimationTicks *anim_ticks = nullptr);
  static Presentation::EntityPropertiesController::ProcessContext
  buildEntityProcessContext(const AppWiringContext &&,
                            AppLogic::EditorSession *,
                            const Rendering::AnimationTicks * = nullptr) =
      delete;

  [[nodiscard]] static Presentation::MapContextActionDispatcher::Context
  buildContextMenuDispatchContext(const AppWiringContext &ctx,
                                  AppLogic::EditorSession &active);

  static void processBrowseTileFrame(const AppWiringContext &ctx,
                                     AppLogic::EditorSession *active,
                                     bool op_running = false,
                                     bool registries_busy = false);

  static void processDialogsFrame(
      const AppWiringContext &ctx, AppLogic::EditorSession *active,
      const Rendering::AnimationTicks *anim_ticks = nullptr,
      bool read_only = false);
};

} // namespace MapEditor
