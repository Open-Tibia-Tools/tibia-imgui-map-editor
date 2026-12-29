#pragma once

#include "Domain/Position.h"
#include "Services/Autoborder/PlacementIntent.h"
#include "Services/Autoborder/TileDiff.h"
#include <cstdint>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
} // namespace MapEditor::Domain

namespace MapEditor::Services::Autoborder {

struct AutoborderScratch;

struct ScratchPlanContext {
  const Domain::ChunkedMap &sourceMap;
  PlacementIntent &localIntent;
  const Domain::Position &anchor;
  uint32_t baseSeed = 0u;
  bool applyProtection = false;
  bool includeUnchangedFootprint = false;
  AutoborderScratch &scratch;
  TileDiffList &outDiffs;
};

class AutoborderResolver {
public:
  virtual ~AutoborderResolver() = default;

  [[nodiscard]] virtual bool canResolve(const PlacementIntent &intent) const = 0;

  /**
   * Optional bitmask-accelerated planning hook operating directly on
   * AutoborderScratch. Returns false to use the standard position-vector flow.
   */
  [[nodiscard]] virtual bool
  planWithScratch(const ScratchPlanContext &ctx) const {
    (void)ctx;
    return false;
  }

  [[nodiscard]] virtual std::vector<Domain::Position>
  expandAffectedPositions(const Domain::ChunkedMap &sourceMap,
                          const PlacementIntent &intent) const {
    (void)sourceMap;
    (void)intent;
    return {};
  }

  [[nodiscard]] virtual std::vector<Domain::Position>
  expandReadPositions(const PlacementIntent &intent,
                      const std::vector<Domain::Position> &affected) const;

  virtual void applyAndResolve(
      Domain::ChunkedMap &scratchMap,
      const Domain::ChunkedMap &sourceMap,
      const PlacementIntent &intent,
      const std::vector<Domain::Position> &affected,
      uint32_t baseSeed,
      std::vector<Domain::Position> *appliedOut = nullptr) const {
    (void)scratchMap;
    (void)sourceMap;
    (void)intent;
    (void)affected;
    (void)baseSeed;
    (void)appliedOut;
  }
};

} // namespace MapEditor::Services::Autoborder
