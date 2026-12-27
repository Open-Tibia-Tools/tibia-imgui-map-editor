#pragma once

#include "Domain/ClientVersion.h"
#include "Domain/FluidColorMap.h"
#include "Services/Map/MapParityTypes.h"
#include "Services/Properties/MapPropertyService.h"
#include "Services/Properties/PropertyTypes.h"
#include "UI/Panels/MapPropertiesPanel.h"
#include <optional>

namespace MapEditor {
namespace UI {

/**
 * Pure non-modal floating window for editing OTBM map metadata/properties and
 * 3-axis MapFormatProfile settings. Holds only DTO copies and emits Result
 * actions for MapPropertiesController.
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
    format_analysis_ = {};
    has_format_analysis_ = false;
    remap_fluid_subtypes_ = false;
    client_version_ = nullptr;
    detected_fluid_mapping_ = std::nullopt;
    lock_workspace_intent_ = false;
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

  void setFormatChangeAnalysis(Services::FormatChangeAnalysis analysis) {
    format_analysis_ = std::move(analysis);
    has_format_analysis_ = true;
    if (!format_analysis_.fluid_mapping_changed ||
        format_analysis_.fluid_item_count == 0u) {
      remap_fluid_subtypes_ = false;
    }
  }

  void clearFormatChangeAnalysis() noexcept {
    format_analysis_ = {};
    has_format_analysis_ = false;
    remap_fluid_subtypes_ = false;
  }

  [[nodiscard]] Result render();

  [[nodiscard]] bool isOpen() const noexcept { return is_open_; }
  [[nodiscard]] bool isSupported() const noexcept { return is_supported_; }
  [[nodiscard]] bool requiresConvertedCopy() const noexcept {
    return has_format_analysis_ && format_analysis_.hasBlockers();
  }
  [[nodiscard]] bool hasPendingChanges() const noexcept {
    return edit_ != baseline_edit_ ||
           (remap_fluid_subtypes_ && has_format_analysis_ &&
            format_analysis_.fluid_mapping_changed &&
            format_analysis_.fluid_item_count > 0u);
  }
  [[nodiscard]] bool shouldRemapFluidSubtypes() const noexcept {
    return remap_fluid_subtypes_ && has_format_analysis_ &&
           format_analysis_.fluid_mapping_changed &&
           format_analysis_.fluid_item_count > 0u;
  }
  void setRemapFluidSubtypes(bool enabled) noexcept {
    remap_fluid_subtypes_ = enabled;
  }

  [[nodiscard]] const Services::Properties::MapPropertyEdit &
  getEdit() const noexcept {
    return edit_;
  }
  [[nodiscard]] Services::Properties::MapPropertyEdit &
  getEditMutable() noexcept {
    return edit_;
  }
  [[nodiscard]] const Services::Properties::MapMetadataSummary &
  getMetadata() const noexcept {
    return metadata_;
  }
  [[nodiscard]] const Services::FormatChangeAnalysis &
  getFormatChangeAnalysis() const noexcept {
    return format_analysis_;
  }
  [[nodiscard]] bool hasFormatChangeAnalysis() const noexcept {
    return has_format_analysis_;
  }

private:
  bool is_open_ = false;
  bool just_opened_ = false;
  bool is_supported_ = true;
  Services::Properties::MapPropertyEdit edit_{};
  Services::Properties::MapPropertyEdit baseline_edit_{};
  Services::Properties::MapMetadataSummary metadata_{};
  Services::FormatChangeAnalysis format_analysis_{};
  bool has_format_analysis_ = false;
  bool remap_fluid_subtypes_ = false;
  const Domain::ClientVersion *client_version_ = nullptr;
  std::optional<Domain::FluidMapping> detected_fluid_mapping_ = std::nullopt;
  bool lock_workspace_intent_ = false;
  MapPropertiesPanel panel_{};
};

} // namespace UI
} // namespace MapEditor
