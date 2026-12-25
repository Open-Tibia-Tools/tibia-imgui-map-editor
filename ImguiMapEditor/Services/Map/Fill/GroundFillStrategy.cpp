#include "GroundFillStrategy.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/GroundBrush.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/BrushSettingsService.h"
#include "Services/Map/Fill/FillRegionUtils.h"
#include "Services/Map/GroundFloodFill.h"
#include <random>

namespace MapEditor::Services::Map::Fill {

namespace {
constexpr size_t kMaxGroundFillTiles = 65536;
constexpr size_t kMaxEmptyGroundFillTiles = 16384;
constexpr size_t kMaxGroundMaskFillTiles = 65536;
constexpr int32_t kMaxGroundFillRadius = 512;
} // namespace

bool GroundFillStrategy::supports(const ::MapEditor::Brushes::IBrush &brush) const noexcept {
  return brush.getType() == ::MapEditor::Brushes::BrushType::Ground;
}

FillPlan GroundFillStrategy::plan(
    const FillContext &ctx, const Domain::Position &cursorPos,
    std::span<const Domain::Position> selectionMask) const {
  FillPlan out;
  out.eraseMode = false;
  if (!ctx.map || !ctx.brush || !ctx.registry) {
    return out;
  }
  const auto *groundBrush =
      ::MapEditor::Brushes::asBrush<::MapEditor::Brushes::GroundBrush>(
          ctx.brush);
  if (!groundBrush) {
    return out;
  }
  out.targetBrushName = groundBrush->getName();

  std::mt19937 rng(ctx.seed != 0u ? ctx.seed : 1u);
  ::MapEditor::Brushes::DrawContext drawCtx;
  drawCtx.brushRegistry = ctx.registry;
  drawCtx.brushSettings = ctx.brushSettings;
  drawCtx.clientData = ctx.clientData;
  drawCtx.ownerBrushId = ctx.registry->getBrushId(groundBrush);
  drawCtx.rng = &rng;
  drawCtx.experimentalConfig = ctx.experimentalConfig;

  Autoborder::AutoborderEngine fallbackEngine;
  const Autoborder::AutoborderEngine &engine =
      ctx.autoborderEngine ? *ctx.autoborderEngine : fallbackEngine;

  const Domain::Tile *startTile = ctx.map->getTile(cursorPos);
  const bool startedOnEmpty = !startTile || !startTile->hasGround();

  GroundFloodFillPlan rawPlan;
  if (!selectionMask.empty()) {
    out.selectionMasked = true;
    auto normalized = normalizeSelectionMask(selectionMask);
    if (!isCursorInsideSelectionMask(cursorPos, normalized)) {
      return out;
    }
    bool maskCapped = false;
    if (normalized.size() > kMaxGroundMaskFillTiles) {
      normalized.resize(kMaxGroundMaskFillTiles);
      maskCapped = true;
    }
    rawPlan = planGroundFillForPositions(*ctx.map, engine, *groundBrush,
                                         normalized, drawCtx,
                                         ctx.experimentalConfig, maskCapped,
                                         ctx.autoBorder);
  } else {
    GroundFloodFillOptions opts;
    opts.max_empty_tiles = kMaxEmptyGroundFillTiles;
    opts.max_radius = kMaxGroundFillRadius;
    opts.constrain_to_room = !ctx.ignoreRoomWalls;
    opts.include_wall_boundary_ground = true;
    opts.hovered_item_id = ctx.hoveredItemId;
    opts.client_data = ctx.clientData;
    rawPlan = planGroundFloodFill(*ctx.map, engine, *groundBrush, cursorPos,
                                  drawCtx, kMaxGroundFillTiles,
                                  ctx.experimentalConfig, ctx.autoBorder,
                                  &opts);
  }

  out.valid = rawPlan.valid;
  out.capped = rawPlan.capped;
  out.affectedPositions = std::move(rawPlan.affected_positions);
  out.diffs = std::move(rawPlan.diffs);
  if (out.valid && out.capped) {
    if (out.selectionMasked) {
      out.capWarning =
          "Selection ground fill stopped at the 65,536-tile safety limit.";
    } else if (startedOnEmpty) {
      out.capWarning =
          "Empty-tile ground fill stopped at the 16,384-tile / 512-radius safety limit.";
    } else {
      out.capWarning =
          "Ground flood fill stopped at the safety limit (65,536 tiles / 512-tile radius).";
    }
  }
  return out;
}

FillApplyResult GroundFillStrategy::apply(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const FillContext & /*ctx*/, const FillPlan &plan) const {
  return applyTileDiffFillPlan(map, history,
                               "Flood fill: " + plan.targetBrushName, plan);
}

FillApplyResult GroundFillStrategy::apply(
    Domain::ChunkedMap &map, Domain::History::HistoryManager &history,
    const FillContext & /*ctx*/, FillPlan &&plan) const {
  const std::string opName = "Flood fill: " + plan.targetBrushName;
  return applyTileDiffFillPlan(map, history, opName, std::move(plan));
}

} // namespace MapEditor::Services::Map::Fill
