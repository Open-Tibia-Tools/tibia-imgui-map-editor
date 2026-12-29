#pragma once

namespace {

using BrushType = MapEditor::Brushes::BrushType;

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

MapEditor::Brushes::IBrush *
findBrush(MapEditor::Brushes::BrushRegistry &registry, std::string_view name,
          BrushType expectedType) {
  auto *brush = registry.getBrush(std::string(name));
  require(brush != nullptr, std::string(name).append(" brush missing"));
  require(brush->getType() == expectedType,
          std::string(name).append(" brush has unexpected type"));
  return brush;
}

std::vector<uint8_t>
snapshotTileData(const MapEditor::Domain::ChunkedMap &map,
                 const MapEditor::Domain::Position &pos) {
  std::vector<uint8_t> bytes;
  MapEditor::Domain::History::TileSnapshot::captureInto(map.getTile(pos), pos,
                                                        bytes);
  return bytes;
}

void requireMapsMatchInRegion(const MapEditor::Domain::ChunkedMap &expected,
                              const MapEditor::Domain::ChunkedMap &actual,
                              const MapEditor::Domain::Position &center,
                              int radius, std::string_view label) {
  for (int dy = -radius; dy <= radius; ++dy) {
    for (int dx = -radius; dx <= radius; ++dx) {
      const MapEditor::Domain::Position pos{center.x + dx, center.y + dy,
                                            center.z};
      const MapEditor::Domain::Tile *exp_tile = expected.getTile(pos);
      const MapEditor::Domain::Tile *act_tile = actual.getTile(pos);
      const bool same =
          (!exp_tile && !act_tile) ||
          (exp_tile != nullptr && act_tile != nullptr &&
           exp_tile->hasSameState(act_tile));
      if (same) {
        continue;
      }

      throw std::runtime_error(std::string(label)
                                   .append(" map mismatch at ")
                                   .append(std::to_string(pos.x))
                                   .append(",")
                                   .append(std::to_string(pos.y))
                                   .append(",")
                                   .append(std::to_string(pos.z)));
    }
  }
}

std::map<MapEditor::Domain::Position, std::vector<uint8_t>>
snapshotRegion(const MapEditor::Domain::ChunkedMap &map,
               const MapEditor::Domain::Position &center, int radius) {
  std::map<MapEditor::Domain::Position, std::vector<uint8_t>> snapshot;
  for (int dy = -radius; dy <= radius; ++dy) {
    for (int dx = -radius; dx <= radius; ++dx) {
      const MapEditor::Domain::Position pos{center.x + dx, center.y + dy,
                                            center.z};
      snapshot.emplace(pos, snapshotTileData(map, pos));
    }
  }
  return snapshot;
}

void requireRegionMatchesSnapshot(
    const MapEditor::Domain::ChunkedMap &map,
    const std::map<MapEditor::Domain::Position, std::vector<uint8_t>>
        &snapshot,
    std::string_view label) {
  for (const auto &[pos, expected] : snapshot) {
    if (snapshotTileData(map, pos) == expected) {
      continue;
    }

    throw std::runtime_error(std::string(label)
                                 .append(" history mismatch at ")
                                 .append(std::to_string(pos.x))
                                 .append(",")
                                 .append(std::to_string(pos.y))
                                 .append(",")
                                 .append(std::to_string(pos.z)));
  }
}

bool snapshotsEqual(
    const std::map<MapEditor::Domain::Position, std::vector<uint8_t>> &lhs,
    const std::map<MapEditor::Domain::Position, std::vector<uint8_t>> &rhs) {
  return lhs == rhs;
}

std::vector<MapEditor::Domain::Position> positionsFromDiffs(
    const MapEditor::Services::Autoborder::TileDiffList &diffs) {
  std::vector<MapEditor::Domain::Position> positions;
  positions.reserve(diffs.size());
  for (const auto &diff : diffs) {
    positions.push_back(diff.position);
  }
  std::sort(positions.begin(), positions.end());
  return positions;
}

void requireSamePositions(
    std::vector<MapEditor::Domain::Position> lhs,
    std::vector<MapEditor::Domain::Position> rhs, std::string_view label) {
  std::sort(lhs.begin(), lhs.end());
  std::sort(rhs.begin(), rhs.end());
  require(lhs == rhs, label);
}

MapEditor::Services::Autoborder::PlacementIntent makeIntent(
    const MapEditor::Brushes::IBrush *brush,
    MapEditor::Brushes::BrushRegistry &registry,
    MapEditor::Services::BrushSettingsService &settings,
    const MapEditor::Domain::Position &pos,
    MapEditor::Services::Autoborder::PlacementMode mode) {
  MapEditor::Services::Autoborder::PlacementIntent intent;
  intent.brush = brush;
  intent.mode = mode;
  intent.positions = {pos};
  intent.context.brushSettings = &settings;
  intent.context.brushRegistry = &registry;
  intent.context.ownerBrushId = registry.getBrushId(brush);
  return intent;
}

void requirePlannedDrawMatchesController(
    MapEditor::Domain::ChunkedMap &map,
    MapEditor::Brushes::BrushController &controller,
    MapEditor::Brushes::BrushRegistry &registry,
    MapEditor::Services::BrushSettingsService &settings,
    MapEditor::Brushes::IBrush *brush,
    const MapEditor::Domain::Position &pos, std::string_view label,
    std::vector<MapEditor::Domain::Position> *notifiedMutations = nullptr) {
  auto before = map.clone();
  auto intent = makeIntent(
      brush, registry, settings, pos,
      MapEditor::Services::Autoborder::PlacementMode::Draw);

  MapEditor::Services::Autoborder::AutoborderEngine engine;
  MapEditor::Services::Autoborder::AutoborderScratch scratch;
  require(engine.canPlan(intent),
          std::string(label).append(" planner unavailable"));
  MapEditor::Services::Autoborder::TileDiffList diffs;
  engine.planInto(*before, intent, scratch, diffs, false);
  require(!diffs.empty(), std::string(label).append(" produced no diffs"));

  auto expected = before->clone();
  auto expectedPositions = positionsFromDiffs(diffs);
  MapEditor::Services::Autoborder::applyTileDiffs(*expected, std::move(diffs));

  ::TestHarness::setTestBrush(controller, brush);
  if (notifiedMutations) {
    notifiedMutations->clear();
  }
  require(controller.applyBrush(pos),
          std::string(label).append(" controller draw failed"));
  requireMapsMatchInRegion(*expected, map, pos, 2, label);
  if (notifiedMutations) {
    requireSamePositions(*notifiedMutations, expectedPositions,
                         std::string(label).append(" notification mismatch"));
  }
}

void requirePlannedEraseMatchesController(
    MapEditor::Domain::ChunkedMap &map,
    MapEditor::Brushes::BrushController &controller,
    MapEditor::Brushes::BrushRegistry &registry,
    MapEditor::Services::BrushSettingsService &settings,
    MapEditor::Brushes::IBrush *brush,
    const MapEditor::Domain::Position &pos, std::string_view label,
    std::vector<MapEditor::Domain::Position> *notifiedMutations = nullptr) {
  auto before = map.clone();
  auto intent = makeIntent(
      brush, registry, settings, pos,
      MapEditor::Services::Autoborder::PlacementMode::Erase);

  MapEditor::Services::Autoborder::AutoborderEngine engine;
  MapEditor::Services::Autoborder::AutoborderScratch scratch;
  require(engine.canPlan(intent),
          std::string(label).append(" planner unavailable"));
  MapEditor::Services::Autoborder::TileDiffList diffs;
  engine.planInto(*before, intent, scratch, diffs, false);
  require(!diffs.empty(), std::string(label).append(" produced no erase diffs"));

  auto expected = before->clone();
  auto expectedPositions = positionsFromDiffs(diffs);
  MapEditor::Services::Autoborder::applyTileDiffs(*expected, std::move(diffs));

  ::TestHarness::setTestBrush(controller, brush);
  if (notifiedMutations) {
    notifiedMutations->clear();
  }
  require(controller.eraseBrush(pos),
          std::string(label).append(" controller erase failed"));
  requireMapsMatchInRegion(*expected, map, pos, 2, label);
  if (notifiedMutations) {
    requireSamePositions(*notifiedMutations, expectedPositions,
                         std::string(label).append(" notification mismatch"));
  }
}

std::vector<uint32_t> tileItemIds(const MapEditor::Domain::Tile *tile) {
  std::vector<uint32_t> ids;
  if (!tile) {
    return ids;
  }

  if (const auto *ground = tile->getGround()) {
    ids.push_back(ground->getServerId());
  }
  for (const auto &item : tile->getItems()) {
    if (item) {
      ids.push_back(item->getServerId());
    }
  }
  return ids;
}

size_t countOwnedItems(const MapEditor::Domain::Tile &tile,
                       const MapEditor::Brushes::IBrush &brush) {
  size_t count = 0;
  for (const auto &item : tile.getItems()) {
    if (item && brush.ownsItem(item.get())) {
      ++count;
    }
  }
  return count;
}

bool tileHasDoorForBrush(const MapEditor::Domain::Tile &tile,
                         const MapEditor::Brushes::WallBrush &wallBrush) {
  for (const auto &item : tile.getItems()) {
    if (item && wallBrush.findDoorForItem(item->getServerId()).has_value()) {
      return true;
    }
  }
  return false;
}

void requirePreviewMatchesControllerDraw(
    MapEditor::Domain::ChunkedMap &map,
    MapEditor::Brushes::BrushController &controller,
    MapEditor::Services::BrushSettingsService &settings,
    MapEditor::Brushes::IBrush *brush,
    const MapEditor::Domain::Position &pos, std::string_view label) {
  const auto *registry = controller.getBrushRegistry();
  MapEditor::Services::Preview::AutoborderBrushPreviewProvider provider(
      brush, &settings, &map, registry,
      registry ? registry->getClientDataService() : nullptr);
  provider.updateCursorPosition(pos);
  provider.prepare();

  std::map<MapEditor::Domain::Position, std::vector<uint32_t>> previewItems;
  for (const auto &tile : provider.getTiles()) {
    const MapEditor::Domain::Position absolute{
        pos.x + tile.relativePosition.x, pos.y + tile.relativePosition.y,
        static_cast<int16_t>(pos.z + tile.relativePosition.z)};
    auto &ids = previewItems[absolute];
    ids.reserve(tile.items.size());
    for (const auto &item : tile.items) {
      ids.push_back(item.itemId);
    }
  }
  require(!previewItems.empty(), std::string(label).append(" preview empty"));

  ::TestHarness::setTestBrush(controller, brush);
  require(controller.applyBrush(pos),
          std::string(label).append(" controller draw failed"));

  for (const auto &[previewPos, expectedIds] : previewItems) {
    require(tileItemIds(map.getTile(previewPos)) == expectedIds,
            std::string(label).append(" preview/commit item mismatch"));
  }
}

void requireUndoRedoRoundTrip(
    MapEditor::Domain::ChunkedMap &map,
    MapEditor::Domain::History::HistoryManager &history,
    MapEditor::Brushes::BrushController &controller,
    MapEditor::Brushes::IBrush *brush,
    const MapEditor::Domain::Position &pos, std::string_view label) {
  history.clear();
  const auto before = snapshotRegion(map, pos, 2);

  ::TestHarness::setTestBrush(controller, brush);
  require(controller.applyBrush(pos),
          std::string(label).append(" draw failed"));

  const auto after = snapshotRegion(map, pos, 2);
  require(history.canUndo(), std::string(label).append(" did not record undo"));
  require(!history.undo(&map).empty(),
          std::string(label).append(" undo failed"));
  requireRegionMatchesSnapshot(map, before,
                               std::string(label).append(" undo"));
  require(history.canRedo(), std::string(label).append(" did not record redo"));
  require(!history.redo(&map).empty(),
          std::string(label).append(" redo failed"));
  requireRegionMatchesSnapshot(map, after,
                               std::string(label).append(" redo"));
}

} // namespace
