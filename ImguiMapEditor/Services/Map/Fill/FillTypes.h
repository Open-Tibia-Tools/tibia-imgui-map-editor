#pragma once

#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Services/Autoborder/TileDiff.h"
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace MapEditor::Brushes {
class BrushRegistry;
class IBrush;
class IBrushSettings;
struct AutoborderExperimentalConfig;
} // namespace MapEditor::Brushes

namespace MapEditor::Domain {
class ChunkedMap;
class IClientDataProvider;
} // namespace MapEditor::Domain

namespace MapEditor::Services {
namespace Autoborder {
class AutoborderEngine;
} // namespace Autoborder
} // namespace MapEditor::Services

namespace MapEditor::Services::Map::Fill {

struct FillContext {
  const Domain::ChunkedMap *map = nullptr;
  ::MapEditor::Brushes::BrushRegistry *registry = nullptr;
  const ::MapEditor::Brushes::IBrushSettings *brushSettings = nullptr;
  const Domain::IClientDataProvider *clientData = nullptr;
  const Autoborder::AutoborderEngine *autoborderEngine = nullptr;
  const ::MapEditor::Brushes::IBrush *brush = nullptr;
  uint32_t seed = 1u;
  bool autoBorder = true;
  bool eraseMode = false;
  bool ignoreRoomWalls = false;
  uint16_t hoveredItemId = 0;
  const ::MapEditor::Brushes::AutoborderExperimentalConfig *experimentalConfig =
      nullptr;
};

struct FillPlan {
  bool valid = false;
  bool capped = false;
  bool selectionMasked = false;
  bool eraseMode = false;
  bool superErase = false;
  std::vector<Domain::Position> affectedPositions;
  Autoborder::TileDiffList diffs;
  std::string targetBrushName;
  std::string capWarning;
};

struct FillApplyResult {
  bool applied = false;
  bool capped = false;
  size_t affectedTiles = 0;
  std::vector<Domain::Position> changedPositions;
};

} // namespace MapEditor::Services::Map::Fill
