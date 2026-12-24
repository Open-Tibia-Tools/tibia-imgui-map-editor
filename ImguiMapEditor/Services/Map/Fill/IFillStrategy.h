#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Position.h"
#include "Services/Autoborder/TileDiff.h"
#include "Services/Map/Fill/FillTypes.h"
#include <span>
#include <string>

namespace MapEditor::Services::Map::Fill {

[[nodiscard]] inline FillApplyResult applyTileDiffFillPlan(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const std::string &operationName, const FillPlan &plan) {
  FillApplyResult result;
  if (!plan.valid || plan.diffs.empty()) {
    return result;
  }

  Autoborder::TileDiffList cloned;
  cloned.reserve(plan.diffs.size());
  result.changedPositions.reserve(plan.diffs.size());
  for (const auto &diff : plan.diffs) {
    cloned.push_back({.position = diff.position,
                      .after = diff.after ? diff.after->clone() : nullptr});
    result.changedPositions.push_back(diff.position);
  }

  history.beginOperation(operationName,
                         plan.eraseMode ? Domain::History::ActionType::Delete
                                        : Domain::History::ActionType::Draw,
                         nullptr);
  Autoborder::applyTileDiffsWithHistory(map, history, std::move(cloned));
  history.endOperation(&map, nullptr);

  result.applied = true;
  result.capped = plan.capped;
  result.affectedTiles = plan.affectedPositions.empty()
                             ? result.changedPositions.size()
                             : plan.affectedPositions.size();
  return result;
}

[[nodiscard]] inline FillApplyResult applyTileDiffFillPlan(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const std::string &operationName, FillPlan &&plan) {
  FillApplyResult result;
  if (!plan.valid || plan.diffs.empty()) {
    return result;
  }

  result.changedPositions.reserve(plan.diffs.size());
  for (const auto &diff : plan.diffs) {
    result.changedPositions.push_back(diff.position);
  }

  const size_t affectedTiles = plan.affectedPositions.empty()
                                   ? result.changedPositions.size()
                                   : plan.affectedPositions.size();
  const bool capped = plan.capped;
  const auto actionType = plan.eraseMode ? Domain::History::ActionType::Delete
                                         : Domain::History::ActionType::Draw;

  history.beginOperation(operationName, actionType, nullptr);
  Autoborder::applyTileDiffsWithHistory(map, history, std::move(plan.diffs));
  history.endOperation(&map, nullptr);

  result.applied = true;
  result.capped = capped;
  result.affectedTiles = affectedTiles;
  return result;
}

class IFillStrategy {
public:
  virtual ~IFillStrategy() = default;

  [[nodiscard]] virtual bool
  supports(const ::MapEditor::Brushes::IBrush &brush) const noexcept = 0;

  [[nodiscard]] virtual FillPlan
  plan(const FillContext &ctx, const Domain::Position &cursorPos,
       std::span<const Domain::Position> selectionMask) const = 0;

  virtual FillApplyResult apply(Domain::ChunkedMap &map,
                                Domain::History::HistoryManager &history,
                                const FillContext &ctx,
                                const FillPlan &plan) const = 0;

  virtual FillApplyResult apply(Domain::ChunkedMap &map,
                                Domain::History::HistoryManager &history,
                                const FillContext &ctx,
                                FillPlan &&plan) const {
    return apply(map, history, ctx, static_cast<const FillPlan &>(plan));
  }
};

} // namespace MapEditor::Services::Map::Fill
