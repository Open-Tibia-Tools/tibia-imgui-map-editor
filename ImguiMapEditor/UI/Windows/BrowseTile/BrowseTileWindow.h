#pragma once

#include "Core/Config.h"
#include "Core/INotificationSink.h"
#include "Core/TeleportPreviewTypes.h"
#include "Domain/Position.h"
#include "Services/Properties/PropertyTypes.h"
#include "UI/Map/MapContextAction.h"
#include "UI/Widgets/Properties/TileStackView.h"
#include "UI/Windows/BrowseTile/BrowseTileFrameChrome.h"
#include "UI/Windows/BrowseTile/TileEntityInspector.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>
#include <utility>

namespace MapEditor {

namespace Brushes {
class BrushController;
class BrushRegistry;
} // namespace Brushes

namespace Core {
class IMapDocumentView;
class ISessionHistoryView;
class ISessionUiState;
} // namespace Core

namespace Domain {
class ChunkedMap;
struct SelectionSettings;
class Tile;
} // namespace Domain

namespace Services {
struct AppSettings;
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
struct ViewSettings;
namespace Properties {
class PropertyUniquenessIndex;
} // namespace Properties
namespace Selection {
class SelectionService;
} // namespace Selection
} // namespace Services

namespace UI {

/**
 * Dockable Tile Properties inspector panel ("Window -> Tile Properties", Ctrl+B).
 *
 * Hybrid A1+A3 ("Symetryczna Rama") adaptive layout:
 * - Narrow (< 540px): vertical resizable split; Wide (>= 540px or wide-short):
 *   horizontal 44/56 resizable split with 520/540px hysteresis.
 * - Coordinates BrowseTileFrameChrome (symmetric 30px headers with zone flags
 *   and Properties CTA, symmetric 32px footers), shared TileStackView, and
 *   TileEntityInspector (inline Spawn roster & scaling 15:11 Teleport preview).
 */
class BrowseTileWindow {
public:
  struct Callbacks {
    std::function<void(const Services::Properties::PropertyTarget &)>
        on_open_properties;
    std::function<void(const Domain::Position &)> on_jump_to_pos;
    std::function<void(const Services::Properties::PropertyTarget &)>
        on_pick_teleport_on_map;
    std::function<bool(const Domain::Position &, uint64_t)> on_rotate_item;
    std::function<bool(const Domain::Position &, uint64_t)> on_switch_door;
    std::function<void(uint16_t)> on_select_raw;
    std::function<bool(const MapContextAction &)> on_context_action;
    std::function<void(Core::NotificationLevel, std::string_view)> on_notify;
  };

  BrowseTileWindow();
  ~BrowseTileWindow();

  void setMap(Domain::ChunkedMap *map, Services::ClientDataService *client_data,
              Services::SpriteManager *sprite_manager);
  void setSelection(const Services::Selection::SelectionService *selection);
  void setSession(Core::IMapDocumentView *document,
                  Core::ISessionHistoryView *history) noexcept {
    document_ = document;
    history_ = history;
  }
  void setSelectionSettings(
      const Domain::SelectionSettings *selection_settings) noexcept {
    selection_settings_ = selection_settings;
  }
  void setTechnicalItemRegistry(
      const Services::TechnicalItemRegistry *tech_items) noexcept {
    technical_items_ = tech_items;
  }
  void setBrushRegistry(const Brushes::BrushRegistry *brushes) noexcept {
    brushes_ = brushes;
  }
  void setBrushController(
      const Brushes::BrushController *brush_controller) noexcept {
    brush_controller_ = brush_controller;
  }
  void setAppSettings(const Services::AppSettings *app_settings) noexcept {
    app_settings_ = app_settings;
  }
  void setViewSettings(const Services::ViewSettings *view_settings) noexcept {
    view_settings_ = view_settings;
  }
  void setUniquenessIndex(
      Services::Properties::PropertyUniquenessIndex *uniqueness_index) noexcept {
    uniqueness_index_ = uniqueness_index;
  }
  void setTeleportPreviewProvider(Core::TeleportPreviewProvider provider) {
    teleport_preview_provider_ = std::move(provider);
  }
  void setCallbacks(Callbacks callbacks) { callbacks_ = std::move(callbacks); }

  void render(bool *p_visible = nullptr);

  [[nodiscard]] bool isVisible() const noexcept { return visible_; }
  void setVisible(bool visible) noexcept { visible_ = visible; }
  void toggleVisible() noexcept { visible_ = !visible_; }
  void requestFocus() noexcept { focus_requested_ = true; }

  void saveState(Core::ISessionUiState &ui_state);
  void restoreState(const Core::ISessionUiState &ui_state);

  // Deferred ABA selection: focuses the requested entity on the next sync/render.
  void selectEntityByInstanceId(uint64_t instance_id) noexcept {
    pending_select_instance_id_ = instance_id;
  }

  // Read-only inspection accessors
  [[nodiscard]] const Domain::Position &getCurrentPosition() const noexcept {
    return current_pos_;
  }
  [[nodiscard]] const Services::Properties::PropertyTarget &
  getSelectedTarget() const noexcept {
    return selected_target_;
  }
  [[nodiscard]] const Services::Properties::ItemPropertyEdit &
  getItemEdit() const noexcept {
    return inspector_.getItemEdit();
  }
  [[nodiscard]] const Services::Properties::CreaturePropertyEdit &
  getCreatureEdit() const noexcept {
    return inspector_.getCreatureEdit();
  }
  [[nodiscard]] const Services::Properties::SpawnPropertyEdit &
  getSpawnEdit() const noexcept {
    return inspector_.getSpawnEdit();
  }
  [[nodiscard]] const Services::Properties::ValidationResult &
  getValidation() const noexcept {
    return inspector_.getValidation();
  }
  [[nodiscard]] bool hasPendingSelection() const noexcept {
    return pending_select_instance_id_ != 0u;
  }
  [[nodiscard]] bool isWideLayout() const noexcept { return is_wide_layout_; }
  [[nodiscard]] float getSplitRatioH() const noexcept { return split_ratio_h_; }
  [[nodiscard]] float getSplitRatioV() const noexcept { return split_ratio_v_; }
  [[nodiscard]] const char *resolveInspectorCtaLabel() const noexcept;
  void setTeleportPreviewTab(Properties::TeleportPreviewTab tab) noexcept {
    inspector_.setTeleportPreviewTab(tab);
  }
  [[nodiscard]] Properties::TeleportPreviewTab
  getTeleportPreviewTab() const noexcept {
    return inspector_.getTeleportPreviewTab();
  }
  void setBatchSpawnTime(int32_t seconds) noexcept {
    inspector_.setBatchSpawnTime(seconds);
  }
  [[nodiscard]] int32_t getBatchSpawnTime() const noexcept {
    return inspector_.getBatchSpawnTime();
  }

private:
  void resetInspectorState() noexcept;
  void absorbSelectionRevision() noexcept;
  void refreshFromSelection();
  [[nodiscard]] BrowseTile::TileEntityInspector::Context
  buildInspectorContext() const;
  [[nodiscard]] BrowseTile::ChromeRenderContext
  buildChromeContext() const noexcept;

  void updateLayoutMode(float avail_w, float avail_h) noexcept;
  void renderStackPane(float width, float height, float hdr_h, float ftr_h);
  void renderInspectorPane(float width, float height, float hdr_h, float ftr_h);

  void handleStackAction(const Properties::TileStackAction &action);
  void deleteTarget(const Services::Properties::PropertyTarget &target);
  [[nodiscard]] Services::Properties::PropertyTarget
  computeSurvivingTargetAfterDelete(
      const Services::Properties::PropertyTarget &deleted) const noexcept;
  [[nodiscard]] std::optional<size_t>
  findSelectedItemStackIndex() const noexcept;

  Domain::ChunkedMap *map_ = nullptr;
  Services::ClientDataService *client_data_ = nullptr;
  Services::SpriteManager *sprite_manager_ = nullptr;
  const Services::TechnicalItemRegistry *technical_items_ = nullptr;
  const Brushes::BrushRegistry *brushes_ = nullptr;
  const Brushes::BrushController *brush_controller_ = nullptr;
  const Services::AppSettings *app_settings_ = nullptr;
  const Services::ViewSettings *view_settings_ = nullptr;
  const Domain::SelectionSettings *selection_settings_ = nullptr;
  Services::Properties::PropertyUniquenessIndex *uniqueness_index_ = nullptr;
  const Services::Selection::SelectionService *selection_ = nullptr;
  Core::IMapDocumentView *document_ = nullptr;
  Core::ISessionHistoryView *history_ = nullptr;
  Core::TeleportPreviewProvider teleport_preview_provider_{};
  Callbacks callbacks_{};

  Domain::Position current_pos_{-1, -1, -1};
  const Domain::Tile *current_tile_ = nullptr;
  Services::Properties::PropertyTarget selected_target_{};
  uint64_t pending_select_instance_id_ = 0u;
  uint64_t last_selection_revision_ = 0u;

  BrowseTile::TileEntityInspector inspector_;
  Properties::TileStackView stack_view_;

  bool visible_ = true;
  bool focus_requested_ = false;
  bool is_wide_layout_ = false;
  float split_ratio_h_ = 0.44f;
  float split_ratio_v_ = 0.45f;
  int32_t max_spawn_radius_ = Config::Spawn::MAX_RADIUS;
};

} // namespace UI
} // namespace MapEditor
