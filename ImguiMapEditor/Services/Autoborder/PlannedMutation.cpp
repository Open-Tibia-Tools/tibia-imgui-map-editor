#include "PlannedMutation.h"

#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/AutoborderScratch.h"
#include "Services/Autoborder/PlacementIntent.h"
#include "Services/Autoborder/TileDiff.h"

namespace MapEditor::Services::Autoborder {

PlannedMutationResult applyPlannedIntentWithHistory(
    const AutoborderEngine &engine, Domain::ChunkedMap &map,
    Domain::History::HistoryManager &history, const PlacementIntent &intent,
    AutoborderScratch &scratch,
    std::vector<Domain::Position> *changedPositions) {
  if (changedPositions) {
    changedPositions->clear();
  }

  if (!engine.canPlan(intent)) {
    return PlannedMutationResult::Unsupported;
  }

  TileDiffList diffs;
  engine.planInto(map, intent, scratch, diffs, false);
  if (diffs.empty()) {
    return PlannedMutationResult::NoChange;
  }

  if (changedPositions) {
    changedPositions->reserve(diffs.size());
    for (const auto &diff : diffs) {
      changedPositions->push_back(diff.position);
    }
  }

  applyTileDiffsWithHistory(map, history, std::move(diffs));
  return PlannedMutationResult::Applied;
}

} // namespace MapEditor::Services::Autoborder
