#pragma once
#include "Domain/Position.h"
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor {
namespace Brushes {
    class IBrush;
}
namespace Core {
    class IMapDocumentView;
    class ISessionHistoryView;
    class ISessionPasteView;
    class INotificationSink;
}
namespace Domain {
    struct Creature;
    struct Spawn;
    class Tile;
    class Item;
}
namespace Services {
    class ClipboardService;
    class SpriteManager;
}
}

namespace MapEditor::UI {

enum class BrushPickMode : uint8_t {
    Smart,
    Raw,
    Ground,
    Doodad,
    Collection,
    Door,
    Wall,
    WallDecoration,
    Carpet,
    Border,
    Table,
    Creature,
    Spawn,
    House,
    HouseExit,
    Waypoint,
    OptionalBorder,
    ProtectionZone,
    NoPvp,
    NoLogout,
    PvpZone
};

/**
 * Right-click context menu for map tiles/items.
 * Rendered as ImGui popup.
 */
class MapContextMenu {
public:
    using PropertiesCallback = std::function<void(Domain::Item*, const Domain::Position&)>;
    using GotoCallback = std::function<void(const Domain::Position&)>;
    // Passes active item server ID (selected item if available)
    using BrowseTileCallback = std::function<void(uint16_t item_server_id)>;
    using SelectBrushCallback = std::function<std::string(const Domain::Position&, const Domain::Item*, BrushPickMode)>;
    using CanSelectBrushCallback = std::function<bool(const Domain::Position&, const Domain::Item*, BrushPickMode)>;
    struct GroundBrushCandidate {
        Brushes::IBrush* brush = nullptr;
        std::string name;
    };
    using GetGroundBrushCandidatesCallback =
        std::function<std::vector<GroundBrushCandidate>(const Domain::Position&, const Domain::Item*)>;
    using SelectSpecificBrushCallback =
        std::function<std::string(Brushes::IBrush*)>;
    using RotateItemCallback = std::function<bool(const Domain::Position&, const Domain::Item*)>;
    using RotateCreatureCallback = std::function<bool(const Domain::Position&)>;
    using CanRotateItemCallback = std::function<bool(const Domain::Position&, const Domain::Item*)>;
    using SwitchDoorCallback = std::function<bool(const Domain::Position&, const Domain::Item*)>;
    using CanSwitchDoorCallback = std::function<bool(const Domain::Position&, const Domain::Item*)>;
    using DoorStateCallback = std::function<std::optional<bool>(const Domain::Position&, const Domain::Item*)>;
    using SpawnPropertiesCallback = std::function<void(Domain::Spawn*, const Domain::Position&)>;
    using CreaturePropertiesCallback =
        std::function<void(Domain::Creature*, const std::string&, const Domain::Position&)>;
    using FillSelectionLabelCallback = std::function<std::string()>;
    using FillSelectionCallback = std::function<bool()>;
    
    MapContextMenu();
    
    /**
     * Show the context menu at the given position.
     */
    void show(const Domain::Position& pos);
    
    struct SessionContext {
        Core::IMapDocumentView* document = nullptr;
        Core::ISessionHistoryView* history = nullptr;
        Core::ISessionPasteView* paste = nullptr;
    };

    /**
     * Render the context menu. Call each frame.
     */
    void render(
        SessionContext session,
        Services::ClipboardService* clipboard,
        PropertiesCallback on_properties = nullptr,
        GotoCallback on_goto = nullptr
    );
    
    void setBrowseTileCallback(BrowseTileCallback cb) { browse_tile_callback_ = std::move(cb); }
    void setSelectBrushCallback(SelectBrushCallback cb) { select_brush_callback_ = std::move(cb); }
    void setCanSelectBrushCallback(CanSelectBrushCallback cb) { can_select_brush_callback_ = std::move(cb); }
    void setGetGroundBrushCandidatesCallback(GetGroundBrushCandidatesCallback cb) {
      get_ground_brush_candidates_callback_ = std::move(cb);
      invalidateGroundCandidatesCache();
    }
    void setSelectSpecificBrushCallback(SelectSpecificBrushCallback cb) {
      select_specific_brush_callback_ = std::move(cb);
    }
    void setSpriteManager(Services::SpriteManager* sprite_manager) {
      sprite_manager_ = sprite_manager;
    }
    void setNotificationSink(Core::INotificationSink* sink) {
      notification_sink_ = sink;
    }
    void setRotateItemCallback(RotateItemCallback cb) { rotate_item_callback_ = std::move(cb); }
    void setRotateCreatureCallback(RotateCreatureCallback cb) { rotate_creature_callback_ = std::move(cb); }
    void setCanRotateItemCallback(CanRotateItemCallback cb) { can_rotate_item_callback_ = std::move(cb); }
    void setSwitchDoorCallback(SwitchDoorCallback cb) { switch_door_callback_ = std::move(cb); }
    void setCanSwitchDoorCallback(CanSwitchDoorCallback cb) { can_switch_door_callback_ = std::move(cb); }
    void setDoorStateCallback(DoorStateCallback cb) { door_state_callback_ = std::move(cb); }
    void setSpawnPropertiesCallback(SpawnPropertiesCallback cb) {
      spawn_properties_callback_ = std::move(cb);
    }
    void setCreaturePropertiesCallback(CreaturePropertiesCallback cb) {
      creature_properties_callback_ = std::move(cb);
    }
    void setFillSelectionLabelCallback(FillSelectionLabelCallback cb) {
      fill_selection_label_callback_ = std::move(cb);
    }
    void setFillSelectionCallback(FillSelectionCallback cb) {
      fill_selection_callback_ = std::move(cb);
    }
    
    bool isOpen() const { return is_open_; }
    
private:
    void renderTileActions(Core::IMapDocumentView* document,
                           const Core::ISessionHistoryView* history);
    void renderItemActions(Core::IMapDocumentView* document,
                           const Core::ISessionHistoryView* history);
    void renderClipboardActions(
        SessionContext session,
        Services::ClipboardService* clipboard
    );
    void renderNavigationActions();
    void renderBrushSelectionActions(const Core::IMapDocumentView* document,
                                     const Core::ISessionHistoryView* history);
    void renderGroundBrushSubmenu(const char* label,
                                  const Core::IMapDocumentView* document);
    void invalidateGroundCandidatesCache() noexcept;
    
    bool is_open_ = false;
    Domain::Position position_;
    const Domain::Tile* current_tile_ = nullptr;
    const Domain::Item* selected_item_ = nullptr;
    bool has_single_selection_context_ = false;
    std::vector<GroundBrushCandidate> ground_candidates_;
    bool ground_candidates_valid_ = false;
    Domain::Position ground_candidates_pos_{};
    const Domain::Tile* ground_candidates_tile_ = nullptr;
    const Domain::Item* ground_candidates_item_ = nullptr;
    uint32_t ground_candidates_map_rev_ = 0;
    PropertiesCallback properties_callback_;
    GotoCallback goto_callback_;
    BrowseTileCallback browse_tile_callback_;
    SelectBrushCallback select_brush_callback_;
    CanSelectBrushCallback can_select_brush_callback_;
    GetGroundBrushCandidatesCallback get_ground_brush_candidates_callback_;
    SelectSpecificBrushCallback select_specific_brush_callback_;
    Services::SpriteManager* sprite_manager_ = nullptr;
    Core::INotificationSink* notification_sink_ = nullptr;
    RotateItemCallback rotate_item_callback_;
    RotateCreatureCallback rotate_creature_callback_;
    CanRotateItemCallback can_rotate_item_callback_;
    SwitchDoorCallback switch_door_callback_;
    CanSwitchDoorCallback can_switch_door_callback_;
    DoorStateCallback door_state_callback_;
    SpawnPropertiesCallback spawn_properties_callback_;
    CreaturePropertiesCallback creature_properties_callback_;
    FillSelectionLabelCallback fill_selection_label_callback_;
    FillSelectionCallback fill_selection_callback_;
};

} // namespace MapEditor::UI
