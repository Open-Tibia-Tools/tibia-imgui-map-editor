#pragma once

#include "Services/Autoborder/AutoborderResolver.h"
#include "Services/Autoborder/TileDiff.h"
#include <cstdint>
#include <memory>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
struct Position;
} // namespace MapEditor::Domain

namespace MapEditor::Services::Autoborder {

struct AutoborderScratch;

class AutoborderEngine {
public:
  AutoborderEngine();
  ~AutoborderEngine();

  AutoborderEngine(const AutoborderEngine &) = delete;
  AutoborderEngine &operator=(const AutoborderEngine &) = delete;

  [[nodiscard]] bool canPlan(const PlacementIntent &intent) const;

  /**
   * Reusable-scratch planning entry point used by both hover previews and
   * brush stroke commits. Preserves pure plan-then-apply semantics while
   * eliminating per-call ChunkedMap allocation, double tile cloning, and
   * vector-sort neighbor expansion.
   */
  void planInto(const Domain::ChunkedMap &map, const PlacementIntent &intent,
                AutoborderScratch &scratch, TileDiffList &outDiffs,
                bool includeUnchangedFootprint = false) const;

  /**
   * Deterministic base seed for a PlacementIntent, shared by planned
   * autoborder resolution and direct-draw commits for preview/commit parity.
   */
  [[nodiscard]] static uint32_t
  makeIntentBaseSeed(const PlacementIntent &intent) noexcept;

  /**
   * World-space per-tile deterministic hash seed invariant across viewport
   * clipping, hover-to-click commit, and multi-frame drag batching.
   */
  [[nodiscard]] static uint32_t
  makeWorldTileSeed(uint32_t baseSeed, const Domain::Position &pos) noexcept;

private:
  void planInternal(const Domain::ChunkedMap &map,
                    const PlacementIntent &intent, AutoborderScratch &scratch,
                    TileDiffList &outDiffs,
                    bool includeUnchangedFootprint) const;

  [[nodiscard]] const AutoborderResolver *
  findResolver(const PlacementIntent &intent) const;

  std::vector<std::unique_ptr<AutoborderResolver>> resolvers_;
};

} // namespace MapEditor::Services::Autoborder
