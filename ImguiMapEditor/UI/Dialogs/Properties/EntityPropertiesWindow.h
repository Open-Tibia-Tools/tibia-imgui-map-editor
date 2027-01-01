#pragma once

#include "Core/Config.h"
#include "Core/TeleportPreviewTypes.h"
#include "Domain/Position.h"
#include "Services/Properties/ContainerEditSession.h"
#include "Services/Properties/PropertyTypes.h"
#include "UI/Map/MapContextAction.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/Outfit/OutfitPickerWidget.h"
#include "UI/Widgets/Properties/ContainerGridWidget.h"
#include "UI/Widgets/Properties/TeleportPreviewWidget.h"
#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <variant>

namespace MapEditor {

namespace Brushes {
class BrushController;
class BrushRegistry;
} // namespace Brushes

namespace Domain {
class ChunkedMap;
struct Creature;
class Item;
struct Spawn;
} // namespace Domain

namespace Services {
struct AppSettings;
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace Services

namespace UI {

/**
 * Pure non-modal floating window for editing Item, Container (FE-5 Tibia
 * Backpack-Stack 2-column layout), Creature, and Spawn properties.
 *
 * Uses ImGui::Begin(...) (never BeginPopupModal) so the user can freely pan
 * the map, pick teleport destinations (FE-3), or use FindItemDialog.
 */
class EntityPropertiesWindow {
public:
  struct RenderContext {
    Services::Properties::PropertyTargetKind kind =
        Services::Properties::PropertyTargetKind::None;
    const Domain::ChunkedMap *map = nullptr;
    const Services::ClientDataService *client_data = nullptr;
    Services::SpriteManager *sprite_manager = nullptr;
    const Brushes::BrushRegistry *brushes = nullptr;
    const Brushes::BrushController *brush_controller = nullptr;
    const Services::TechnicalItemRegistry *technical_items = nullptr;
    const Services::AppSettings *app_settings = nullptr;
    const Core::TeleportPreviewProvider *teleport_preview_provider = nullptr;

    // Non-owning entity & edit buffers (valid for current frame only)
    const Domain::Item *item = nullptr;
    Services::Properties::ItemPropertyEdit *item_edit = nullptr;
    const Services::Properties::ItemPropertyCapabilities *item_caps = nullptr;

    const Domain::Creature *creature = nullptr;
    Services::Properties::CreaturePropertyEdit *creature_edit = nullptr;
    std::optional<Domain::Position> tile_pos;

    const Domain::Spawn *spawn = nullptr;
    Services::Properties::SpawnPropertyEdit *spawn_edit = nullptr;
    int32_t max_spawn_radius = Config::Spawn::MAX_RADIUS;

    // Optional FE-5 ContainerEditSession (2-column Tibia backpack stack)
    const Services::Properties::ContainerEditSession *container_session =
        nullptr;
    std::string_view window_title_override;
    std::string_view item_header_subtitle;

    const Services::Properties::ValidationResult *validation = nullptr;
    bool teleport_picking_active = false;
    bool suppress_escape_close = false;
    bool use_large_container_icons = true;
    bool modal_popup_open = false;
    bool has_unsaved_changes = false;
  };

  struct WindowAction {
    bool edited = false;
    bool commit_requested = false;
    bool cancel_requested = false;
    bool go_to_teleport = false;
    bool pick_teleport_on_map = false;
    bool cancel_teleport_pick = false;
    std::optional<Domain::Position> jump_to_pos;
    std::optional<Services::Properties::PropertyTarget> open_entity_properties;
    MapContextAction context_action{};
    Properties::ContainerGridAction container_action{};

    [[nodiscard]] bool hasAction() const noexcept {
      return edited || commit_requested || cancel_requested ||
             go_to_teleport || pick_teleport_on_map || cancel_teleport_pick ||
             jump_to_pos.has_value() || open_entity_properties.has_value() ||
             !std::holds_alternative<std::monostate>(context_action) ||
             container_action.hasAction();
    }
  };

  void open() noexcept {
    is_open_ = true;
    just_opened_ = true;
    focus_requested_ = true;
    initial_field_focus_pending_ = true;
    has_unsaved_changes_ = false;
    batch_spawn_time_ = Config::Spawn::DEFAULT_SPAWN_TIME;
    escape_guard_.reset();
    outfit_picker_.reset();
    teleport_preview_state_.reset();
  }

  void close() noexcept {
    is_open_ = false;
    just_opened_ = false;
    focus_requested_ = false;
    initial_field_focus_pending_ = false;
    has_unsaved_changes_ = false;
    escape_guard_.reset();
  }

  void requestFocus() noexcept { focus_requested_ = true; }
  void requestInitialFieldFocus() noexcept {
    initial_field_focus_pending_ = true;
  }

  [[nodiscard]] bool isOpen() const noexcept { return is_open_; }
  [[nodiscard]] bool hasUnsavedChanges() const noexcept {
    return has_unsaved_changes_;
  }
  [[nodiscard]] std::string_view currentWindowTitle() const noexcept {
    return title_buf_.data();
  }
  void setBatchSpawnTime(int32_t seconds) noexcept {
    batch_spawn_time_ = seconds;
  }
  [[nodiscard]] int32_t getBatchSpawnTime() const noexcept {
    return batch_spawn_time_;
  }

  [[nodiscard]] WindowAction render(const RenderContext &ctx);

private:
  void renderSingleColumnBody(const RenderContext &ctx, float body_h,
                              WindowAction &action,
                              bool &multiline_text_active);
  void renderSpawnSplitBody(const RenderContext &ctx, float body_h,
                            WindowAction &action);
  void renderContainerStackBody(const RenderContext &ctx, float body_h,
                                WindowAction &action,
                                bool &multiline_text_active);
  void renderContainerStackColumn(const RenderContext &ctx,
                                  WindowAction &action);
  void renderFooter(WindowAction &action, bool has_unsaved_changes);

  bool is_open_ = false;
  bool just_opened_ = false;
  bool focus_requested_ = false;
  bool initial_field_focus_pending_ = false;
  bool has_unsaved_changes_ = false;
  int32_t batch_spawn_time_ = Config::Spawn::DEFAULT_SPAWN_TIME;
  Utils::DialogEscapeGuard escape_guard_{};
  std::array<char, 128> title_buf_{};
  OutfitPickerWidget outfit_picker_{};
  Properties::TeleportPreviewState teleport_preview_state_{};
};

} // namespace UI
} // namespace MapEditor
