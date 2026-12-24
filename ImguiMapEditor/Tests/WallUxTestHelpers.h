#pragma once

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/Tile.h"
#include <algorithm>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace WallUxTests {

using namespace MapEditor;
using namespace MapEditor::Brushes;
using namespace MapEditor::Domain;
using MapEditor::Domain::History::HistoryManager;

inline void require(bool cond, std::string_view msg) {
  if (!cond) {
    throw std::runtime_error(std::string(msg));
  }
}

inline std::unique_ptr<Item> makeOwned(const BrushRegistry &reg,
                                       const IBrush &b, uint16_t sid) {
  auto it = std::make_unique<Item>(sid);
  it->setOwnerBrushId(reg.getBrushId(&b));
  return it;
}

inline bool hasId(const Tile *t, uint16_t sid) {
  if (!t) {
    return false;
  }
  for (const auto &it : t->getItems()) {
    if (it && it->getServerId() == sid) {
      return true;
    }
  }
  return false;
}

inline const Item *findItemById(const Tile *t, uint16_t sid) {
  if (!t) {
    return nullptr;
  }
  for (const auto &it : t->getItems()) {
    if (it && it->getServerId() == sid) {
      return it.get();
    }
  }
  return nullptr;
}

inline bool containsPos(const std::vector<Position> &vec, const Position &p) {
  return std::find(vec.begin(), vec.end(), p) != vec.end();
}

inline DoorNode makeDoor(WallAlign align, DoorType type, uint32_t id, bool open,
                         bool locked = false) {
  DoorNode d;
  d.alignment = align;
  d.type = type;
  d.items.push_back(id);
  d.isOpen = open;
  d.isLocked = locked;
  return d;
}

inline std::unique_ptr<WallBrush> makeFullWall(std::string name, uint16_t base,
                                               BrushRegistry &reg,
                                               bool withDoors = true) {
  auto wb = std::make_unique<WallBrush>(std::move(name), base, reg);
  for (size_t i = 0; i < WallBrush::kWallAlignCount; ++i) {
    const auto align = static_cast<WallAlign>(i);
    if (align == WallAlign::Untouchable) {
      continue;
    }
    wb->addWallItem(align, static_cast<uint16_t>(base + i), 10);
  }
  if (withDoors) {
    const uint16_t db = static_cast<uint16_t>(base + 50);
    wb->addDoorItem(WallAlign::Horizontal,
                    makeDoor(WallAlign::Horizontal, DoorType::Normal, db + 0,
                             false, false));
    wb->addDoorItem(WallAlign::Horizontal,
                    makeDoor(WallAlign::Horizontal, DoorType::Normal, db + 1,
                             true, false));
    wb->addDoorItem(WallAlign::Horizontal,
                    makeDoor(WallAlign::Horizontal, DoorType::Normal, db + 2,
                             false, true));
    wb->addDoorItem(WallAlign::Vertical,
                    makeDoor(WallAlign::Vertical, DoorType::Normal, db + 3,
                             false, false));
    wb->addDoorItem(WallAlign::Vertical,
                    makeDoor(WallAlign::Vertical, DoorType::Normal, db + 4,
                             true, false));
    wb->addDoorItem(WallAlign::Horizontal,
                    makeDoor(WallAlign::Horizontal, DoorType::Window, db + 5,
                             false, false));
    wb->addDoorItem(WallAlign::Horizontal,
                    makeDoor(WallAlign::Horizontal, DoorType::HatchWindow,
                             db + 6, false, false));
    wb->addDoorItem(WallAlign::Horizontal,
                    makeDoor(WallAlign::Horizontal, DoorType::Archway, db + 7,
                             false, false));
    wb->addDoorItem(WallAlign::Horizontal,
                    makeDoor(WallAlign::Horizontal, DoorType::Archway, db + 8,
                             false, false));
  }
  return wb;
}

inline void buildRoom(ChunkedMap &map, const BrushRegistry &reg,
                      const WallBrush &wb, int32_t x0, int32_t y0, int32_t x1,
                      int32_t y1, int16_t z = 7) {
  for (int32_t y = y0; y <= y1; ++y) {
    for (int32_t x = x0; x <= x1; ++x) {
      if (x == x0 || x == x1 || y == y0 || y == y1) {
        map.getOrCreateTile({x, y, z})->addItemDirect(
            makeOwned(reg, wb, wb.getPreviewItemId()));
      }
    }
  }
  for (int32_t y = y0; y <= y1; ++y) {
    for (int32_t x = x0; x <= x1; ++x) {
      if (x == x0 || x == x1 || y == y0 || y == y1) {
        wb.rebuildTile(map, {x, y, z});
      }
    }
  }
}

inline bool hasAnyWallOfBrush(const Tile *t, const WallBrush &wb,
                              const BrushRegistry &reg) {
  if (!t) {
    return false;
  }
  for (const auto &it : t->getItems()) {
    if (it && WallBrush::resolveWallBrushForItem(*it, reg) == &wb) {
      return true;
    }
  }
  return false;
}

inline size_t countWallsOfBrush(const Tile *t, const WallBrush &wb,
                                const BrushRegistry &reg) {
  if (!t) {
    return 0;
  }
  size_t n = 0;
  for (const auto &it : t->getItems()) {
    if (it && WallBrush::resolveWallBrushForItem(*it, reg) == &wb) {
      ++n;
    }
  }
  return n;
}

} // namespace WallUxTests
