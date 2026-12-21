#pragma once

#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Position.h"
#include "Domain/Zones/IZoneStore.h"
#include <span>
#include <vector>

namespace MapEditor::Services::MapEditingZones {

inline void recordZoneMoveBefore(Domain::ChunkedMap *map,
                                 Domain::History::HistoryManager &history,
                                 std::span<const Domain::Position> ground_sources,
                                 int32_t dx, int32_t dy, int16_t dz) {
  if (!map || !map->getZoneStore() || ground_sources.empty()) {
    return;
  }
  std::vector<Domain::Position> positions;
  positions.reserve(ground_sources.size() * 2);
  for (const auto &from : ground_sources) {
    positions.push_back(from);
    positions.emplace_back(from.x + dx, from.y + dy,
                           static_cast<int16_t>(from.z + dz));
  }
  history.recordZonePositionsBefore(map, positions);
}

inline void transferMovedZones(Domain::ChunkedMap *map,
                               std::span<const Domain::Position> moved_dests,
                               int32_t dx, int32_t dy, int16_t dz) {
  auto *store = map ? map->getZoneStore() : nullptr;
  if (!store || moved_dests.empty()) {
    return;
  }
  std::vector<Domain::Position> sources;
  sources.reserve(moved_dests.size());
  for (const auto &to : moved_dests) {
    sources.emplace_back(to.x - dx, to.y - dy,
                         static_cast<int16_t>(to.z - dz));
  }
  auto payload =
      store->extractClipboardPayload(sources, Domain::Position{0, 0, 0});
  store->clearPositions(sources);
  store->clearPositions(moved_dests);
  if (payload && !payload->empty()) {
    store->applyClipboardPayload(*payload, Domain::Position{dx, dy, dz}, true);
  }
}

} // namespace MapEditor::Services::MapEditingZones
