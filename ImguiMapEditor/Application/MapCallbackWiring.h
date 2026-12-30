#pragma once

#include "Application/AppWiringContext.h"

namespace MapEditor {

namespace Brushes {
class BrushController;
} // namespace Brushes

/**
 * Dedicated Application-layer wiring collaborator for map operations,
 * tab/session lifecycle synchronization, map input, and minimap callbacks.
 */
class MapCallbackWiring {
public:
  static void wire(const AppWiringContext &ctx);
  static void wireBrushController(Brushes::BrushController *brush_controller,
                                  AppLogic::MapTabManager *tab_manager);
  static void createInstantUnnamedMap(const AppWiringContext &ctx);
};

} // namespace MapEditor
