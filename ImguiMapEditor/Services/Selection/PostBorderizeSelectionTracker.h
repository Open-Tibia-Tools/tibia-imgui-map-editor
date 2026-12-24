#pragma once

#include "Core/BrushId.h"
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace MapEditor::Brushes {
class BrushRegistry;
}

namespace MapEditor::Domain {
class Item;
struct Position;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Services::Selection {

class SelectionService;

enum class TrackedAlignedKind : uint8_t {
  None = 0,
  Wall = 1,
  Carpet = 2,
  Table = 3,
};

struct TrackedItemRef {
  const Domain::Item *ptr = nullptr;
  uint16_t server_id = 0;
  ::MapEditor::Brushes::BrushId owner_brush_id =
      ::MapEditor::Brushes::InvalidBrushId;
  TrackedAlignedKind aligned_kind = TrackedAlignedKind::None;
};

struct TrackedTileItems {
  std::vector<TrackedItemRef> non_borders;
  std::unordered_map<uint16_t, uint32_t> border_counts;
};

void recordTrackedItem(
    TrackedTileItems &tracked, const Domain::Item *item,
    const ::MapEditor::Brushes::BrushRegistry *registry);

void reselectTrackedTileItems(
    const Domain::Position &pos, const Domain::Tile &tile,
    TrackedTileItems &tracked, SelectionService &selection,
    const ::MapEditor::Brushes::BrushRegistry *registry);

} // namespace MapEditor::Services::Selection
