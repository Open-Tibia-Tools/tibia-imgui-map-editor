#pragma once

#include "Application/MapTabManager.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Position.h"
#include "MenuBar.h"
#include "Rendering/Map/MapRenderer.h"
#include "Services/ViewSettings.h"
#include "UI/Dialogs/Properties/CreaturePropertiesDialog.h"
#include "UI/Dialogs/Properties/ItemPropertiesDialog.h"
#include "UI/Dialogs/Properties/SpawnPropertiesDialog.h"
#include "UI/Map/MapContextMenu.h"
#include "UI/Map/MapPanel.h"
#include "UI/Windows/IngameBoxWindow.h"
#include <cstdint>
#include <functional>
#include <string>
#include <utility>

namespace MapEditor::Rendering {
class MapRenderer;
struct AnimationTicks;
class RenderingManager;
} // namespace MapEditor::Rendering

namespace MapEditor {
namespace AppLogic {
class EditorSession;
} // namespace AppLogic
namespace Brushes {
class BrushRegistry;
} // namespace Brushes
namespace Services {
class ClipboardService;
class TechnicalItemRegistry;
} // namespace Services
namespace Core {
class INotificationSink;
} // namespace Core
namespace Presentation {

/**
 * Main window UI orchestrator - Editor mode only.
 *
 * StartupDialog handles Startup state directly.
 * MainWindow is focused solely on the map editing interface.
 */
class MainWindow {
public:
  MainWindow(Services::ViewSettings &view_settings, UI::MapPanel &map_panel,
             UI::IngameBoxWindow &ingame_box_window, MenuBar &menu_bar,
             AppLogic::MapTabManager *tab_manager = nullptr);

  ~MainWindow() = default;

  MainWindow(const MainWindow &) = delete;
  MainWindow &operator=(const MainWindow &) = delete;

  /**
   * Render the editor UI. Called only when in Editor state.
   */
  void renderEditor(Domain::ChunkedMap *current_map,
                    Rendering::RenderingManager *rendering_manager,
                    const Rendering::AnimationTicks *anim_ticks = nullptr);

  void setClipboardService(Services::ClipboardService *clipboard) {
    clipboard_ = clipboard;
  }

  void setNotificationSink(Core::INotificationSink *sink) {
    context_menu_.setNotificationSink(sink);
  }

  void openPropertiesDialog(Domain::Item *item, const Domain::Position &pos);
  void openSpawnPropertiesDialog(Domain::Spawn *spawn,
                                 const Domain::Position &pos);
  void openCreaturePropertiesDialog(Domain::Creature *creature,
                                    const std::string &name,
                                    const Domain::Position &creature_pos);

  /**
   * Close all open non-modal properties dialogs and clear their callbacks
   * (called on tab switch, tab close, session unbind, and map reload).
   */
  void closeAllPropertiesDialogs();

  void setCloseTabCallback(std::function<void(int)> callback) {
    on_close_requested_ = std::move(callback);
  }

  void setBrowseTileCallback(std::function<void(uint16_t)> callback) {
    context_menu_.setBrowseTileCallback(std::move(callback));
  }

  void setGetBrushCandidatesCallback(
      UI::MapContextMenu::GetBrushCandidatesCallback callback) {
    context_menu_.setGetBrushCandidatesCallback(std::move(callback));
  }

  void setSelectBrushCandidateCallback(
      UI::MapContextMenu::SelectBrushCandidateCallback callback) {
    context_menu_.setSelectBrushCandidateCallback(std::move(callback));
  }

  void setIconTextureCache(const UI::IconTextureCache *cache) {
    context_menu_.setIconTextureCache(cache);
  }

  void setTechnicalItemRegistry(
      const Services::TechnicalItemRegistry *tech_items) {
    context_menu_.setTechnicalItemRegistry(tech_items);
  }

  void setBrushRegistry(const Brushes::BrushRegistry *brush_registry) {
    context_menu_.setBrushRegistry(brush_registry);
  }

  void setRotateItemCallback(UI::MapContextMenu::RotateItemCallback callback) {
    context_menu_.setRotateItemCallback(std::move(callback));
  }

  void setRotateCreatureCallback(
      UI::MapContextMenu::RotateCreatureCallback callback) {
    context_menu_.setRotateCreatureCallback(std::move(callback));
  }

  void setCanRotateItemCallback(
      UI::MapContextMenu::CanRotateItemCallback callback) {
    context_menu_.setCanRotateItemCallback(std::move(callback));
  }

  void setSwitchDoorCallback(UI::MapContextMenu::SwitchDoorCallback callback) {
    context_menu_.setSwitchDoorCallback(std::move(callback));
  }

  void setCanSwitchDoorCallback(
      UI::MapContextMenu::CanSwitchDoorCallback callback) {
    context_menu_.setCanSwitchDoorCallback(std::move(callback));
  }

  void setDoorStateCallback(UI::MapContextMenu::DoorStateCallback callback) {
    context_menu_.setDoorStateCallback(std::move(callback));
  }

  void setSpawnPropertiesCallback(
      UI::MapContextMenu::SpawnPropertiesCallback callback) {
    context_menu_.setSpawnPropertiesCallback(std::move(callback));
  }

  void setCreaturePropertiesCallback(
      UI::MapContextMenu::CreaturePropertiesCallback callback) {
    context_menu_.setCreaturePropertiesCallback(std::move(callback));
  }

  void setFillSelectionLabelCallback(
      UI::MapContextMenu::FillSelectionLabelCallback callback) {
    context_menu_.setFillSelectionLabelCallback(std::move(callback));
  }

  void setFillSelectionCallback(
      UI::MapContextMenu::FillSelectionCallback callback) {
    context_menu_.setFillSelectionCallback(std::move(callback));
  }

  void setChangeSpawnSizeCallback(
      UI::MapContextMenu::BulkSpawnActionCallback callback) {
    context_menu_.setChangeSpawnSizeCallback(std::move(callback));
  }

  void setChangeSpawnTimerCallback(
      UI::MapContextMenu::BulkSpawnActionCallback callback) {
    context_menu_.setChangeSpawnTimerCallback(std::move(callback));
  }

  void setReplaceSelectedTilesCallback(
      UI::MapContextMenu::ReplaceSelectedTilesCallback callback) {
    context_menu_.setReplaceSelectedTilesCallback(std::move(callback));
  }

  void setSearchItemOnMapCallback(
      UI::MapContextMenu::SearchItemOnMapCallback callback) {
    context_menu_.setSearchItemOnMapCallback(std::move(callback));
  }

  void setSearchCreatureOnMapCallback(
      UI::MapContextMenu::SearchCreatureOnMapCallback callback) {
    context_menu_.setSearchCreatureOnMapCallback(std::move(callback));
  }

private:
  [[nodiscard]] AppLogic::EditorSession *
  resolveActiveSessionById(uint64_t session_id) const;
  void renderLightingToolbar();
  bool renderMapTab(int tab_index, AppLogic::EditorSession &session,
                    Rendering::RenderingManager *rendering_manager,
                    Rendering::MapRenderer *map_renderer,
                    const Rendering::AnimationTicks *anim_ticks);
  void renderIngamePreview(Domain::ChunkedMap *current_map,
                           Rendering::MapRenderer *map_renderer,
                           const Rendering::AnimationTicks *anim_ticks);

  std::function<void(int)> on_close_requested_;

  Services::ViewSettings &view_settings_;
  UI::MapPanel &map_panel_;
  UI::IngameBoxWindow &ingame_box_window_;
  MenuBar &menu_bar_;
  AppLogic::MapTabManager *tab_manager_ = nullptr;
  Services::ClipboardService *clipboard_ = nullptr;

  UI::MapContextMenu context_menu_;

  UI::ItemPropertiesDialog properties_dialog_;
  UI::SpawnPropertiesDialog spawn_properties_dialog_;
  UI::CreaturePropertiesDialog creature_properties_dialog_;
};

} // namespace Presentation
} // namespace MapEditor
