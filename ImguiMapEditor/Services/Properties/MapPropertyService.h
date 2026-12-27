#pragma once

#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/FluidColorMap.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Position.h"
#include "Services/Properties/PropertyTypes.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
class ItemDefinitionStore;
namespace History {
class HistoryManager;
} // namespace History
} // namespace MapEditor::Domain

namespace MapEditor::IO {
class ZoneCodecRegistry;
} // namespace MapEditor::IO

namespace MapEditor::Services {
class ClientVersionRegistry;
} // namespace MapEditor::Services

namespace MapEditor::Services::Properties {

struct MapMetadataSummary {
  std::string map_name;
  std::string client_version_name;
  Domain::ServerFamily server_family = Domain::ServerFamily::Tfs;
  Domain::OtbmVersion otbm_version = Domain::OtbmVersion::V3;
  uint32_t items_major = 0;
  uint32_t items_minor = 0;
  uint16_t map_width = 0;
  uint16_t map_height = 0;
  bool compress_gzip = false;
  bool use_attribute_map = false;
  Domain::SpawnStorageMode spawn_mode = Domain::SpawnStorageMode::Unified;
  std::string spawn_codec_id;
  Domain::ZoneSystemId zone_system_id;
  Domain::FluidMapping fluid_mapping = Domain::FluidMapping::Tfs;
  std::string server_family_label;
  std::string spawn_format_label;
  std::string zone_system_label;
};

struct MapPropertyPlan {
  bool supported = false;
  bool has_changes = false;
  std::vector<std::string> next_descriptions;
  std::string house_file;
  std::string spawn_file;
  std::string monster_file;
  std::string npc_file;
  std::string zone_file;
  std::string waypoint_file;
  Domain::MapFormatProfile next_format_profile;
  uint32_t next_items_major = 0;
  uint32_t next_items_minor = 0;
};

struct FluidRemapRequest {
  const Domain::ItemDefinitionStore *catalog = nullptr;
  Domain::FluidMapping from = Domain::FluidMapping::Tfs;
  Domain::FluidMapping to = Domain::FluidMapping::Tfs;

  [[nodiscard]] bool isActive() const noexcept { return from != to; }
};

struct MapPropertyApplyOptions {
  std::optional<FluidRemapRequest> fluid_remap;
  const IO::ZoneCodecRegistry *zone_codecs = nullptr;
};

struct MapPropertyApplyResult {
  bool properties_applied = false;
  size_t fluid_items_remapped = 0;
  std::vector<Domain::Position> affected_positions;

  [[nodiscard]] bool anyChanged() const noexcept {
    return properties_applied || fluid_items_remapped > 0u;
  }
};

namespace MapPropertyService {

/**
 * Returns true for OTBM maps (including new unsaved maps whose filename is
 * empty) and false for SEC maps (MapContainerFormat::Sec).
 */
[[nodiscard]] bool isSupported(const Domain::ChunkedMap &map) noexcept;

[[nodiscard]] MapMetadataSummary
readMapMetadata(const Domain::ChunkedMap &map,
                const Services::ClientVersionRegistry *registry = nullptr);

[[nodiscard]] MapPropertyEdit readMapProperties(const Domain::ChunkedMap &map);

/**
 * Pure Decide step: edits primary descriptions_[0] while preserving
 * descriptions_[1..N] intact, and detects no-op edits cleanly.
 */
[[nodiscard]] MapPropertyPlan planMapProperties(const Domain::ChunkedMap &map,
                                                const MapPropertyEdit &edit);

/**
 * Atomic Apply (pure map + optional HistoryManager): records MapPropertiesDelta
 * and optional fluid subtype remapping inside ONE single HistoryManager
 * operation so a single Undo reverts both and a single Redo reapplies both.
 */
[[nodiscard]] MapPropertyApplyResult applyMapProperties(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    const MapPropertyPlan &plan, const MapPropertyApplyOptions &options);

/**
 * Atomic Apply (session views + options): commits map properties and optional
 * fluid subtype remapping in one undo entry, marks document modified, and
 * notifies mutated tile positions.
 */
[[nodiscard]] MapPropertyApplyResult applyMapProperties(
    Core::IMapDocumentView &document, Core::ISessionHistoryView &history_view,
    const MapPropertyPlan &plan, const MapPropertyApplyOptions &options);

/**
 * Convenience Apply (pure map + optional HistoryManager, no fluid remap).
 */
[[nodiscard]] bool applyMapProperties(Domain::ChunkedMap &map,
                                      Domain::History::HistoryManager *history,
                                      const MapPropertyPlan &plan);

/**
 * Convenience Apply (session views, no fluid remap).
 */
[[nodiscard]] bool applyMapProperties(Core::IMapDocumentView &document,
                                      Core::ISessionHistoryView &history_view,
                                      const MapPropertyPlan &plan);

} // namespace MapPropertyService
} // namespace MapEditor::Services::Properties
