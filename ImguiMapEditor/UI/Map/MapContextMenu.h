#pragma once

#include "Brushes/BrushPickTypes.h"
#include "Domain/Position.h"
#include "UI/Utils/MenuIconWidgets.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <imgui.h>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor {
namespace Brushes {
class BrushRegistry;
}
namespace Core {
class IMapDocumentView;
class ISessionHistoryView;
class ISessionPasteView;
class INotificationSink;
} // namespace Core
namespace Domain {
class ChunkedMap;
struct Creature;
struct Spawn;
class Tile;
class Item;
} // namespace Domain
namespace Services {
class ClipboardService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace Services
} // namespace MapEditor

namespace MapEditor::UI {

using BrushPickMode = Brushes::BrushPickMode;

/**
 * Right-click context menu for map tiles/items.
 * Rendered as ImGui popup with aligned icon columns, dynamic 16x16 brush
 * sprites for single candidates, and clickable expandable submenus when
 * multiple candidates match on the tile.
 */
class MapContextMenu {
public:
  static constexpr size_t kBrushOptionCount = 14;

  struct BrushCandidate {
    Brushes::ResolvedBrushSelection selection;
    std::string name;
  };

  struct BrushVisualIconContext {
    const Core::IMapDocumentView *document = nullptr;
    Services::SpriteManager *sprite_manager = nullptr;
    const Services::TechnicalItemRegistry *technical_items = nullptr;
  };

  [[nodiscard]] static Utils::MenuVisualIcon resolveBrushCandidateIcon(
      const BrushCandidate &candidate, BrushPickMode mode,
      const char *fallback_glyph, const BrushVisualIconContext &ctx);

  struct BrushCandidateGroup {
    std::vector<BrushCandidate> candidates;
    size_t primaryIndex = 0;

    [[nodiscard]] bool empty() const noexcept { return candidates.empty(); }
    [[nodiscard]] size_t size() const noexcept { return candidates.size(); }
    [[nodiscard]] size_t resolvedPrimaryIndex() const noexcept {
      return primaryIndex < candidates.size() ? primaryIndex : 0u;
    }
    void clear() noexcept {
      candidates.clear();
      primaryIndex = 0;
    }
  };

  using PropertiesCallback =
      std::function<void(Domain::Item *, const Domain::Position &)>;
  using GotoCallback = std::function<void(const Domain::Position &)>;
  // Passes active item server ID (selected item if available)
  using BrowseTileCallback = std::function<void(uint16_t item_server_id)>;
  using GetBrushCandidatesCallback = std::function<BrushCandidateGroup(
      const Domain::Position &, const Domain::Item *, BrushPickMode)>;
  using SelectBrushCandidateCallback =
      std::function<std::string(const Brushes::ResolvedBrushSelection &)>;
  using RotateItemCallback =
      std::function<bool(const Domain::Position &, const Domain::Item *)>;
  using RotateCreatureCallback = std::function<bool(const Domain::Position &)>;
  using CanRotateItemCallback =
      std::function<bool(const Domain::Position &, const Domain::Item *)>;
  using SwitchDoorCallback =
      std::function<bool(const Domain::Position &, const Domain::Item *)>;
  using CanSwitchDoorCallback =
      std::function<bool(const Domain::Position &, const Domain::Item *)>;
  using DoorStateCallback = std::function<std::optional<bool>(
      const Domain::Position &, const Domain::Item *)>;
  using SpawnPropertiesCallback =
      std::function<void(Domain::Spawn *, const Domain::Position &)>;
  using CreaturePropertiesCallback = std::function<void(
      Domain::Creature *, const std::string &, const Domain::Position &)>;
  using FillSelectionLabelCallback = std::function<std::string()>;
  using FillSelectionCallback = std::function<bool()>;
  using BulkSpawnActionCallback = std::function<void()>;
  using SearchItemOnMapCallback = std::function<void(uint32_t server_id)>;
  using SearchCreatureOnMapCallback =
      std::function<void(const std::string &creature_name)>;

  MapContextMenu();

  /**
   * Show the context menu at the given position.
   */
  void show(const Domain::Position &pos);

  struct SessionContext {
    Core::IMapDocumentView *document = nullptr;
    Core::ISessionHistoryView *history = nullptr;
    Core::ISessionPasteView *paste = nullptr;
  };

  /**
   * Render the context menu. Call each frame.
   */
  void render(SessionContext session, Services::ClipboardService *clipboard,
              PropertiesCallback on_properties = nullptr,
              GotoCallback on_goto = nullptr);

  void setBrowseTileCallback(BrowseTileCallback cb) {
    browse_tile_callback_ = std::move(cb);
  }
  void setGetBrushCandidatesCallback(GetBrushCandidatesCallback cb) {
    get_brush_candidates_callback_ = std::move(cb);
    invalidateCandidatesCache();
  }
  void setSelectBrushCandidateCallback(SelectBrushCandidateCallback cb) {
    select_brush_candidate_callback_ = std::move(cb);
  }
  void setSpriteManager(Services::SpriteManager *sprite_manager) {
    sprite_manager_ = sprite_manager;
  }
  void setTechnicalItemRegistry(
      const Services::TechnicalItemRegistry *technical_items) {
    technical_items_ = technical_items;
  }
  void setBrushRegistry(const Brushes::BrushRegistry *brush_registry) {
    brush_registry_ = brush_registry;
    invalidateCandidatesCache();
  }
  void setNotificationSink(Core::INotificationSink *sink) {
    notification_sink_ = sink;
  }
  void setRotateItemCallback(RotateItemCallback cb) {
    rotate_item_callback_ = std::move(cb);
  }
  void setRotateCreatureCallback(RotateCreatureCallback cb) {
    rotate_creature_callback_ = std::move(cb);
  }
  void setCanRotateItemCallback(CanRotateItemCallback cb) {
    can_rotate_item_callback_ = std::move(cb);
  }
  void setSwitchDoorCallback(SwitchDoorCallback cb) {
    switch_door_callback_ = std::move(cb);
  }
  void setCanSwitchDoorCallback(CanSwitchDoorCallback cb) {
    can_switch_door_callback_ = std::move(cb);
  }
  void setDoorStateCallback(DoorStateCallback cb) {
    door_state_callback_ = std::move(cb);
  }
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
  void setChangeSpawnSizeCallback(BulkSpawnActionCallback cb) {
    change_spawn_size_callback_ = std::move(cb);
  }
  void setChangeSpawnTimerCallback(BulkSpawnActionCallback cb) {
    change_spawn_timer_callback_ = std::move(cb);
  }
  void setSearchItemOnMapCallback(SearchItemOnMapCallback cb) {
    search_item_on_map_callback_ = std::move(cb);
  }
  void setSearchCreatureOnMapCallback(SearchCreatureOnMapCallback cb) {
    search_creature_on_map_callback_ = std::move(cb);
  }

  [[nodiscard]] bool isOpen() const { return is_open_; }

private:
  void renderTileActions(Core::IMapDocumentView *document,
                         const Core::ISessionHistoryView *history);
  void renderItemActions(Core::IMapDocumentView *document,
                         const Core::ISessionHistoryView *history);
  void renderClipboardActions(SessionContext session,
                              Services::ClipboardService *clipboard);
  void renderBrushSelectionActions(const Core::IMapDocumentView *document,
                                   const Core::ISessionHistoryView *history);
  void renderBrushCandidateSubmenu(const char *label, const char *category_icon,
                                   BrushPickMode mode,
                                   const BrushCandidateGroup &group,
                                   const Core::IMapDocumentView *document);
  void invalidateCandidatesCache() noexcept;
  void invalidateBulkSpawnCache() noexcept;
  void refreshBulkSpawnCache(const Core::IMapDocumentView *document,
                             const Core::ISessionHistoryView *history) noexcept;

  bool is_open_ = false;
  Domain::Position position_;
  const Domain::Tile *current_tile_ = nullptr;
  const Domain::Item *selected_item_ = nullptr;
  bool has_single_selection_context_ = false;
  std::array<BrushCandidateGroup, kBrushOptionCount> cached_candidates_{};
  bool candidates_cache_valid_ = false;
  const Domain::ChunkedMap *candidates_cache_map_ = nullptr;
  Domain::Position candidates_cache_pos_{};
  const Domain::Tile *candidates_cache_tile_ = nullptr;
  const Domain::Item *candidates_cache_item_ = nullptr;
  uint8_t candidates_cache_sel_type_ = 0;
  uint32_t candidates_cache_map_rev_ = 0;
  uint64_t candidates_cache_map_epoch_ = 0;
  uint64_t candidates_cache_brush_epoch_ = 0;
  bool bulk_spawn_cache_valid_ = false;
  const Domain::ChunkedMap *bulk_spawn_cache_map_ = nullptr;
  uint64_t bulk_spawn_cache_sel_rev_ = 0;
  uint64_t bulk_spawn_cache_map_epoch_ = 0;
  uint32_t bulk_spawn_cache_map_rev_ = 0;
  bool cached_has_selected_spawn_ = false;
  bool cached_has_selected_monster_ = false;
  ImGuiID pressed_submenu_header_id_ = 0;

  PropertiesCallback properties_callback_;
  GotoCallback goto_callback_;
  BrowseTileCallback browse_tile_callback_;
  GetBrushCandidatesCallback get_brush_candidates_callback_;
  SelectBrushCandidateCallback select_brush_candidate_callback_;
  Services::SpriteManager *sprite_manager_ = nullptr;
  const Services::TechnicalItemRegistry *technical_items_ = nullptr;
  const Brushes::BrushRegistry *brush_registry_ = nullptr;
  Core::INotificationSink *notification_sink_ = nullptr;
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
  BulkSpawnActionCallback change_spawn_size_callback_;
  BulkSpawnActionCallback change_spawn_timer_callback_;
  SearchItemOnMapCallback search_item_on_map_callback_;
  SearchCreatureOnMapCallback search_creature_on_map_callback_;
};

} // namespace MapEditor::UI
