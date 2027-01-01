#pragma once

#include "Core/Config.h"
#include "Domain/Position.h"
#include "Services/Properties/PropertyTypes.h"
#include "UI/Widgets/Properties/TileStackView.h"
#include "UI/Windows/BrowseTile/BrowseTileFrameChrome.h"
#include "UI/Windows/BrowseTile/TileEntityInspector.h"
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
namespace Selection {
class SelectionService;
} // namespace Selection
} // namespace Services

namespace UI {

/**
 * Pure dockable Tile Properties inspector panel ("Window -> Tile Properties",
 * Ctrl+B). Holds ZERO map/session/service pointers; all per-frame read-only
 * inputs arrive via RenderContext and all map mutations are routed to
 * Presentation::BrowseTileController via FrameAction.
 *
 * Hybrid A1+A3 ("Symetryczna Rama") adaptive layout:
 * - Narrow (< 540px): vertical resizable split; Wide (>= 540px or wide-short):
 *   horizontal 44/56 resizable split with 520/540px hysteresis.
 * - Symmetric 30px headers with zone flags + Delete on left and Properties CTA
 *   on right, zero bottom footers, shared TileStackView, and TileEntityInspector.
 */
class BrowseTileWindow {
public:
  struct FrameAction {
    std::optional<BrowseTile::TileFlagToggleRequest> toggle_flag;
    std::optional<Services::Properties::PropertyTarget> delete_target;
    Properties::TileStackAction stack_action{};
    BrowseTile::TileEntityInspector::InspectorAction inspector_action{};
    std::optional<Services::Properties::PropertyTarget> open_properties;

    [[nodiscard]] bool hasAction() const noexcept {
      return toggle_flag.has_value() || delete_target.has_value() ||
             stack_action.hasAction() || inspector_action.hasAction() ||
             open_properties.has_value();
    }
  };

  struct RenderContext {
    uint64_t session_id = 0;
    const Domain::ChunkedMap *map = nullptr;
    const Services::Selection::SelectionService *selection = nullptr;
    const Services::ClientDataService *client_data = nullptr;
    Services::SpriteManager *sprite_manager = nullptr;
    const Services::TechnicalItemRegistry *technical_items = nullptr;
    const Brushes::BrushRegistry *brushes = nullptr;
    const Brushes::BrushController *brush_controller = nullptr;
    const Services::AppSettings *app_settings = nullptr;
    const Services::ViewSettings *view_settings = nullptr;
    const Domain::SelectionSettings *selection_settings = nullptr;
    uint64_t map_mutation_epoch = 0;
    int32_t max_spawn_radius = Config::Spawn::MAX_RADIUS;
    bool has_session = false;
    bool can_open_properties = false;
    bool can_pick_teleport = false;
    bool can_add_container_item = false;
    bool read_only = false;
    bool registries_busy = false;
    std::function<void(const FrameAction &)> on_action;
  };

  BrowseTileWindow();
  ~BrowseTileWindow();

  FrameAction render(const RenderContext &ctx, bool *p_visible = nullptr);

  void reset() noexcept;
  [[nodiscard]] bool hasUncommittedEdit() const noexcept {
    return inspector_.hasUncommittedEdit(selected_target_);
  }
  bool flushPendingEdit(
      const std::function<void(const FrameAction &)> &on_action);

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

  // Controller synchronization helpers (pure view state only)
  void absorbSelectionRevision(
      const Services::Selection::SelectionService *selection) noexcept;
  void setSelectedTarget(
      const Services::Properties::PropertyTarget &target) noexcept {
    selected_target_ = target;
  }
  void syncInspector(const BrowseTile::TileEntityInspector::Context &ctx,
                     bool force_reload) {
    inspector_.sync(selected_target_, ctx, force_reload);
  }
  void markInspectorCommitted(
      const Services::Properties::PropertyTarget &target,
      const BrowseTile::TileEntityInspector::Context &ctx) {
    inspector_.markSyncedAfterCommit(target, ctx);
  }
  void setValidation(Services::Properties::ValidationResult validation) {
    inspector_.setValidation(std::move(validation));
  }
  void clearValidation() noexcept { inspector_.clearValidation(); }

  // Read-only inspection accessors
  [[nodiscard]] const Domain::Position &getCurrentPosition() const noexcept {
    return current_pos_;
  }
  [[nodiscard]] const Services::Properties::PropertyTarget &
  getSelectedTarget() const noexcept {
    return selected_target_;
  }
  [[nodiscard]] const Services::Properties::ItemPropertyCapabilities &
  getItemCapabilities() const noexcept {
    return inspector_.getItemCapabilities();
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
  [[nodiscard]] float getSplitRatioH() const noexcept { return split_ratio_h_; }
  [[nodiscard]] float getSplitRatioV() const noexcept { return split_ratio_v_; }
  static constexpr std::string_view kInspectorCtaLabel = "Properties";
  void setBatchSpawnTime(int32_t seconds) noexcept {
    inspector_.setBatchSpawnTime(seconds);
  }
  [[nodiscard]] int32_t getBatchSpawnTime() const noexcept {
    return inspector_.getBatchSpawnTime();
  }

private:
  void resetInspectorState() noexcept;
  [[nodiscard]] bool
  willSelectionSwitch(const RenderContext &ctx) const noexcept;
  [[nodiscard]] FrameAction buildFlushAction() const noexcept;
  void flushPendingEditForCurrentTarget(
      const RenderContext &ctx,
      const std::function<void(FrameAction &&)> &emit_action);
  [[nodiscard]] const Domain::Tile *
  refreshFromSelection(const RenderContext &ctx);
  [[nodiscard]] const Domain::Tile *
  refetchLiveTileForInspector(const RenderContext &ctx);
  [[nodiscard]] BrowseTile::TileEntityInspector::Context
  buildInspectorContext(const RenderContext &ctx,
                        const Domain::Tile *tile) const noexcept;
  [[nodiscard]] BrowseTile::ChromeRenderContext
  buildChromeContext(const RenderContext &ctx,
                     const Domain::Tile *tile) const noexcept;
  void updateLayoutMode(float avail_w, float avail_h) noexcept;
  void renderStackPane(const RenderContext &ctx, const Domain::Tile *tile,
                       float width, float height, float hdr_h,
                       const std::function<void(FrameAction &&)> &emit_action);
  void renderInspectorPane(
      const RenderContext &ctx, const Domain::Tile *tile, float width,
      float height, float hdr_h,
      const std::function<void(FrameAction &&)> &emit_action);
  void handleLocalStackSelection(
      const RenderContext &ctx, const Domain::Tile *tile,
      const Properties::TileStackAction &action,
      const std::function<void(FrameAction &&)> &emit_action);

  Domain::Position current_pos_{-1, -1, -1};
  Services::Properties::PropertyTarget selected_target_{};
  uint64_t pending_select_instance_id_ = 0u;
  uint64_t last_selection_revision_ = 0u;
  uint64_t last_session_id_ = 0u;
  uintptr_t last_map_key_ = 0u;

  BrowseTile::TileEntityInspector inspector_;
  Properties::TileStackView stack_view_;

  bool visible_ = true;
  bool focus_requested_ = false;
  bool inspector_had_active_input_ = false;
  bool is_wide_layout_ = false;
  float split_ratio_h_ = 0.44f;
  float split_ratio_v_ = 0.45f;
};

} // namespace UI
} // namespace MapEditor
