#pragma once

namespace {

using MapBrushType = MapEditor::Brushes::BrushType;
using PickMode = MapEditor::Brushes::BrushPickMode;
using EdgeType = MapEditor::Brushes::EdgeType;
using DoorType = MapEditor::Brushes::DoorType;
using TableAlign = MapEditor::Brushes::TableAlign;
using TileNeighbor = MapEditor::Brushes::TileNeighbor;
using WallAlign = MapEditor::Brushes::WallAlign;
using WallNeighbor = MapEditor::Brushes::WallNeighbor;

static_assert(static_cast<uint8_t>(EdgeType::N) == 1);
static_assert(static_cast<uint8_t>(EdgeType::E) == 2);
static_assert(static_cast<uint8_t>(EdgeType::S) == 3);
static_assert(static_cast<uint8_t>(EdgeType::W) == 4);
static_assert(static_cast<uint8_t>(EdgeType::CNW) == 5);
static_assert(static_cast<uint8_t>(EdgeType::CNE) == 6);
static_assert(static_cast<uint8_t>(EdgeType::CSW) == 7);
static_assert(static_cast<uint8_t>(EdgeType::CSE) == 8);
static_assert(static_cast<uint8_t>(EdgeType::DNW) == 9);
static_assert(static_cast<uint8_t>(EdgeType::DNE) == 10);
static_assert(static_cast<uint8_t>(EdgeType::DSE) == 11);
static_assert(static_cast<uint8_t>(EdgeType::DSW) == 12);
static_assert(static_cast<uint8_t>(TableAlign::North) == 0);
static_assert(static_cast<uint8_t>(TableAlign::South) == 1);
static_assert(static_cast<uint8_t>(TableAlign::East) == 2);
static_assert(static_cast<uint8_t>(TableAlign::West) == 3);
static_assert(static_cast<uint8_t>(TableAlign::Horizontal) == 4);
static_assert(static_cast<uint8_t>(TableAlign::Vertical) == 5);
static_assert(static_cast<uint8_t>(TableAlign::Alone) == 6);
static_assert(static_cast<uint8_t>(WallAlign::Pole) == 0);
static_assert(static_cast<uint8_t>(WallAlign::SouthEnd) == 1);
static_assert(static_cast<uint8_t>(WallAlign::EastEnd) == 2);
static_assert(static_cast<uint8_t>(WallAlign::NorthwestDiagonal) == 3);
static_assert(static_cast<uint8_t>(WallAlign::WestEnd) == 4);
static_assert(static_cast<uint8_t>(WallAlign::NortheastDiagonal) == 5);
static_assert(static_cast<uint8_t>(WallAlign::Horizontal) == 6);
static_assert(static_cast<uint8_t>(WallAlign::SouthT) == 7);
static_assert(static_cast<uint8_t>(WallAlign::NorthEnd) == 8);
static_assert(static_cast<uint8_t>(WallAlign::Vertical) == 9);
static_assert(static_cast<uint8_t>(WallAlign::SouthwestDiagonal) == 10);
static_assert(static_cast<uint8_t>(WallAlign::EastT) == 11);
static_assert(static_cast<uint8_t>(WallAlign::SoutheastDiagonal) == 12);
static_assert(static_cast<uint8_t>(WallAlign::WestT) == 13);
static_assert(static_cast<uint8_t>(WallAlign::NorthT) == 14);
static_assert(static_cast<uint8_t>(WallAlign::Intersection) == 15);

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

MapEditor::Brushes::IBrush *
findBrushByType(MapEditor::Brushes::BrushRegistry &registry,
                MapBrushType type) {
  for (auto *brush : registry.getAllBrushes()) {
    if (brush && brush->getType() == type) {
      return brush;
    }
  }
  return nullptr;
}

MapEditor::Brushes::IBrush *
findBrush(MapEditor::Brushes::BrushRegistry &registry, std::string_view preferred,
          MapBrushType fallbackType) {
  if (auto *brush = registry.getBrush(std::string(preferred))) {
    return brush;
  }
  return findBrushByType(registry, fallbackType);
}

bool tileContainsItemId(const MapEditor::Domain::Tile &tile, uint16_t itemId) {
  if (tile.hasGround() && tile.getGround()->getServerId() == itemId) {
    return true;
  }

  for (const auto &item : tile.getItems()) {
    if (item && item->getServerId() == itemId) {
      return true;
    }
  }

  return false;
}

size_t countItemId(const MapEditor::Domain::Tile &tile, uint16_t itemId) {
  size_t count = tile.hasGround() && tile.getGround()->getServerId() == itemId
                     ? 1
                     : 0;
  for (const auto &item : tile.getItems()) {
    if (item && item->getServerId() == itemId) {
      ++count;
    }
  }
  return count;
}

MapEditor::Brushes::GroundBrush *
findGroundBrush(MapEditor::Brushes::BrushRegistry &registry,
                std::string_view name) {
  auto *brush = registry.getBrush(std::string(name));
  return dynamic_cast<MapEditor::Brushes::GroundBrush *>(brush);
}

void paintGround(MapEditor::Domain::ChunkedMap &map,
                 MapEditor::Brushes::BrushRegistry &registry,
                 MapEditor::Brushes::GroundBrush &brush,
                 const MapEditor::Domain::Position &pos) {
  MapEditor::Brushes::DrawContext ctx;
  ctx.brushRegistry = &registry;
  ctx.ownerBrushId = registry.getBrushId(&brush);
  brush.draw(map, map.getOrCreateTile(pos), ctx);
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

std::optional<size_t>
findFirstOwnedItemIndex(const MapEditor::Domain::Tile &tile,
                        const MapEditor::Brushes::IBrush &brush) {
  for (size_t index = 0; index < tile.getItemCount(); ++index) {
    if (brush.ownsItem(tile.getItem(index))) {
      return index;
    }
  }
  return std::nullopt;
}

size_t countTiles(const MapEditor::Domain::ChunkedMap &map) {
  size_t count = 0;
  map.forEachTile([&count](const MapEditor::Domain::Tile *) { ++count; });
  return count;
}

std::optional<MapEditor::Domain::Position>
findTileWithItemsNear(const MapEditor::Domain::ChunkedMap &map,
                      const MapEditor::Domain::Position &center, int radius) {
  for (int dy = -radius; dy <= radius; ++dy) {
    for (int dx = -radius; dx <= radius; ++dx) {
      const MapEditor::Domain::Position pos{center.x + dx, center.y + dy,
                                            center.z};
      const auto *tile = map.getTile(pos);
      if (tile && (tile->hasGround() || tile->getItemCount() > 0)) {
        return pos;
      }
    }
  }
  return std::nullopt;
}

void clearTileBrushOwnership(MapEditor::Domain::Tile &tile) {
  if (auto *ground = tile.getGround()) {
    ground->setOwnerBrushId(MapEditor::Brushes::InvalidBrushId);
  }
  for (const auto &item : tile.getItems()) {
    if (item) {
      item->setOwnerBrushId(MapEditor::Brushes::InvalidBrushId);
    }
  }

  tile.setGroundBrushId(MapEditor::Brushes::InvalidBrushId);
  tile.setOptionalBorderBrushId(MapEditor::Brushes::InvalidBrushId);
  tile.setSpawnBrushId(MapEditor::Brushes::InvalidBrushId);
  tile.setCreatureBrushId(MapEditor::Brushes::InvalidBrushId);
  tile.setHouseBrushId(MapEditor::Brushes::InvalidBrushId);
  tile.setHouseExitBrushId(MapEditor::Brushes::InvalidBrushId);
  tile.setWaypointBrushId(MapEditor::Brushes::InvalidBrushId);
  tile.setZoneBrushId(MapEditor::Domain::TileFlag::ProtectionZone,
                      MapEditor::Brushes::InvalidBrushId);
  tile.setZoneBrushId(MapEditor::Domain::TileFlag::NoPvp,
                      MapEditor::Brushes::InvalidBrushId);
  tile.setZoneBrushId(MapEditor::Domain::TileFlag::NoLogout,
                      MapEditor::Brushes::InvalidBrushId);
  tile.setZoneBrushId(MapEditor::Domain::TileFlag::PvpZone,
                      MapEditor::Brushes::InvalidBrushId);
  tile.setZoneBrushId(MapEditor::Domain::TileFlag::Refresh,
                      MapEditor::Brushes::InvalidBrushId);
}

std::optional<std::pair<uint16_t, uint16_t>>
findWallVariantPair(const MapEditor::Brushes::WallBrush &wallBrush) {
  constexpr std::array<WallAlign, 17> alignments{
      WallAlign::Pole,
      WallAlign::SouthEnd,
      WallAlign::EastEnd,
      WallAlign::NorthwestDiagonal,
      WallAlign::WestEnd,
      WallAlign::NortheastDiagonal,
      WallAlign::Horizontal,
      WallAlign::SouthT,
      WallAlign::NorthEnd,
      WallAlign::Vertical,
      WallAlign::SouthwestDiagonal,
      WallAlign::EastT,
      WallAlign::SoutheastDiagonal,
      WallAlign::WestT,
      WallAlign::NorthT,
      WallAlign::Intersection,
      WallAlign::Untouchable,
  };

  for (const auto alignment : alignments) {
    const auto itemId = wallBrush.getWallItemForAlign(alignment);
    if (itemId == 0) {
      continue;
    }

    if (const auto nextItemId = wallBrush.findNextWallVariant(itemId)) {
      return std::pair<uint16_t, uint16_t>{itemId, *nextItemId};
    }
  }

  return std::nullopt;
}

void writeTextFile(const fs::path &path, std::string_view content) {
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  if (!output) {
    throw std::runtime_error("failed to create " + path.string());
  }
  output.write(content.data(), static_cast<std::streamsize>(content.size()));
}

void requireBorderSelectionUsesScopedSeed() {
  MapEditor::Brushes::BorderBlock block;
  block.addItem(EdgeType::N, 61000, 1);
  block.addItem(EdgeType::N, 61001, 1);

  for (uint32_t seed = 1; seed <= 64; ++seed) {
    std::mt19937 rng1(seed);
    uint32_t first = block.getRandomItem(EdgeType::N, rng1);

    std::mt19937 rng2(seed);
    uint32_t second = block.getRandomItem(EdgeType::N, rng2);

    require(first == second,
            "border item selection ignored scoped deterministic seed");
  }
}

} // namespace
