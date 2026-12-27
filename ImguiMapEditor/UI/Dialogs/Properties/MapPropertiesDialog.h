#pragma once

#include "Services/Properties/MapPropertyService.h"
#include "Services/Properties/PropertyTypes.h"
#include "UI/Panels/MapPropertiesPanel.h"

namespace MapEditor {
namespace UI {

/**
 * Pure non-modal floating window for editing OTBM map metadata/properties.
 * Holds only DTO copies (MapPropertyEdit + MapMetadataSummary) and emits
 * Result::Confirmed / Result::Cancelled for MapPropertiesController.
 */
class MapPropertiesDialog {
public:
  enum class Result {
    None,
    Confirmed,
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
    metadata_ = {};
  }

  [[nodiscard]] Result render();

  [[nodiscard]] bool isOpen() const noexcept { return is_open_; }
  [[nodiscard]] bool isSupported() const noexcept { return is_supported_; }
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

private:
  bool is_open_ = false;
  bool just_opened_ = false;
  bool is_supported_ = true;
  Services::Properties::MapPropertyEdit edit_{};
  Services::Properties::MapMetadataSummary metadata_{};
  MapPropertiesPanel panel_{};
};

} // namespace UI
} // namespace MapEditor
