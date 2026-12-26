#pragma once

#include "Services/Properties/MapPropertyService.h"
#include "Services/Properties/PropertyTypes.h"

namespace MapEditor {
namespace UI {

/**
 * Pure DTO view rendering Map metadata (read-only) and editable OTBM map
 * description & sidecar file names. Holds zero raw ChunkedMap* pointers.
 */
class MapPropertiesPanel {
public:
  static constexpr float LEFT_RATIO = 0.60f;
  static constexpr float RIGHT_RATIO = 0.40f;

  struct RenderResult {
    bool changed = false;
    bool multiline_text_active = false;
  };

  [[nodiscard]] RenderResult
  render(Services::Properties::MapPropertyEdit &edit,
         const Services::Properties::MapMetadataSummary &metadata) const;
};

} // namespace UI
} // namespace MapEditor
