#pragma once

#include "Domain/ClientVersion.h"
#include "Domain/MapFormatProfile.h"
#include "Services/Map/MapParityTypes.h"
#include <cstdint>

namespace MapEditor::Domain {
class ChunkedMap;
class ItemDefinitionStore;
} // namespace MapEditor::Domain

namespace MapEditor::Services {

class ClientDataService;

/**
 * Pure, stateless pre-flight analyzer for MapPropertiesPanel format transitions.
 * Classifies impacts into AutoAdapted (Info), LossyOnSave (Warning), and
 * RequiresConvertedCopy (Error/Blocker).
 */
class MapFormatChangeAnalyzer {
public:
  [[nodiscard]] static FormatChangeAnalysis analyze(
      const Domain::ChunkedMap &map,
      const Domain::ItemDefinitionStore *catalog,
      const Domain::MapFormatProfile &current_profile,
      const Domain::MapFormatProfile &proposed_profile,
      const Domain::ClientVersion *client_version = nullptr,
      const Domain::MapFormatProfile *workspace_intent = nullptr,
      uint32_t proposed_items_major = 0,
      uint32_t proposed_items_minor = 0);

  [[nodiscard]] static FormatChangeAnalysis analyze(
      const Domain::ChunkedMap &map,
      const ClientDataService *client_data,
      const Domain::MapFormatProfile &current_profile,
      const Domain::MapFormatProfile &proposed_profile,
      const Domain::ClientVersion *client_version = nullptr,
      const Domain::MapFormatProfile *workspace_intent = nullptr,
      uint32_t proposed_items_major = 0,
      uint32_t proposed_items_minor = 0);
};

} // namespace MapEditor::Services
