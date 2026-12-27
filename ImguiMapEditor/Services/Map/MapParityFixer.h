#pragma once

#include "Domain/FluidColorMap.h"
#include "Domain/FormatRules.h"
#include "Domain/Position.h"
#include "Services/Map/MapParityTypes.h"
#include <cstddef>
#include <span>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
class ItemDefinitionStore;
namespace History {
class HistoryManager;
} // namespace History
} // namespace MapEditor::Domain

namespace MapEditor::Services {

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

  static ParityFixResult fixAllSafe(
      Domain::ChunkedMap &map,
      const Domain::ItemDefinitionStore *catalog,
      const Domain::EffectiveFormatRules &rules,
      std::span<const ParityIssue> issues,
      Domain::History::HistoryManager *history = nullptr);

  /**
   * Pure scan returning tile positions containing at least one fluid/splash
   * item whose subtype changes when translating from_mapping -> to_mapping.
   */
  [[nodiscard]] static std::vector<Domain::Position>
  collectFluidRemapPositions(const Domain::ChunkedMap &map,
                             const Domain::ItemDefinitionStore *catalog,
                             Domain::FluidMapping from_mapping,
                             Domain::FluidMapping to_mapping);

  /**
   * Mutates fluid subtypes on the specified tile positions (marking modified
   * tiles dirty). Callers own the HistoryManager transaction boundary.
   */
  static size_t remapFluidsOnPositions(
      Domain::ChunkedMap &map,
      const Domain::ItemDefinitionStore *catalog,
      std::span<const Domain::Position> positions,
      Domain::FluidMapping from_mapping,
      Domain::FluidMapping to_mapping,
      std::vector<Domain::Position> *out_affected = nullptr);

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
};

} // namespace MapEditor::Services
