#pragma once

#include "Brushes/Core/BrushId.h"
#include "Brushes/Data/WallNode.h"
#include "Brushes/Enums/BrushEnums.h"
#include <cstdint>
#include <optional>

namespace MapEditor::Domain {
class ChunkedMap;
class Item;
struct Position;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Brushes {

class BrushRegistry;
class WallBrush;

/**
 * Handles door lookup, archway pairing, door preview/validation, placement,
 * house door ID assignment, removal, and open/close toggling for WallBrush.
 */
class WallDoorHandler {
public:
  struct TileDoorToggleResult {
    bool sawDoor = false;
    bool toggled = false;
  };

  explicit WallDoorHandler(BrushRegistry &registry) noexcept;

  [[nodiscard]] std::optional<DoorNode>
  findDoorForItem(const WallBrush &brush, uint16_t itemId) const;
  [[nodiscard]] std::optional<DoorNode>
  selectDoorItem(const WallBrush &brush, WallAlign align, DoorType type,
                 bool open, bool preferLocked) const;
  [[nodiscard]] std::optional<DoorNode>
  selectArchwayDoor(const WallBrush &brush, WallAlign align,
                    const Domain::Position &pos,
                    const Domain::ChunkedMap *map) const;

  [[nodiscard]] std::optional<uint16_t>
  previewDoorItem(const WallBrush &brush, const Domain::Tile &tile,
                  DoorType type, bool open, bool preferLocked,
                  const Domain::ChunkedMap *map = nullptr) const;
  [[nodiscard]] bool canApplyDoor(const WallBrush &brush,
                                  const Domain::Tile &tile, DoorType type,
                                  bool open, bool preferLocked) const;
  bool applyDoor(const WallBrush &brush, Domain::ChunkedMap &map,
                 Domain::Tile &tile, DoorType type, bool open,
                 bool preferLocked, BrushId ownerBrushId = InvalidBrushId,
                 bool autoAssignDoorId = false) const;
  bool removeDoor(const WallBrush &brush, Domain::ChunkedMap &map,
                  Domain::Tile &tile,
                  const Domain::Item *preferredItem = nullptr) const;
  bool switchDoor(const WallBrush &brush, Domain::ChunkedMap &map,
                  Domain::Tile &tile, const Domain::Item *preferredItem,
                  bool preferLocked) const;
  [[nodiscard]] TileDoorToggleResult
  tryToggleAnyDoorOnTile(Domain::Tile &tile, bool preferLocked) const;

private:
  BrushRegistry &registry_;
};

} // namespace MapEditor::Brushes
