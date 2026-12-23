#pragma once

#include "Brushes/Core/IBrush.h"
#include "Domain/Position.h"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace MapEditor::Brushes {
class BrushRegistry;
class GroundBrush;
} // namespace MapEditor::Brushes

namespace MapEditor::Domain {
class ChunkedMap;
namespace History {
class HistoryManager;
}
} // namespace MapEditor::Domain

namespace MapEditor::Services::Autoborder {
class AutoborderEngine;
struct AutoborderExperimentalConfig;
}

namespace MapEditor::Services::Map {

struct GroundFloodFillResult {
  bool applied = false;
  bool capped = false;
  size_t filled_tiles = 0;
  std::vector<Domain::Position> changed_positions;
};

[[nodiscard]] std::vector<Domain::Position> collectGroundFloodFill(
    const Domain::ChunkedMap &map, const ::MapEditor::Brushes::BrushRegistry &registry,
    const Domain::Position &start_pos, const ::MapEditor::Brushes::GroundBrush &brush,
    size_t max_tiles = 16384);

GroundFloodFillResult applyGroundFloodFill(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const Autoborder::AutoborderEngine &engine,
    const ::MapEditor::Brushes::GroundBrush &brush, const Domain::Position &start_pos,
    const ::MapEditor::Brushes::DrawContext &ctx, size_t max_tiles = 16384,
    const Autoborder::AutoborderExperimentalConfig *experimentalConfig = nullptr);

} // namespace MapEditor::Services::Map
