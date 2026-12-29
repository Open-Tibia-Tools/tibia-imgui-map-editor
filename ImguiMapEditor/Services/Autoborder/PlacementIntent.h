#pragma once

#include "Brushes/Core/IBrush.h"
#include "Domain/Position.h"
#include <cstdint>
#include <optional>
#include <vector>

namespace MapEditor::Services::Autoborder {

struct AutoborderExperimentalConfig;

enum class PlacementMode {
  Draw,
  Erase,
};

struct PlacementIntent {
  const MapEditor::Brushes::IBrush *brush = nullptr;
  MapEditor::Brushes::DrawContext context;
  PlacementMode mode = PlacementMode::Draw;
  std::vector<Domain::Position> positions;
  // Optional isolated stroke scope for CarpetBrush stack mode. When non-empty
  // during a stacked carpet draw, alignment only considers neighbors inside
  // stackScope so newly stacked carpets never merge with pre-existing carpets
  // on adjacent tiles. Ignored by other brush types and by erase intents.
  std::vector<Domain::Position> stackScope;
  const AutoborderExperimentalConfig *experimentalConfig = nullptr;
  uint32_t seed = 0;
  std::optional<Domain::Position> anchorPos;
  bool skipFeathering = false;
  bool skipStructureFilter = false;
  // When true, plan footprint draw/undraw only without neighbor expansion or
  // post-placement border/alignment rebuilds (used when autoBorder or
  // previewBorder is disabled).
  bool skipAutoborderRebuild = false;

  [[nodiscard]] bool isValid() const noexcept {
    return brush != nullptr && !positions.empty();
  }
};

} // namespace MapEditor::Services::Autoborder
