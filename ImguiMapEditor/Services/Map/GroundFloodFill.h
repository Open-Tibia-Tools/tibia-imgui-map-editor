#pragma once

#include "Brushes/Core/IBrush.h"
#include "Domain/Position.h"
#include "Services/Autoborder/TileDiff.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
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

namespace MapEditor::Services {
class ClientDataService;
}

namespace MapEditor::Services::Autoborder {
class AutoborderEngine;
struct AutoborderExperimentalConfig;
}

namespace MapEditor::Services::Map {

struct GroundFloodFillOptions {
  size_t max_empty_tiles = 16384;
  int32_t max_radius = 512;
  bool constrain_to_room = false;
  bool include_wall_boundary_ground = true;
  uint16_t hovered_item_id = 0;
  const ClientDataService *client_data = nullptr;
};

struct GroundFloodFillPlan {
  bool valid = false;
  bool capped = false;
  bool border_only_swap = false;
  bool border_only_clear = false;
  std::vector<Domain::Position> affected_positions;
  Autoborder::TileDiffList diffs;
};

struct GroundFloodFillResult {
  bool applied = false;
  bool capped = false;
  size_t filled_tiles = 0;
  std::vector<Domain::Position> changed_positions;
};

[[nodiscard]] std::vector<Domain::Position> collectGroundFloodFill(
    const Domain::ChunkedMap &map, const ::MapEditor::Brushes::BrushRegistry &registry,
    const Domain::Position &start_pos, const ::MapEditor::Brushes::GroundBrush &brush,
    size_t max_tiles = 65536, bool *outCapped = nullptr,
    const GroundFloodFillOptions *options = nullptr);

[[nodiscard]] GroundFloodFillPlan planGroundFillForPositions(
    const Domain::ChunkedMap &map, const Autoborder::AutoborderEngine &engine,
    const ::MapEditor::Brushes::GroundBrush &brush,
    std::span<const Domain::Position> positions,
    const ::MapEditor::Brushes::DrawContext &ctx,
    const Autoborder::AutoborderExperimentalConfig *experimentalConfig = nullptr,
    bool capped = false, std::optional<bool> autoBorderOverride = std::nullopt);

[[nodiscard]] GroundFloodFillPlan planGroundFloodFill(
    const Domain::ChunkedMap &map, const Autoborder::AutoborderEngine &engine,
    const ::MapEditor::Brushes::GroundBrush &brush,
    const Domain::Position &start_pos,
    const ::MapEditor::Brushes::DrawContext &ctx, size_t max_tiles = 65536,
    const Autoborder::AutoborderExperimentalConfig *experimentalConfig = nullptr,
    std::optional<bool> autoBorderOverride = std::nullopt,
    const GroundFloodFillOptions *options = nullptr);

GroundFloodFillResult applyGroundFloodFill(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const Autoborder::AutoborderEngine &engine,
    const ::MapEditor::Brushes::GroundBrush &brush, const Domain::Position &start_pos,
    const ::MapEditor::Brushes::DrawContext &ctx, size_t max_tiles = 65536,
    const Autoborder::AutoborderExperimentalConfig *experimentalConfig = nullptr,
    const GroundFloodFillOptions *options = nullptr);

} // namespace MapEditor::Services::Map
