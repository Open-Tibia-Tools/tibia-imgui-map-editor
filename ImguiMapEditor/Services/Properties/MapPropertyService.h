#pragma once

#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Services/Properties/PropertyTypes.h"
#include <cstdint>
#include <string>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
namespace History {
class HistoryManager;
} // namespace History
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class ClientVersionRegistry;
} // namespace MapEditor::Services

namespace MapEditor::Services::Properties {

struct MapMetadataSummary {
  std::string map_name;
  std::string client_version_name;
  uint32_t otbm_version = 0;
  uint32_t items_major = 0;
  uint32_t items_minor = 0;
  uint16_t map_width = 0;
  uint16_t map_height = 0;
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
 * when changed, skips history on no-op or unsupported format.
 */
[[nodiscard]] bool applyMapProperties(Domain::ChunkedMap &map,
                                      Domain::History::HistoryManager *history,
                                      const MapPropertyPlan &plan);

/**
 * Atomic Apply (session views): applies via MapPropertiesDelta and calls
 * document.setModified(true) when changes were committed.
 */
[[nodiscard]] bool applyMapProperties(Core::IMapDocumentView &document,
                                      Core::ISessionHistoryView &history_view,
                                      const MapPropertyPlan &plan);

} // namespace MapPropertyService
} // namespace MapEditor::Services::Properties
