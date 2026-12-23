#include "GroundFloodFill.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/AutoborderExperimentalConfig.h"
#include "Services/Autoborder/PlannedMutation.h"
#include "Services/BrushSettingsService.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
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
  const uint16_t target_raw_id =
      (!match_empty && !target_brush)
          ? static_cast<uint16_t>(start_tile->getGround()->getServerId())
          : uint16_t{0};

  // Clicking on the same ground brush (or an item already owned by it) is a no-op.
  if (!match_empty) {
    if (target_brush == &brush) {
      return {};
    }
    if (!target_brush &&
        (target_raw_id == 0 || brush.ownsItem(start_tile->getGround()))) {
      return {};
    }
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
      const int64_t nx64 = static_cast<int64_t>(pos.x) + dx;
      const int64_t ny64 = static_cast<int64_t>(pos.y) + dy;
      if (nx64 < std::numeric_limits<int32_t>::min() ||
          nx64 > std::numeric_limits<int32_t>::max() ||
          ny64 < std::numeric_limits<int32_t>::min() ||
          ny64 > std::numeric_limits<int32_t>::max()) {
        continue;
      }
      const int32_t nx = static_cast<int32_t>(nx64);
      const int32_t ny = static_cast<int32_t>(ny64);
      if (!withinMapBounds(map, nx, ny, start_pos.z)) {
        continue;
      }
      if (std::abs(nx64 - static_cast<int64_t>(start_pos.x)) > kFloodFillRadius ||
          std::abs(ny64 - static_cast<int64_t>(start_pos.y)) > kFloodFillRadius) {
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
      } else if (target_brush != nullptr) {
        if (!nt || !nt->hasGround()) {
          continue;
        }
        if (Brushes::GroundBrush::resolveGroundBrush(registry, *nt) !=
            target_brush) {
          continue;
        }
      } else {
        if (!nt || !nt->hasGround()) {
          continue;
        }
        if (Brushes::GroundBrush::resolveGroundBrush(registry, *nt) != nullptr ||
            static_cast<uint16_t>(nt->getGround()->getServerId()) !=
                target_raw_id) {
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
    const Brushes::DrawContext &ctx, size_t max_tiles,
    const Autoborder::AutoborderExperimentalConfig *experimentalConfig) {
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

  Autoborder::AutoborderExperimentalConfig floodExpCfg;
  if (const Autoborder::AutoborderExperimentalConfig *effectiveExperimental =
          experimentalConfig ? experimentalConfig : ctx.experimentalConfig) {
    floodExpCfg.z_order_mode = effectiveExperimental->z_order_mode;
  }

  Autoborder::PlacementIntent intent;
  intent.brush = &brush;
  intent.mode = Autoborder::PlacementMode::Draw;
  intent.context = ctx;
  intent.context.modifiers &= ~Brushes::Modifiers::Alt;
  intent.context.altReplace = nullptr;
  intent.context.ownerBrushId = ctx.brushRegistry->getBrushId(&brush);
  intent.context.experimentalConfig = &floodExpCfg;
  intent.context.activeStrokeBrush = &brush;
  intent.experimentalConfig = &floodExpCfg;
  intent.skipFeathering = true;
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
