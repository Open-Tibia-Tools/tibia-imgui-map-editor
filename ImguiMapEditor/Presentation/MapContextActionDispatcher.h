#pragma once

#include "Domain/Position.h"
#include "UI/Map/MapContextAction.h"
#include <cstdint>
#include <functional>
#include <string>

namespace MapEditor {

namespace Brushes {
class BrushController;
class BrushRegistry;
} // namespace Brushes

namespace Core {
class ICanvasModeService;
class IMapDocumentView;
class ISessionHistoryView;
class ISessionPasteView;
namespace UserFeedback {
class IFeedbackSink;
}
} // namespace Core

namespace Services {
class ClientDataService;
class ClipboardService;
struct ViewSettings;
namespace Properties {
class PropertyUniquenessIndex;
} // namespace Properties
} // namespace Services

namespace UI {
class BrowseFieldDialog;
class BrowseTileWindow;
class BulkSpawnValueDialog;
class EntityPropertiesWindow;
class MapPanel;
class PaletteWindowManager;
namespace Dialogs {
class FindItemDialog;
} // namespace Dialogs
} // namespace UI

namespace Presentation {

class BrowseFieldController;
class BulkSpawnDialogController;
class EntityPropertiesController;

/**
 * BE-7: Single typed std::visit dispatcher for UI::MapContextAction emitted by
 * UI::MapContextMenu. Eliminates all 18 proxy std::function callbacks on
 * MainWindow and CallbackMediator.
 */
class MapContextActionDispatcher {
public:
  struct Context {
    Core::IMapDocumentView *document = nullptr;
    Core::ISessionHistoryView *history = nullptr;
    Core::ISessionPasteView *paste = nullptr;
    uint64_t session_id = 0;

    Services::ClipboardService *clipboard = nullptr;
    const Services::ClientDataService *client_data = nullptr;
    Services::ViewSettings *view_settings = nullptr;
    Services::Properties::PropertyUniquenessIndex *uniqueness_index = nullptr;
    Brushes::BrushController *brush_controller = nullptr;
    Brushes::BrushRegistry *brush_registry = nullptr;
    Core::ICanvasModeService *mode_coordinator = nullptr;

    UI::MapPanel *map_panel = nullptr;
    UI::BrowseTileWindow *browse_tile = nullptr;
    UI::PaletteWindowManager *palette_window_manager = nullptr;

    EntityPropertiesController *entity_properties_controller = nullptr;
    UI::EntityPropertiesWindow *entity_properties_window = nullptr;
    UI::Dialogs::FindItemDialog *find_item_dialog = nullptr;

    BrowseFieldController *browse_field_controller = nullptr;
    UI::BrowseFieldDialog *browse_field_dialog = nullptr;

    BulkSpawnDialogController *bulk_spawn_controller = nullptr;
    UI::BulkSpawnValueDialog *bulk_spawn_dialog = nullptr;

    std::function<void(uint32_t)> on_search_item;
    std::function<void(const std::string &)> on_search_creature;
    std::function<void()> on_replace_selected_tiles;
    std::function<void(const Domain::Position &)> on_jump_to_pos;

    bool show_notifications = true;
    Core::UserFeedback::IFeedbackSink *feedback = nullptr;
  };

  static bool dispatch(const UI::MapContextAction &action, const Context &ctx);
};

} // namespace Presentation
} // namespace MapEditor
