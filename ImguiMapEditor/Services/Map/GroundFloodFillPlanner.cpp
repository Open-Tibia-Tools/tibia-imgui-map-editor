#include "GroundFloodFill.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/GroundBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Tile.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Brushes/Core/AutoborderExperimentalConfig.h"
#include "Services/Autoborder/AutoborderScratch.h"
#include "Services/BrushSettingsService.h"
#include "Services/Map/Fill/FillRegionUtils.h"
#include "Utils/HashUtils.h"
#include <algorithm>
#include <cstdint>
#include <memory>
#include <random>

namespace MapEditor::Services::Map {

GroundFloodFillPlan planGroundFillForPositions(
    const Domain::ChunkedMap &map, const Autoborder::AutoborderEngine &engine,
    const Brushes::GroundBrush &brush,
    std::span<const Domain::Position> positions,
    const Brushes::DrawContext &ctx,
    const ::MapEditor::Brushes::AutoborderExperimentalConfig *experimentalConfig,
    bool capped, std::optional<bool> autoBorderOverride) {
  GroundFloodFillPlan out;
  out.capped = capped;
  if (!ctx.brushRegistry || positions.empty()) {
    return out;
  }

  std::vector<Domain::Position> validPositions;
  validPositions.reserve(positions.size());
  for (const auto &pos : positions) {
    if (Fill::withinMapBounds(map, pos.x, pos.y, pos.z)) {
      validPositions.push_back(pos);
    }
  }
  if (validPositions.empty()) {
    return out;
  }

  std::sort(validPositions.begin(), validPositions.end());
  validPositions.erase(
      std::unique(validPositions.begin(), validPositions.end()),
      validPositions.end());

  ::MapEditor::Brushes::AutoborderExperimentalConfig floodExpCfg;
  if (const ::MapEditor::Brushes::AutoborderExperimentalConfig *effectiveExperimental =
          experimentalConfig ? experimentalConfig : ctx.experimentalConfig) {
    floodExpCfg.z_order_mode = effectiveExperimental->z_order_mode;
  }

  const uint32_t seed = ctx.rng ? (*ctx.rng)() : Utils::kFnvOffsetBasis;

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
  intent.seed = seed;
  intent.skipFeathering = true;
  intent.positions = validPositions;

  const bool autoBorder =
      autoBorderOverride.has_value()
          ? *autoBorderOverride
          : (!ctx.brushSettings || ctx.brushSettings->getAutoBorder());

  if (autoBorder && engine.canPlan(intent)) {
    Services::Autoborder::AutoborderScratch scratch;
    engine.planInto(map, intent, scratch, out.diffs, false);
  } else {
    out.diffs.reserve(validPositions.size());
    for (const auto &pos : validPositions) {
      const Domain::Tile *before = map.getTile(pos);
      std::unique_ptr<Domain::Tile> after =
          before ? before->clone() : std::make_unique<Domain::Tile>(pos);
      if (brush.placeGroundTile(*after, intent.context)) {
        const bool differs = !before || !before->hasSameState(after.get());
        if (differs) {
          out.diffs.push_back({.position = pos, .after = std::move(after)});
        }
      }
    }
  }

  // Prune unchanged or barrier-filtered tiles from affected_positions so
  // callers never highlight or report untouched tiles.
  if (!out.diffs.empty()) {
    std::vector<Domain::Position> diffPositions;
    diffPositions.reserve(out.diffs.size());
    for (const auto &d : out.diffs) {
      diffPositions.push_back(d.position);
    }
    std::sort(diffPositions.begin(), diffPositions.end());
    validPositions.erase(
        std::remove_if(validPositions.begin(), validPositions.end(),
                       [&diffPositions](const Domain::Position &p) {
                         return !std::binary_search(diffPositions.begin(),
                                                    diffPositions.end(), p);
                       }),
        validPositions.end());
    out.affected_positions = std::move(validPositions);
  } else {
    out.affected_positions.clear();
  }
  out.valid = !out.diffs.empty();
  return out;
}

} // namespace MapEditor::Services::Map
