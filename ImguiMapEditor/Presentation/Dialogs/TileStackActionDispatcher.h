#pragma once

#include "Domain/Position.h"
#include "Services/Properties/PropertyTypes.h"
#include "UI/Map/MapContextAction.h"
#include "UI/Widgets/Properties/TileStackTypes.h"
#include <cstdint>
#include <functional>
#include <optional>

namespace MapEditor {

namespace Brushes {
class BrushController;
class BrushRegistry;
} // namespace Brushes

namespace Core {
class IMapDocumentView;
class ISessionHistoryView;
namespace UserFeedback {
class IFeedbackSink;
}
} // namespace Core

namespace Services {
class ClientDataService;
} // namespace Services

namespace Presentation {

/**
 * Shared Presentation dispatcher for UI::Properties::TileStackAction used by
 * BrowseTileController and BrowseFieldController.
 *
 * Routes all tile-stack mutations directly through
 * Services::Properties::TileActionService with one canonical callback contract
 * per action kind, returning a structured Result so each caller can synchronize
 * its own view state cleanly.
 */
namespace TileStackActionDispatcher {

struct Context {
  Core::IMapDocumentView *document = nullptr;
  Core::ISessionHistoryView *history = nullptr;
  const Services::ClientDataService *client_data = nullptr;
  const Brushes::BrushRegistry *brushes = nullptr;
  Brushes::BrushRegistry *mutable_brushes = nullptr;
  const Brushes::BrushController *brush_controller = nullptr;

  Domain::Position tile_pos{};
  Services::Properties::PropertyTarget selected_target{};

  std::function<void(const Services::Properties::PropertyTarget &)>
      on_open_properties;
  std::function<void(uint16_t)> on_select_raw;
  std::function<bool(const UI::MapContextAction &)> on_context_action;
  // Optional override when a caller needs custom pre/post-delete coordination
  // (e.g. BrowseTileController computing a surviving selection target first).
  std::function<bool(const Services::Properties::PropertyTarget &)>
      on_delete_target;

  bool show_notifications = true;
  bool notify_noop_actions = false;
  Core::UserFeedback::IFeedbackSink *feedback = nullptr;
};

struct Result {
  bool handled = false;
  bool mutated = false;
  std::optional<Services::Properties::PropertyTarget> updated_target;
};

[[nodiscard]] Result dispatch(const UI::Properties::TileStackAction &action,
                              const Context &ctx);

} // namespace TileStackActionDispatcher
} // namespace Presentation
} // namespace MapEditor
