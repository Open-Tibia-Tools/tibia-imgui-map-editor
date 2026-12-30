#pragma once

#include "Domain/Position.h"
#include "Services/Properties/ContainerEditSession.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/Properties/PropertyValidator.h"
#include "UI/Widgets/Properties/ContainerGridWidget.h"
#include <cstddef>
#include <optional>
#include <string>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
} // namespace Brushes

namespace Core::UserFeedback {
class IFeedbackSink;
} // namespace Core::UserFeedback

namespace Domain {
class ChunkedMap;
class ItemDefinitionStore;
class Tile;
} // namespace Domain

namespace Services {
class ClientDataService;
} // namespace Services

namespace Presentation::ContainerSessionActions {

struct PendingItemPickRequest {
  Services::Properties::ContainerPath container_path;
  size_t insert_index = 0;
};

struct ContainerActionContext {
  const Domain::ChunkedMap *map = nullptr;
  const Services::ClientDataService *client_data = nullptr;
  const Brushes::BrushRegistry *brushes = nullptr;
  Services::Properties::ItemValidationOptions validation_options{};
  bool show_notifications = true;
  Core::UserFeedback::IFeedbackSink *feedback = nullptr;
};

struct ContainerActionOutcome {
  bool mutated_working_tree = false;
  bool selection_changed = false;
  bool blocked_by_validation = false;
  std::optional<PendingItemPickRequest> open_item_picker;
};

struct ContainerTreeValidationResult {
  Services::Properties::ValidationResult validation{};
  std::optional<Services::Properties::ContainerPath> first_error_path;
};

[[nodiscard]] const Domain::ItemDefinitionStore *
resolveItemStore(const Services::ClientDataService *client_data) noexcept;

/**
 * Opens `session` for an item PropertyTarget (root container or nested child,
 * auto-expanding ancestor panels and focusing the target item). Populates
 * `out_root_target` and `out_root_caps` on success.
 */
[[nodiscard]] bool openSessionForTarget(
    Services::Properties::ContainerEditSession &session,
    const Domain::ChunkedMap &map, const Domain::Tile &tile,
    const Services::Properties::PropertyTarget &target,
    const Services::ClientDataService *client_data,
    const Brushes::BrushRegistry *brushes,
    Services::Properties::PropertyTarget &out_root_target,
    Services::Properties::ItemPropertyCapabilities &out_root_caps);

/**
 * Reloads `session` from `map`, preserving the previously selected path when it
 * still exists.
 */
[[nodiscard]] bool reloadSessionPreservingSelection(
    Services::Properties::ContainerEditSession &session,
    const Domain::ChunkedMap &map,
    const Services::Properties::PropertyTarget &root_target,
    const Services::ClientDataService *client_data);

/**
 * Returns true if the active item edit buffer differs from the current working
 * copy or contains hard validation errors.
 */
[[nodiscard]] bool hasActiveItemBufferChanges(
    const Services::Properties::ContainerEditSession &session,
    const Services::Properties::ItemPropertyCapabilities &active_caps,
    const Services::Properties::ItemPropertyEdit &active_edit,
    const ContainerActionContext &ctx);

/**
 * Formats the Left-Column header subtitle for an item inside a
 * ContainerEditSession (e.g. "Inside: Backpack (Slot 3)" for nested items,
 * or "Pos: X, Y, Z" for the root container).
 */
[[nodiscard]] std::string formatItemSubtitle(
    const Services::Properties::ContainerEditSession &session,
    const Services::Properties::ContainerPath &item_path,
    const Services::ClientDataService *client_data);

/**
 * Validates and flushes the currently active item edit buffer into
 * ContainerEditSession. Returns false (populating `out_validation`) if hard
 * validation errors exist.
 */
[[nodiscard]] bool flushActiveItemEdit(
    Services::Properties::ContainerEditSession &session,
    const Services::Properties::ItemPropertyCapabilities &active_caps,
    const Services::Properties::ItemPropertyEdit &active_edit,
    const ContainerActionContext &ctx,
    Services::Properties::ValidationResult &out_validation);

/**
 * Applies a ContainerGridAction emitted by the FE-5 Tibia Backpack-Stack
 * column onto `session`, flushing the active item edit when appropriate.
 */
[[nodiscard]] ContainerActionOutcome applyGridAction(
    Services::Properties::ContainerEditSession &session,
    const UI::Properties::ContainerGridAction &action,
    const Services::Properties::ItemPropertyCapabilities &active_caps,
    const Services::Properties::ItemPropertyEdit &active_edit,
    const ContainerActionContext &ctx,
    Services::Properties::ValidationResult &out_validation);

/**
 * Recursively validates every item in `session.getWorkingRoot()` (including
 * map-wide BE-1 UID conflicts and intra-container duplicate UIDs).
 */
[[nodiscard]] ContainerTreeValidationResult validateContainerTree(
    const Services::Properties::ContainerEditSession &session,
    const ContainerActionContext &ctx);

} // namespace Presentation::ContainerSessionActions
} // namespace MapEditor
