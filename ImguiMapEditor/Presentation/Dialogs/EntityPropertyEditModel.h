#pragma once

#include "Core/Config.h"
#include "Domain/Position.h"
#include "Presentation/Dialogs/ContainerSessionActions.h"
#include "Services/Properties/ContainerEditSession.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/Properties/PropertyValidator.h"
#include "UI/Dialogs/Properties/EntityPropertiesWindow.h"
#include <cstdint>
#include <string>
#include <string_view>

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
} // namespace Services

namespace Presentation {

/**
 * Cohesive Presentation edit-model collaborator for EntityPropertiesController.
 * Owns the active entity's buffered form state (Item, ContainerEditSession,
 * Creature, Spawn), capability cache, and validation result, and centralizes
 * load / diff / validate / commit dispatch across the 4 entity kinds.
 */
class EntityPropertyEditModel {
public:
  struct Context {
    const Domain::ChunkedMap *map = nullptr;
    const Services::ClientDataService *client_data = nullptr;
    const Brushes::BrushRegistry *brushes = nullptr;
    Services::Properties::ItemValidationOptions validation_options{};
    int32_t max_spawn_radius = Config::Spawn::MAX_RADIUS;
    bool show_notifications = true;
  };

  struct ValidateOutcome {
    bool target_missing = false;
    bool has_errors = false;
  };

  struct CommitOutcome {
    Services::Properties::PropertyApplyResult apply_result{};
    const char *success_message = "Properties updated.";
  };

  [[nodiscard]] bool
  loadTarget(const Services::Properties::PropertyTarget &target,
             const Domain::ChunkedMap &map,
             const Services::ClientDataService *client_data,
             const Brushes::BrushRegistry *brushes);

  void reset() noexcept;

  void syncActiveContainerItemState(
      const Domain::ChunkedMap &map,
      const Services::ClientDataService *client_data,
      const Brushes::BrushRegistry *brushes);

  void refreshAfterContainerPick(const Domain::ChunkedMap *map,
                                 const Services::ClientDataService *client_data,
                                 const Brushes::BrushRegistry *brushes);

  void reloadContainerFromMap(const Domain::ChunkedMap &map,
                              const Services::ClientDataService *client_data,
                              const Brushes::BrushRegistry *brushes);

  void syncLiveNonContainer(const Domain::ChunkedMap &map,
                            const Services::ClientDataService *client_data,
                            const Brushes::BrushRegistry *brushes);

  void populateRenderContext(const Domain::ChunkedMap &map,
                             UI::EntityPropertiesWindow::RenderContext &out);

  [[nodiscard]] bool hasUnsavedChanges(const Context &ctx) const;

  [[nodiscard]] ValidateOutcome validateForCommit(const Context &ctx);

  [[nodiscard]] CommitOutcome
  commitToMap(Core::IMapDocumentView &document,
              Core::ISessionHistoryView &history,
              const Services::ClientDataService *client_data,
              int32_t max_spawn_radius);

  [[nodiscard]] std::string_view displayEntityLabel() const noexcept;
  [[nodiscard]] static std::string_view
  labelForKind(Services::Properties::PropertyTargetKind kind) noexcept;

  // Accessors
  [[nodiscard]] const Services::Properties::PropertyTarget &
  getTarget() const noexcept {
    return target_;
  }
  [[nodiscard]] const Services::Properties::ItemPropertyCapabilities &
  getActiveItemCapabilities() const noexcept {
    return active_item_caps_;
  }
  [[nodiscard]] const Services::Properties::ItemPropertyEdit &
  getItemEdit() const noexcept {
    return item_edit_;
  }
  [[nodiscard]] Services::Properties::ItemPropertyEdit &
  mutableItemEdit() noexcept {
    return item_edit_;
  }
  [[nodiscard]] Services::Properties::ItemPropertyEdit &
  getItemEditMutable() noexcept {
    has_user_edits_ = true;
    return item_edit_;
  }
  [[nodiscard]] const Services::Properties::CreaturePropertyEdit &
  getCreatureEdit() const noexcept {
    return creature_edit_;
  }
  [[nodiscard]] Services::Properties::CreaturePropertyEdit &
  mutableCreatureEdit() noexcept {
    return creature_edit_;
  }
  [[nodiscard]] Services::Properties::CreaturePropertyEdit &
  getCreatureEditMutable() noexcept {
    has_user_edits_ = true;
    return creature_edit_;
  }
  [[nodiscard]] const Services::Properties::SpawnPropertyEdit &
  getSpawnEdit() const noexcept {
    return spawn_edit_;
  }
  [[nodiscard]] Services::Properties::SpawnPropertyEdit &
  mutableSpawnEdit() noexcept {
    return spawn_edit_;
  }
  [[nodiscard]] Services::Properties::SpawnPropertyEdit &
  getSpawnEditMutable() noexcept {
    has_user_edits_ = true;
    return spawn_edit_;
  }
  [[nodiscard]] const Services::Properties::ContainerEditSession &
  getContainerSession() const noexcept {
    return container_session_;
  }
  [[nodiscard]] Services::Properties::ContainerEditSession &
  mutableContainerSession() noexcept {
    return container_session_;
  }
  [[nodiscard]] const Services::Properties::ValidationResult &
  getValidation() const noexcept {
    return validation_;
  }
  [[nodiscard]] Services::Properties::ValidationResult &
  mutableValidation() noexcept {
    return validation_;
  }
  [[nodiscard]] const std::string &getWindowTitle() const noexcept {
    return window_title_;
  }
  [[nodiscard]] const std::string &getActiveItemSubtitle() const noexcept {
    return active_item_subtitle_;
  }
  void markUserEdited() noexcept { has_user_edits_ = true; }
  void clearValidation() noexcept { validation_.issues.clear(); }

private:
  Services::Properties::PropertyTarget target_{};
  Services::Properties::ItemPropertyCapabilities root_caps_{};
  Services::Properties::ItemPropertyCapabilities active_item_caps_{};
  Services::Properties::ItemPropertyEdit item_edit_{};
  Services::Properties::CreaturePropertyEdit creature_edit_{};
  Services::Properties::SpawnPropertyEdit spawn_edit_{};
  std::string window_title_;
  std::string active_item_subtitle_;
  Services::Properties::ContainerEditSession container_session_{};
  Services::Properties::ValidationResult validation_{};
  bool has_user_edits_ = false;
};

} // namespace Presentation
} // namespace MapEditor
