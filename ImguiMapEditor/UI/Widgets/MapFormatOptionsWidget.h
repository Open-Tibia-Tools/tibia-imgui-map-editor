#pragma once

#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "Domain/FluidColorMap.h"
#include "Domain/FormatRules.h"
#include "Domain/MapFormatProfile.h"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace MapEditor::UI {

class ZonePanelRegistry;

struct MapFormatDefaults {
  Domain::MapFormatProfile profile;
  uint32_t items_major = 3;
  uint32_t items_minor = 57;
};

struct MapFormatOptionsContext {
  const Domain::ClientVersion *client_version = nullptr;
  const Domain::ClientTemplate *client_template = nullptr;
  std::optional<Domain::FluidMapping> detected_fluid_mapping = std::nullopt;
  const ZonePanelRegistry *zone_registry = nullptr;
  bool disabled = false;
  // Locks only spawn_mode & zone_system_id when multi-tab workspace
  // intent is active (never locks compress_gzip or use_attribute_map).
  bool lock_workspace_intent = false;
  bool show_zones = true;
  bool show_compression = true;
  bool show_attribute_map = true;
  bool show_reset_button = true;
  const char *id_scope = "MapFormatOptions";
};

struct MapFormatSummaryContext {
  uint32_t client_version_number = 0; // e.g., 1098 -> "10.98", 1530 -> "15.30"
  std::string_view client_label;      // Optional override; falls back to client_version_number
  uint32_t items_major = 0;
  uint32_t items_minor = 0;
  bool include_items_version = true;
  bool include_attr_map = true;
  bool include_zones = true;
  bool include_compression = true;
};

/**
 * Reusable 3-axis map format switch panel shared by NewMapPanel and
 * MapPropertiesPanel. Renders only concrete switches from MapFormatProfile
 * plus items_major/items_minor with live FormatRules validation, override
 * indicators, and a uniform square reset-to-defaults action.
 */
class MapFormatOptionsWidget {
public:
  // Resolves canonical default MapFormatProfile + items major/minor for the
  // given ServerFamily, optional ClientVersion/ClientTemplate, and optional
  // items.xml-detected FluidMapping.
  [[nodiscard]] static MapFormatDefaults resolveDefaults(
      Domain::ServerFamily family,
      const Domain::ClientVersion *client_version = nullptr,
      const Domain::ClientTemplate *client_template = nullptr,
      std::optional<Domain::FluidMapping> detected_fluid =
          std::nullopt) noexcept;

  [[nodiscard]] static MapFormatDefaults resolveDefaultsForClient(
      const Domain::ClientVersion &client_version,
      std::optional<Domain::FluidMapping> detected_fluid =
          std::nullopt) noexcept;

  [[nodiscard]] static MapFormatDefaults resolveDefaultsForTemplate(
      const Domain::ClientTemplate &client_template,
      std::optional<Domain::FluidMapping> detected_fluid =
          std::nullopt) noexcept;

  [[nodiscard]] static bool hasCustomOverrides(
      const Domain::MapFormatProfile &profile, uint32_t items_major,
      uint32_t items_minor, const MapFormatOptionsContext &ctx = {}) noexcept;

  // Resets editable format options to defaults for profile.server_family.
  // Respects ctx.lock_workspace_intent (preserves spawn_mode/spawn_codec_id/
  // zone_system_id). Returns true if any field changed.
  static bool resetToDefaults(Domain::MapFormatProfile &profile,
                              uint32_t &items_major, uint32_t &items_minor,
                              const MapFormatOptionsContext &ctx = {});

  // Formats the 1-line ASCII-safe summary bar, e.g.:
  //   "TFS (10.98) | OTBM v3 | Items 3.57 | Unified Spawns | No Zones | Uncompressed"
  //   "Canary (15.30) | OTBM v5 | Items 4.4 | Split Spawns | Canary Zones | AttrMap 128 | Uncompressed"
  [[nodiscard]] static std::string
  formatSummaryLine(const Domain::MapFormatProfile &profile,
                    uint32_t client_version_number, uint32_t items_major,
                    uint32_t items_minor,
                    const ZonePanelRegistry *zone_registry = nullptr);

  [[nodiscard]] static std::string
  formatSummaryLine(const Domain::MapFormatProfile &profile,
                    const MapFormatSummaryContext &summary_ctx,
                    const ZonePanelRegistry *zone_registry = nullptr);

  [[nodiscard]] static std::string_view
  fluidMappingDisplayName(Domain::FluidMapping mapping) noexcept;

  [[nodiscard]] static std::string_view
  spawnModeDisplayName(Domain::SpawnStorageMode mode) noexcept;

  [[nodiscard]] static std::string
  zoneSystemDisplayName(std::string_view zone_system_id,
                        const ZonePanelRegistry *zone_registry = nullptr);

  [[nodiscard]] static std::string
  formatClientVersionShort(uint32_t version_number);

  // Shared top-level Zones combo (None / TFS Zones / Canary Zones) and
  // Compression checkbox reused by NewMapPanel and MapPropertiesPanel.
  [[nodiscard]] static bool renderZoneSystemCombo(
      Domain::MapFormatProfile &profile,
      const Domain::EffectiveFormatRules &rules,
      const ZonePanelRegistry *zone_registry, bool lock_workspace_intent,
      const char *combo_id, float warning_indent_x = 0.0f);

  [[nodiscard]] static bool renderCompressionCheckbox(
      Domain::MapFormatProfile &profile,
      const Domain::EffectiveFormatRules &rules, const char *checkbox_id,
      float warning_indent_x = 0.0f);

  // Renders all enabled switches from MapFormatProfile + items_major/minor.
  // Returns true whenever any value was modified by the user.
  [[nodiscard]] bool render(Domain::MapFormatProfile &profile,
                            uint32_t &items_major, uint32_t &items_minor,
                            const MapFormatOptionsContext &ctx = {});
};

} // namespace MapEditor::UI
