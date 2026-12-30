#pragma once

#include "Application/AppWiringContext.h"

namespace MapEditor {

/**
 * Dedicated Application-layer wiring collaborator for UI command surfaces:
 * StartupController, MenuBar, Ribbon FilePanel, PaletteWindowManager,
 * cleanup menu actions, and HotkeyController map/palette actions.
 */
class UiCallbackWiring {
public:
  static void wire(const AppWiringContext &ctx);
};

} // namespace MapEditor
