#pragma once

#include "Application/AppWiringContext.h"

namespace MapEditor {

/**
 * Stateless startup mediator that orchestrates callback wiring across
 * DialogCallbackWiring, MapCallbackWiring, UiCallbackWiring, PropertiesWiring,
 * SearchMediator, ReplaceMediator, MainWindow, and SessionLifecycleManager.
 */
class CallbackMediator {
public:
  /**
   * Wire all startup callbacks across every subsystem collaborator.
   */
  static void wireAll(const AppWiringContext &ctx);
};

} // namespace MapEditor
