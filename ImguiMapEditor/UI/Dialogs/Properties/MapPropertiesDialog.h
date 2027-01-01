#pragma once

#include "Domain/ClientVersion.h"
#include "Domain/FluidColorMap.h"
#include "Domain/FormatRules.h"
#include "Services/Properties/MapPropertyService.h"
#include "Services/Properties/PropertyTypes.h"
#include "UI/Panels/MapPropertiesPanel.h"
#include "UI/Utils/UIUtils.h"
#include <optional>
#include <string>
#include <utility>

namespace MapEditor {
namespace UI {

/**
 * Pure non-modal floating window for editing OTBM map metadata/properties and
 * format settings. Holds only DTO copies, computes ID-space and workspace
 * conversion requirements strictly in O(1), and emits Result actions for
 * MapPropertiesController.
 */
class MapPropertiesDialog {
public:
  enum class Result {
    None,
    Applied,
    Confirmed,
    SaveConvertedCopy,
    Cancelled
  };

  void open(const Services::Properties::MapPropertyEdit &edit,
            const Services::Properties::MapMetadataSummary &metadata,
            bool is_supported);

  void close() noexcept { reset(); }

  void reset() noexcept {
    is_open_ = false;
    just_opened_ = false;
    is_supported_ = true;
    edit_ = {};
    baseline_edit_ = {};
    metadata_ = {};
    remap_fluid_subtypes_ = false;
    client_version_ = nullptr;
    detected_fluid_mapping_ = std::nullopt;
    lock_workspace_intent_ = false;
    pending_browse_request_ = std::nullopt;
    escape_guard_.reset();
  }

  void syncCommittedState(
      const Services::Properties::MapPropertyEdit &edit,
      const Services::Properties::MapMetadataSummary &metadata) {
    edit_ = edit;
    baseline_edit_ = edit;
    metadata_ = metadata;
    remap_fluid_subtypes_ = false;
  }

  void setFormatContext(
      const Domain::ClientVersion *client_version,
      std::optional<Domain::FluidMapping> detected_fluid_mapping,
      bool lock_workspace_intent) noexcept {
    client_version_ = client_version;
    detected_fluid_mapping_ = detected_fluid_mapping;
    lock_workspace_intent_ = lock_workspace_intent;
  }

  void setBrowseAvailable(bool available) noexcept {
    browse_available_ = available;
  }

  [[nodiscard]] std::optional<MapPropertiesPanel::SidecarKind>
  consumeBrowseRequest() noexcept {
    return std::exchange(pending_browse_request_, std::nullopt);
  }

  void setSidecarFile(MapPropertiesPanel::SidecarKind kind,
                      std::string relative_path);

  [[nodiscard]] Result render(bool modal_popup_open = false);

  [[nodiscard]] bool isOpen() const noexcept { return is_open_; }
  [[nodiscard]] bool isSupported() const noexcept { return is_supported_; }
  [[nodiscard]] const char *windowTitle() const noexcept {
    return (is_supported_ && hasPendingChanges())
               ? "Map Properties*###MapPropertiesDialog"
               : "Map Properties###MapPropertiesDialog";
  }
  [[nodiscard]] bool isIdSpaceChanged() const noexcept {
    return Domain::familyUsesClientIds(baseline_edit_.server_family) !=
           Domain::familyUsesClientIds(edit_.server_family);
  }
  [[nodiscard]] bool hasWorkspaceIntentConflict() const noexcept {
    return lock_workspace_intent_ &&
           (edit_.spawn_mode != baseline_edit_.spawn_mode ||
            edit_.zone_system_id != baseline_edit_.zone_system_id);
  }
  [[nodiscard]] bool requiresConvertedCopy() const noexcept {
    return isIdSpaceChanged() || hasWorkspaceIntentConflict();
  }
  [[nodiscard]] bool isFluidMappingChanged() const noexcept {
    return edit_.fluid_mapping != baseline_edit_.fluid_mapping;
  }
  [[nodiscard]] bool hasPendingChanges() const noexcept {
    return edit_ != baseline_edit_;
  }
  [[nodiscard]] bool shouldRemapFluidSubtypes() const noexcept {
    return remap_fluid_subtypes_ && isFluidMappingChanged();
  }

  [[nodiscard]] const Services::Properties::MapPropertyEdit &
  getEdit() const noexcept {
    return edit_;
  }
  [[nodiscard]] const Services::Properties::MapMetadataSummary &
  getMetadata() const noexcept {
    return metadata_;
  }

private:
  bool is_open_ = false;
  bool just_opened_ = false;
  bool is_supported_ = true;
  Services::Properties::MapPropertyEdit edit_{};
  Services::Properties::MapPropertyEdit baseline_edit_{};
  Services::Properties::MapMetadataSummary metadata_{};
  bool remap_fluid_subtypes_ = false;
  const Domain::ClientVersion *client_version_ = nullptr;
  std::optional<Domain::FluidMapping> detected_fluid_mapping_ = std::nullopt;
  bool lock_workspace_intent_ = false;
  bool browse_available_ = false;
  std::optional<MapPropertiesPanel::SidecarKind> pending_browse_request_ =
      std::nullopt;
  MapPropertiesPanel panel_{};
  Utils::DialogEscapeGuard escape_guard_{};
};

} // namespace UI
} // namespace MapEditor
