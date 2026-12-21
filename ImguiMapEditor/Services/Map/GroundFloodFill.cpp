#include "GroundFloodFill.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Tile.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/PlannedMutation.h"
#include "Services/BrushSettingsService.h"
#include <array>
#include <cstdint>
#include <queue>
#include <spdlog/spdlog.h>

namespace MapEditor::Services::Map {

namespace {

constexpr int32_t kFloodFillRadius = 256;
constexpr int32_t kFloodFillStride = 2 * kFloodFillRadius + 1;

constexpr std::array<std::pair<int32_t, int32_t>, 4> kCardinalDirs{{
    {0, -1},
    {-1, 0},
    {1, 0},
    {0, 1},
}};

[[nodiscard]] bool withinMapBounds(const Domain::ChunkedMap &map, int32_t x,
                                   int32_t y, int16_t z) noexcept {
  if (z < Domain::ChunkedMap::FLOOR_MIN || z > Domain::ChunkedMap::FLOOR_MAX) {
    return false;
  }
  if (x < 0 || y < 0) {
    return false;
  }
  if (map.getWidth() > 0 && x >= static_cast<int32_t>(map.getWidth())) {
    return false;
  }
  if (map.getHeight() > 0 && y >= static_cast<int32_t>(map.getHeight())) {
    return false;
  }
  return true;
}

} // namespace

std::vector<Domain::Position> collectGroundFloodFill(
    const Domain::ChunkedMap &map, const Brushes::BrushRegistry &registry,
    const Domain::Position &start_pos, const Brushes::GroundBrush &brush,
    size_t max_tiles) {
  if (max_tiles == 0 ||
      !withinMapBounds(map, start_pos.x, start_pos.y, start_pos.z)) {
    return {};
  }

  const Domain::Tile *start_tile = map.getTile(start_pos);
  const bool match_empty = !start_tile || !start_tile->hasGround();
  const Brushes::GroundBrush *target_brush =
      match_empty ? nullptr
                  : Brushes::GroundBrush::resolveGroundBrush(registry,
                                                             *start_tile);

  // Clicking on the same ground brush or on unbrushed raw ground is a no-op.
  if (!match_empty && (!target_brush || target_brush == &brush)) {
    return {};
  }

  std::vector<Domain::Position> result;
  result.reserve(std::min<size_t>(max_tiles, 1024));
  std::vector<uint8_t> visited(
      static_cast<size_t>(kFloodFillStride) *
          static_cast<size_t>(kFloodFillStride),
      0);
  auto markVisited = [&](int32_t x, int32_t y) -> bool {
    const size_t idx =
        static_cast<size_t>(x - start_pos.x + kFloodFillRadius) +
        static_cast<size_t>(y - start_pos.y + kFloodFillRadius) *
            static_cast<size_t>(kFloodFillStride);
    if (visited[idx] != 0) {
      return false;
    }
    visited[idx] = 1;
    return true;
  };
  std::queue<Domain::Position> queue;

  markVisited(start_pos.x, start_pos.y);
  queue.push(start_pos);

  while (!queue.empty() && result.size() < max_tiles) {
    const Domain::Position pos = queue.front();
    queue.pop();
    result.push_back(pos);

    for (const auto &[dx, dy] : kCardinalDirs) {
      const int32_t nx = pos.x + dx;
      const int32_t ny = pos.y + dy;
      if (!withinMapBounds(map, nx, ny, start_pos.z)) {
        continue;
      }
      if (std::abs(nx - start_pos.x) > kFloodFillRadius ||
          std::abs(ny - start_pos.y) > kFloodFillRadius) {
        continue;
      }

      if (!markVisited(nx, ny)) {
        continue;
      }

      const Domain::Position next{nx, ny, start_pos.z};
      const Domain::Tile *nt = map.getTile(next);
      if (match_empty) {
        if (nt && nt->hasGround()) {
          continue;
        }
      } else {
        if (!nt || !nt->hasGround()) {
          continue;
        }
        if (Brushes::GroundBrush::resolveGroundBrush(registry, *nt) !=
            target_brush) {
          continue;
        }
      }

      queue.push(next);
    }
  }

  return result;
}

GroundFloodFillResult applyGroundFloodFill(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const Autoborder::AutoborderEngine &engine,
    const Brushes::GroundBrush &brush, const Domain::Position &start_pos,
    const Brushes::DrawContext &ctx, size_t max_tiles) {
  GroundFloodFillResult out;
  if (!ctx.brushRegistry) {
    return out;
  }

  auto positions = collectGroundFloodFill(map, *ctx.brushRegistry, start_pos,
                                          brush, max_tiles + 1);
  if (positions.empty()) {
    return out;
  }

  if (positions.size() > max_tiles) {
    out.capped = true;
    positions.resize(max_tiles);
    spdlog::warn("[GroundFloodFill] Fill reached cap of {} tiles at ({}, {}, {})",
                 max_tiles, start_pos.x, start_pos.y, start_pos.z);
  }

  Autoborder::PlacementIntent intent;
  intent.brush = &brush;
  intent.mode = Autoborder::PlacementMode::Draw;
  intent.context = ctx;
  intent.context.modifiers &= ~Brushes::Modifiers::Alt;
  intent.context.altReplace = nullptr;
  intent.context.ownerBrushId = ctx.brushRegistry->getBrushId(&brush);
  intent.positions = positions;

  history.beginOperation("Flood fill: " + brush.getName(),
                         Domain::History::ActionType::Draw, nullptr);

  if (!ctx.brushSettings || ctx.brushSettings->getAutoBorder()) {
    const auto res = Autoborder::applyPlannedIntentWithHistory(
        engine, map, history, intent, &out.changed_positions);
    if (res != Autoborder::PlannedMutationResult::Applied) {
      history.cancelOperation();
      return out;
    }
  } else {
    for (const auto &pos : positions) {
      history.recordTileBefore(pos, map.getTile(pos));
    }
    for (const auto &pos : positions) {
      if (auto *tile = map.getOrCreateTile(pos)) {
        if (brush.placeGroundTile(*tile, intent.context)) {
          out.changed_positions.push_back(pos);
        }
      }
    }
    if (out.changed_positions.empty()) {
      history.cancelOperation();
      return out;
    }
    map.markChanged();
  }

  history.endOperation(&map, nullptr);
  out.applied = true;
  out.filled_tiles = positions.size();
  return out;
}

} // namespace MapEditor::Services::Map
