#pragma once

#include "Domain/ClientVersion.h"
#include "Domain/FluidColorMap.h"
#include "Domain/FormatRules.h"
#include "Domain/MapFormatProfile.h"
#include "Services/Properties/MapPropertyService.h"
#include "Services/Properties/PropertyTypes.h"
#include "UI/Widgets/MapFormatOptionsWidget.h"
#include <cstdint>
#include <optional>

namespace MapEditor {
namespace UI {

struct MapPropertiesRenderOptions {
  const Domain::ClientVersion *client_version = nullptr;
  std::optional<Domain::FluidMapping> detected_fluid_mapping = std::nullopt;
  bool lock_workspace_intent = false;
  bool id_space_changed = false;
  bool fluid_mapping_changed = false;
  bool *remap_fluid_subtypes = nullptr;
  bool has_existing_waypoint_sidecar = false;
  bool browse_available = false;
};

/**
 * Pure DTO view rendering Map metadata, Server Family, Zones, Compression,
 * collapsible Advanced Format Options (reusing MapFormatOptionsWidget),
 * sidecar files dimmed by EffectiveFormatRules, editable description, and
 * lightweight fluid-subtype remap toggle. Holds zero raw ChunkedMap* pointers.
 */
class MapPropertiesPanel {
public:
  static constexpr float LEFT_RATIO = 0.56f;
  static constexpr float RIGHT_RATIO = 0.44f;

  enum class SidecarKind : uint8_t {
    House = 0,
    Spawn,
    Monster,
    Npc,
    Zone,
    Waypoint
  };

  struct SidecarAvailability {
    bool house_enabled = true;
    bool spawn_enabled = true;
    bool monster_enabled = false;
    bool npc_enabled = false;
    bool zone_enabled = false;
    bool waypoint_enabled = true;

    [[nodiscard]] bool
    operator==(const SidecarAvailability &) const noexcept = default;
  };

  using RenderOptions = MapPropertiesRenderOptions;

  struct RenderResult {
    bool changed = false;
    bool format_changed = false;
    bool multiline_text_active = false;
    std::optional<SidecarKind> browse_requested;
  };

  [[nodiscard]] static Domain::MapFormatProfile
  buildProfileFromEdit(const Services::Properties::MapPropertyEdit &edit);

  static void applyProfileToEdit(Services::Properties::MapPropertyEdit &edit,
                                 const Domain::MapFormatProfile &profile,
                                 uint32_t items_major, uint32_t items_minor);

  static void
  applyServerFamilySelection(Services::Properties::MapPropertyEdit &edit,
                             Domain::ServerFamily family,
                             const RenderOptions &options = {});

  [[nodiscard]] static SidecarAvailability computeSidecarAvailability(
      const Services::Properties::MapPropertyEdit &edit,
      const Domain::ClientVersion *client_version = nullptr,
      bool has_existing_waypoint_sidecar = false) noexcept;

  [[nodiscard]] RenderResult
  render(Services::Properties::MapPropertyEdit &edit,
         const Services::Properties::MapMetadataSummary &metadata,
         const RenderOptions &options = {});

private:
  MapFormatOptionsWidget format_options_widget_{};
};

} // namespace UI
} // namespace MapEditor
