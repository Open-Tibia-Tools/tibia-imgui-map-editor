#pragma once

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushId.h"
#include "Brushes/Core/IBrush.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Services/Autoborder/AutoborderEngine.h"
#include "Services/Autoborder/AutoborderScratch.h"
#include "Services/Autoborder/PlacementIntent.h"
#include "Services/BrushSettingsService.h"
#include "Services/ClientDataService.h"
#include "Services/Preview/AutoborderBrushPreviewProvider.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace MapEditor::Tests::AlignedFixtures {

inline void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

inline Domain::ItemDefinition makeDef(
    uint16_t id, Domain::ItemGroup group = Domain::ItemGroup::None,
    bool onBottom = false, int8_t topOrder = 0) {
  Domain::ItemDefinition def;
  def.server_id = id;
  def.client_id = id;
  def.group = group;
  if (onBottom) {
    def.flags = Domain::ItemFlag::AlwaysOnBottom;
    def.always_on_top_order = topOrder;
  }
  return def;
}

inline Domain::ItemDefinition makeDefFlags(uint16_t id, Domain::ItemGroup group,
                                           Domain::ItemFlag flags,
                                           int8_t topOrder = 0) {
  Domain::ItemDefinition def;
  def.server_id = id;
  def.client_id = id;
  def.group = group;
  def.flags = flags;
  def.always_on_top_order = topOrder;
  return def;
}

inline std::unique_ptr<Domain::Item>
makeTyped(const Services::ClientDataService &cd, uint16_t sid,
          Brushes::BrushId owner = Brushes::InvalidBrushId) {
  auto item = std::make_unique<Domain::Item>(sid);
  if (const auto *type = cd.getItemTypeByServerId(sid)) {
    item->setType(type);
    item->setClientId(type->client_id);
  }
  item->setOwnerBrushId(owner);
  return item;
}

inline std::unique_ptr<Domain::Item> makeOwned(Brushes::BrushRegistry &reg,
                                               const Brushes::IBrush &brush,
                                               uint16_t sid) {
  auto item = std::make_unique<Domain::Item>(sid);
  item->setOwnerBrushId(reg.getBrushId(&brush));
  return item;
}

inline std::vector<uint16_t> tileItemIds(const Domain::Tile *tile) {
  std::vector<uint16_t> ids;
  if (!tile) {
    return ids;
  }
  ids.reserve(tile->getItemCount());
  for (const auto &item : tile->getItems()) {
    if (item) {
      ids.push_back(static_cast<uint16_t>(item->getServerId()));
    }
  }
  return ids;
}

inline uint16_t getFirstItemId(const Domain::ChunkedMap &map,
                               const Domain::Position &pos) {
  const auto *tile = map.getTile(pos);
  if (!tile || tile->getItemCount() == 0) {
    return 0;
  }
  return static_cast<uint16_t>(tile->getItem(0)->getServerId());
}

inline Domain::Chunk *getMutableChunk(Domain::ChunkedMap &map,
                                      const Domain::Position &pos) {
  std::vector<Domain::Chunk *> chunks;
  map.getVisibleChunks(pos.x, pos.y, pos.x, pos.y, pos.z, chunks);
  return chunks.empty() ? nullptr : chunks.front();
}

inline std::unique_ptr<Brushes::TableBrush>
makeFullTableBrush(Brushes::BrushRegistry &reg, const std::string &name,
                   uint16_t baseId) {
  auto brush = std::make_unique<Brushes::TableBrush>(name, 0, reg);
  brush->addAlignedItem(Brushes::TableAlign::Alone,
                        static_cast<uint16_t>(baseId + 0), 10);
  brush->addAlignedItem(Brushes::TableAlign::North,
                        static_cast<uint16_t>(baseId + 1), 10);
  brush->addAlignedItem(Brushes::TableAlign::South,
                        static_cast<uint16_t>(baseId + 2), 10);
  brush->addAlignedItem(Brushes::TableAlign::East,
                        static_cast<uint16_t>(baseId + 3), 10);
  brush->addAlignedItem(Brushes::TableAlign::West,
                        static_cast<uint16_t>(baseId + 4), 10);
  brush->addAlignedItem(Brushes::TableAlign::Horizontal,
                        static_cast<uint16_t>(baseId + 5), 10);
  brush->addAlignedItem(Brushes::TableAlign::Vertical,
                        static_cast<uint16_t>(baseId + 6), 10);
  return brush;
}

inline std::unique_ptr<Brushes::CarpetBrush>
makeFullCarpetBrush(Brushes::BrushRegistry &reg, const std::string &name,
                    uint16_t baseId) {
  auto brush = std::make_unique<Brushes::CarpetBrush>(name, baseId, reg);
  static constexpr std::array<Brushes::EdgeType, 9> kEdges{
      Brushes::EdgeType::Center, Brushes::EdgeType::N,
      Brushes::EdgeType::E,      Brushes::EdgeType::S,
      Brushes::EdgeType::W,      Brushes::EdgeType::CNW,
      Brushes::EdgeType::CNE,    Brushes::EdgeType::CSW,
      Brushes::EdgeType::CSE,
  };
  for (uint16_t i = 0; i < 9; ++i) {
    brush->addAlignedItem(kEdges[i], static_cast<uint16_t>(baseId + i), 10);
  }
  return brush;
}

inline std::unique_ptr<Brushes::CarpetBrush>
make1098CarpetBrush(Brushes::BrushRegistry &reg, const std::string &name,
                    uint16_t cseId) {
  auto brush = std::make_unique<Brushes::CarpetBrush>(
      name, static_cast<uint32_t>(cseId + 4), reg);
  static constexpr std::array<Brushes::EdgeType, 9> kEdges{
      Brushes::EdgeType::CSE,    Brushes::EdgeType::S,
      Brushes::EdgeType::CSW,    Brushes::EdgeType::E,
      Brushes::EdgeType::Center, Brushes::EdgeType::W,
      Brushes::EdgeType::CNE,    Brushes::EdgeType::N,
      Brushes::EdgeType::CNW,
  };
  for (uint16_t i = 0; i < 9; ++i) {
    brush->addAlignedItem(kEdges[i], static_cast<uint16_t>(cseId + i), 10);
  }
  return brush;
}

inline void registerBasicWall(Brushes::WallBrush &wall,
                              uint16_t baseId = 1000) {
  wall.addWallItem(Brushes::WallAlign::Pole,
                   static_cast<uint16_t>(baseId + 0), 10);
  wall.addWallItem(Brushes::WallAlign::Horizontal,
                   static_cast<uint16_t>(baseId + 1), 10);
  wall.addWallItem(Brushes::WallAlign::Vertical,
                   static_cast<uint16_t>(baseId + 2), 10);
  wall.addWallItem(Brushes::WallAlign::NorthwestDiagonal,
                   static_cast<uint16_t>(baseId + 3), 10);
  wall.addWallItem(Brushes::WallAlign::NortheastDiagonal,
                   static_cast<uint16_t>(baseId + 4), 10);
  wall.addWallItem(Brushes::WallAlign::SouthwestDiagonal,
                   static_cast<uint16_t>(baseId + 5), 10);
  wall.addWallItem(Brushes::WallAlign::SoutheastDiagonal,
                   static_cast<uint16_t>(baseId + 6), 10);
}

inline Domain::ChunkedMap
makeGroundMap(const Services::ClientDataService *cd, uint16_t groundId,
              uint16_t width = 32, uint16_t height = 32, int32_t minCoord = 0,
              int32_t maxCoord = 29, int16_t z = 7) {
  Domain::ChunkedMap map;
  map.createNew(width, height, 1098);
  const auto *groundType = cd ? cd->getItemTypeByServerId(groundId) : nullptr;
  for (int32_t y = minCoord; y <= maxCoord; ++y) {
    for (int32_t x = minCoord; x <= maxCoord; ++x) {
      map.getOrCreateTile({x, y, z})->emplaceGround(groundId, groundType);
    }
  }
  return map;
}

inline std::vector<Domain::Position> make3x3Positions(int32_t ox, int32_t oy,
                                                      int16_t z = 7) {
  std::vector<Domain::Position> pts;
  pts.reserve(9);
  for (int32_t dy = 0; dy <= 2; ++dy) {
    for (int32_t dx = 0; dx <= 2; ++dx) {
      pts.emplace_back(ox + dx, oy + dy, z);
    }
  }
  return pts;
}

inline std::map<Domain::Position, std::vector<uint32_t>> captureAbsPreview(
    Services::Preview::AutoborderBrushPreviewProvider &prov,
    const Domain::Position &anchor) {
  prov.prepare();
  std::map<Domain::Position, std::vector<uint32_t>> out;
  for (const auto &pt : prov.getTiles()) {
    const Domain::Position abs{
        anchor.x + pt.relativePosition.x, anchor.y + pt.relativePosition.y,
        static_cast<int16_t>(anchor.z + pt.relativePosition.z)};
    auto &ids = out[abs];
    for (const auto &item : pt.items) {
      ids.push_back(item.itemId);
    }
  }
  return out;
}

inline void requirePreviewEqLive(
    const Domain::ChunkedMap &map,
    const std::map<Domain::Position, std::vector<uint32_t>> &predicted,
    std::string_view message) {
  for (const auto &[pos, expected] : predicted) {
    const auto *live = map.getTile(pos);
    require(live != nullptr, message);
    std::vector<uint32_t> actual;
    if (const auto *ground = live->getGround()) {
      actual.push_back(ground->getServerId());
    }
    for (const auto &item : live->getItems()) {
      if (item) {
        actual.push_back(item->getServerId());
      }
    }
    require(actual == expected, message);
  }
}

inline const Services::Preview::PreviewTileData *
findPreviewRel(const std::vector<Services::Preview::PreviewTileData> &tiles,
               const Domain::Position &rel) {
  const auto it = std::find_if(
      tiles.begin(), tiles.end(),
      [&rel](const auto &pt) { return pt.relativePosition == rel; });
  return it != tiles.end() ? &(*it) : nullptr;
}

inline void applyPlanned(
    Services::Autoborder::AutoborderEngine &engine, Domain::ChunkedMap &map,
    const Brushes::BrushRegistry &reg, const Services::ClientDataService *cd,
    const Services::BrushSettingsService *settings,
    const Brushes::IBrush *brush, Services::Autoborder::PlacementMode mode,
    std::vector<Domain::Position> positions, uint32_t modifiers = 0,
    uint32_t seed = 0) {
  Services::Autoborder::PlacementIntent intent;
  intent.brush = brush;
  intent.mode = mode;
  intent.positions = std::move(positions);
  intent.seed = seed;
  intent.context = {
      .modifiers = modifiers,
      .brushSettings = settings,
      .clientData = cd,
      .brushRegistry = &reg,
      .ownerBrushId = reg.getBrushId(brush),
  };
  Services::Autoborder::AutoborderScratch scratch;
  Services::Autoborder::TileDiffList diffs;
  engine.planInto(map, intent, scratch, diffs, false);
  Services::Autoborder::applyTileDiffs(map, std::move(diffs));
}

} // namespace MapEditor::Tests::AlignedFixtures
