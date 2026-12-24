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
} // namespace MapEditor::Brushes

namespace MapEditor::Domain {
class ChunkedMap;
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class BrushSettingsService;
class ClientDataService;
namespace Autoborder {
class AutoborderEngine;
struct AutoborderExperimentalConfig;
} // namespace Autoborder
} // namespace MapEditor::Services

namespace MapEditor::Services::Map::Fill {

struct FillContext {
  const Domain::ChunkedMap *map = nullptr;
  ::MapEditor::Brushes::BrushRegistry *registry = nullptr;
  const BrushSettingsService *brushSettings = nullptr;
  const ClientDataService *clientData = nullptr;
  const Autoborder::AutoborderEngine *autoborderEngine = nullptr;
  const ::MapEditor::Brushes::IBrush *brush = nullptr;
  uint32_t seed = 1u;
  bool autoBorder = true;
  bool eraseMode = false;
  bool ignoreRoomWalls = false;
  uint16_t hoveredItemId = 0;
  const Autoborder::AutoborderExperimentalConfig *experimentalConfig = nullptr;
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
