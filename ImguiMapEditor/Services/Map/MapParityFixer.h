#pragma once

#include "Domain/FluidColorMap.h"
#include "Domain/FormatRules.h"
#include "Services/Map/MapParityTypes.h"
#include <span>

namespace MapEditor::Domain {
class ChunkedMap;
class ItemDefinitionStore;
namespace History {
class HistoryManager;
} // namespace History
} // namespace MapEditor::Domain

namespace MapEditor::Services {

class ClientDataService;

/**
 * Transactional, undoable 1-click repair collaborator for MapParityValidator.
 * Every mutation flows through Domain::History::HistoryManager so Ctrl+Z
 * cleanly restores tiles, houses, and map format metadata.
 */
class MapParityFixer {
public:
  static ParityFixResult fixIssue(
      Domain::ChunkedMap &map,
      const Domain::ItemDefinitionStore *catalog,
      const Domain::EffectiveFormatRules &rules,
      const ParityIssue &issue,
      Domain::History::HistoryManager *history = nullptr);

  static ParityFixResult fixIssue(
      Domain::ChunkedMap &map,
      const ClientDataService *client_data,
      const Domain::EffectiveFormatRules &rules,
      const ParityIssue &issue,
      Domain::History::HistoryManager *history = nullptr);

  static ParityFixResult fixAllSafe(
      Domain::ChunkedMap &map,
      const Domain::ItemDefinitionStore *catalog,
      const Domain::EffectiveFormatRules &rules,
      std::span<const ParityIssue> issues,
      Domain::History::HistoryManager *history = nullptr);

  static ParityFixResult fixAllSafe(
      Domain::ChunkedMap &map,
      const ClientDataService *client_data,
      const Domain::EffectiveFormatRules &rules,
      std::span<const ParityIssue> issues,
      Domain::History::HistoryManager *history = nullptr);

  /**
   * Undoable fluid subtype translator across FluidMapping dialects
   * (Tfs <-> Canary <-> Srv) via Domain::translateFluidId().
   */
  static ParityFixResult remapFluidSubtypes(
      Domain::ChunkedMap &map,
      const Domain::ItemDefinitionStore *catalog,
      Domain::FluidMapping from_mapping,
      Domain::FluidMapping to_mapping,
      Domain::History::HistoryManager *history = nullptr);

  static ParityFixResult remapFluidSubtypes(
      Domain::ChunkedMap &map,
      const ClientDataService *client_data,
      Domain::FluidMapping from_mapping,
      Domain::FluidMapping to_mapping,
      Domain::History::HistoryManager *history = nullptr);
};

} // namespace MapEditor::Services
