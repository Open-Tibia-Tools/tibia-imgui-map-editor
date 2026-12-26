#pragma once

#include "Domain/Position.h"
#include "Services/Properties/PropertyTypes.h"
#include "UI/Dialogs/Properties/BrowseFieldDialog.h"
#include <cstdint>
#include <functional>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
} // namespace Brushes

namespace Core {
class IMapDocumentView;
class ISessionHistoryView;
} // namespace Core

namespace Domain {
class ChunkedMap;
} // namespace Domain

namespace Services {
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
namespace Properties {
class PropertyUniquenessIndex;
} // namespace Properties
} // namespace Services

namespace Presentation {

/**
 * Value-ownable Presentation controller for the separate non-modal
 * BrowseFieldDialog popup. Routes item stack edits (reorder, rotate, switch
 * door, delete) through PropertyPlanner/PropertyApplier and hands off
 * OpenProperties to EntityPropertiesController.
 */
class BrowseFieldController {
public:
  using SessionID = uint64_t;
  using OpenPropertiesCallback =
      std::function<void(const Services::Properties::PropertyTarget &)>;
  using SelectRawCallback = std::function<void(uint16_t)>;

  struct OpenContext {
    UI::BrowseFieldDialog *dialog = nullptr;
    const Domain::ChunkedMap *map = nullptr;
    SessionID session_id = 0;
    uint64_t initial_item_instance_id = 0;
  };

  struct ProcessContext {
    UI::BrowseFieldDialog *dialog = nullptr;
    Core::IMapDocumentView *document = nullptr;
    Core::ISessionHistoryView *history = nullptr;
    Services::ClientDataService *client_data = nullptr;
    Services::SpriteManager *sprite_manager = nullptr;
    const Brushes::BrushRegistry *brushes = nullptr;
    const Services::TechnicalItemRegistry *technical_items = nullptr;
    Services::Properties::PropertyUniquenessIndex *uniqueness_index = nullptr;
    SessionID active_session_id = 0;
    OpenPropertiesCallback on_open_properties;
    SelectRawCallback on_select_raw;
    bool show_notifications = true;
  };

  [[nodiscard]] bool openForTile(const Domain::Position &pos,
                                 const OpenContext &ctx);

  void cancel(UI::BrowseFieldDialog *dialog = nullptr) noexcept;

  void cancelIfSession(SessionID session_id,
                       UI::BrowseFieldDialog *dialog = nullptr) noexcept;

  void processFrame(const ProcessContext &ctx);

  // Dispatches one typed BrowseFieldAction against the bound tile/session.
  [[nodiscard]] bool handleAction(const UI::BrowseFieldAction &action,
                                  const ProcessContext &ctx);

  [[nodiscard]] bool isOpen() const noexcept { return open_; }
  [[nodiscard]] SessionID activeSessionId() const noexcept {
    return session_id_;
  }
  [[nodiscard]] const Domain::Position &getTilePosition() const noexcept {
    return tile_pos_;
  }

private:
  bool open_ = false;
  SessionID session_id_ = 0;
  Domain::Position tile_pos_{};
  UI::BrowseFieldDialog *active_dialog_ = nullptr;
};

} // namespace Presentation
} // namespace MapEditor
