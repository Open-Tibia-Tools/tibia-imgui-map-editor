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
  const AutoborderExperimentalConfig *experimentalConfig = nullptr;
  uint32_t seed = 0;
  std::optional<Domain::Position> anchorPos;
  bool skipFeathering = false;
  bool skipStructureFilter = false;

  [[nodiscard]] bool isValid() const noexcept {
    return brush != nullptr && !positions.empty();
  }
};

} // namespace MapEditor::Services::Autoborder
