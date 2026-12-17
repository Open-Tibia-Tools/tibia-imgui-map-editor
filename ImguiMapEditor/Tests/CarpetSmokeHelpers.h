#pragma once

namespace {

using MapEditor::Brushes::CarpetBrush;
using MapEditor::Brushes::EdgeType;
using MapEditor::Brushes::TileNeighbor;
using MapEditor::Domain::History::TileSnapshot;

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

MapEditor::Brushes::IBrush *
findBrush(MapEditor::Brushes::BrushRegistry &registry, std::string_view name,
          MapEditor::Brushes::BrushType expected) {
  auto *brush = registry.getBrush(std::string(name));
  require(brush != nullptr, std::string(name).append(" brush missing"));
  require(brush->getType() == expected,
          std::string(name).append(" brush has unexpected type"));
  return brush;
}

std::unique_ptr<MapEditor::Domain::Item>
makeOwnedItem(MapEditor::Brushes::BrushRegistry &registry,
              const MapEditor::Brushes::IBrush &brush, uint16_t itemId) {
  auto item = std::make_unique<MapEditor::Domain::Item>(itemId);
  item->setOwnerBrushId(registry.getBrushId(&brush));
  return item;
}

std::vector<uint16_t> tileItemIds(const MapEditor::Domain::Tile *tile) {
  std::vector<uint16_t> ids;
  if (!tile) {
    return ids;
  }
  for (const auto &item : tile->getItems()) {
    if (item) {
      ids.push_back(item->getServerId());
    }
  }
  return ids;
}

void placeCarpetItem(MapEditor::Domain::Tile &tile,
                     MapEditor::Brushes::BrushRegistry &registry,
                     const CarpetBrush &brush, uint16_t itemId) {
  tile.addItemDirect(makeOwnedItem(registry, brush, itemId));
}

// ─────────────────────────────────────────────────────────────────────────
// Section 1: lookup table parity (RME Python translator cross-check)
// ─────────────────────────────────────────────────────────────────────────

/**
 * Compute the expected carpet alignment for a given 8-bit neighbour
 * bitmask by translating RME's `carpet_brush_arrays.cpp::carpet_type_table`
 * verbatim. This is the single source of truth used by the Python
 * generator, so the C++ lookup table and the smoke test must all agree.
 */
uint32_t expectedRmeCarpetType(uint8_t mask) {
  constexpr uint8_t NW = 1, N = 2, NE = 4, W = 8, E = 16, SW = 32, S = 64,
                    SE = 128;
  constexpr uint32_t NORTH_HORIZONTAL = 1, EAST_HORIZONTAL = 2,
                     SOUTH_HORIZONTAL = 3, WEST_HORIZONTAL = 4,
                     NORTHWEST_CORNER = 5, NORTHEAST_CORNER = 6,
                     SOUTHWEST_CORNER = 7, SOUTHEAST_CORNER = 8,
                     NORTHWEST_DIAGONAL = 9, NORTHEAST_DIAGONAL = 10,
                     SOUTHEAST_DIAGONAL = 11, SOUTHWEST_DIAGONAL = 12,
                     CARPET_CENTER = 13;

  const bool nw = mask & NW, n = mask & N, ne = mask & NE;
  const bool w = mask & W, e = mask & E;
  const bool sw = mask & SW, s = mask & S, se = mask & SE;

  if (n && s && e && w) {
    const int missing = (!nw) + (!ne) + (!sw) + (!se);
    if (missing == 1) {
      if (!nw) return SOUTHEAST_DIAGONAL;
      if (!ne) return SOUTHWEST_DIAGONAL;
      if (!sw) return NORTHEAST_DIAGONAL;
      return NORTHWEST_DIAGONAL;
    }
    return CARPET_CENTER;
  }
  if (n && s && w) {
    if (sw && nw) return WEST_HORIZONTAL;
    if (sw) return SOUTHWEST_CORNER;
    if (nw) return NORTHWEST_CORNER;
    return WEST_HORIZONTAL;
  }
  if (n && s && e) {
    return EAST_HORIZONTAL;
  }
  if (n && w && e) {
    return sw ? NORTHWEST_CORNER : NORTH_HORIZONTAL;
  }
  if (s && w && e) {
    return SOUTH_HORIZONTAL;
  }
  if (n && w) return NORTHWEST_CORNER;
  if (n && e) return NORTHEAST_CORNER;
  if (s && w) return SOUTHWEST_CORNER;
  if (s && e) return SOUTHEAST_CORNER;
  if (n && s) {
    if (nw && sw) return WEST_HORIZONTAL;
    if (nw) return NORTHWEST_CORNER;
    if (sw) return SOUTHWEST_CORNER;
    if (ne) return NORTHEAST_CORNER;
    if (se) return SOUTHEAST_CORNER;
    return CARPET_CENTER;
  }
  if (w && e) {
    if (sw && e && w) return SOUTHWEST_CORNER;
    const bool nSide = nw || ne;
    const bool sSide = sw || se;
    if (nSide && sSide) return CARPET_CENTER;
    if (nSide) return NORTH_HORIZONTAL;
    if (sSide) return SOUTH_HORIZONTAL;
    return CARPET_CENTER;
  }
  if (n) {
    if (nw) return NORTHWEST_CORNER;
    if (ne) return NORTHEAST_CORNER;
    if (sw) return SOUTHWEST_CORNER;
    if (se) return SOUTHEAST_CORNER;
    return CARPET_CENTER;
  }
  if (s) {
    if (sw) return SOUTHWEST_CORNER;
    if (se) return SOUTHEAST_CORNER;
    if (nw) return NORTHWEST_CORNER;
    if (ne) return NORTHEAST_CORNER;
    return SOUTHWEST_CORNER;
  }
  if (w) {
    if (nw) return WEST_HORIZONTAL;
    if (sw) return SOUTHWEST_CORNER;
    if (se) return SOUTH_HORIZONTAL;
    return CARPET_CENTER;
  }
  if (e) {
    if (nw) return NORTHEAST_CORNER;
    if (ne) return NORTHEAST_CORNER;
    if (se) return SOUTH_HORIZONTAL;
    return CARPET_CENTER;
  }
  if (nw && ne) return NORTH_HORIZONTAL;
  if (sw && se) return SOUTH_HORIZONTAL;
  if (nw && sw) return WEST_HORIZONTAL;
  if (ne && se) return EAST_HORIZONTAL;
  if (ne) return NORTHEAST_CORNER;
  if (se) return SOUTHEAST_CORNER;
  if (sw) return SOUTHWEST_CORNER;
  return CARPET_CENTER;
}

void requireLookupParity() {
  MapEditor::Services::Brushes::CarpetLookupService lookup;

  for (int mask = 0; mask < 256; ++mask) {
    const uint8_t byteMask = static_cast<uint8_t>(mask);
    const auto expected = expectedRmeCarpetType(byteMask);
    const auto actual = lookup.getCarpetTypes(
        static_cast<TileNeighbor>(byteMask));
    if (expected != actual) {
      throw std::runtime_error(
          "carpet lookup parity mismatch at mask=" + std::to_string(mask) +
          " expected=0x" + std::to_string(expected) + " actual=0x" +
          std::to_string(actual));
    }
  }
}

// ─────────────────────────────────────────────────────────────────────────
// Section 2: paint a tile with a single centre item via the brush API
// ─────────────────────────────────────────────────────────────────────────

void requireSingleCarpetItem(MapEditor::Domain::ChunkedMap &map,
                             MapEditor::Brushes::BrushRegistry &registry,
                             CarpetBrush &brush,
                             const MapEditor::Domain::Position &pos,
                             std::string_view label) {
  auto *tile = map.getOrCreateTile(pos);
  require(tile != nullptr, std::string(label).append(" tile missing"));
  // Clear any pre-existing owned items so the assertion below is meaningful.
  tile->removeItemsIf([&brush](const MapEditor::Domain::Item *item) {
    return brush.ownsItem(item);
  });
  require(tileItemIds(tile).empty(),
          std::string(label).append(" tile should start empty"));
  MapEditor::Brushes::DrawContext ctx;
  ctx.brushRegistry = &registry;
  ctx.ownerBrushId = registry.getBrushId(&brush);
  brush.draw(map, tile, ctx);
  require(tile->getItemCount() == 1,
          std::string(label).append(" single carpet paint did not yield one item"));
  require(brush.ownsItem(tile->getItem(0)),
          std::string(label).append(" painted item is not owned by the brush"));
}

// ─────────────────────────────────────────────────────────────────────────
// Section 3: per-neighbour alignment sweep on an empty map
// ─────────────────────────────────────────────────────────────────────────

void requireNeighbourSweep(MapEditor::Domain::ChunkedMap &map,
                           MapEditor::Brushes::BrushRegistry &registry,
                           CarpetBrush &brush) {
  // Paint the centre tile (idempotent — gives us an anchor carpet item).
  const MapEditor::Domain::Position center{200, 200, 7};
  requireSingleCarpetItem(map, registry, brush, center, "anchor");

  struct Case {
    TileNeighbor mask;
    EdgeType expected;
    const char *label;
  };

  const std::array cases{
      // Per RME legacy rules: a single orthogonal neighbour (without
      // diagonals) typically resolves to CARPET_CENTER. Diagonals on a
      // single-orthogonal case upgrade the alignment.
      Case{TileNeighbor::North, EdgeType::Center, "n_only"},
      Case{TileNeighbor::South, EdgeType::CSW, "s_only"},
      Case{TileNeighbor::East, EdgeType::Center, "e_only"},
      Case{TileNeighbor::West, EdgeType::Center, "w_only"},
      Case{TileNeighbor::Northwest, EdgeType::Center, "nw_only"},
      Case{TileNeighbor::Northeast, EdgeType::CNE, "ne_only"},
      Case{TileNeighbor::Southwest, EdgeType::CSW, "sw_only"},
      Case{TileNeighbor::Southeast, EdgeType::CSE, "se_only"},
      Case{TileNeighbor::North | TileNeighbor::West, EdgeType::CNW, "n+w"},
      Case{TileNeighbor::North | TileNeighbor::East, EdgeType::CNE, "n+e"},
      Case{TileNeighbor::South | TileNeighbor::West, EdgeType::CSW, "s+w"},
      Case{TileNeighbor::South | TileNeighbor::East, EdgeType::CSE, "s+e"},
      Case{TileNeighbor::North | TileNeighbor::South, EdgeType::Center, "n+s"},
      Case{TileNeighbor::East | TileNeighbor::West, EdgeType::Center, "e+w"},
      Case{TileNeighbor::North | TileNeighbor::South | TileNeighbor::East,
           EdgeType::E, "n+s+e"},
      Case{TileNeighbor::North | TileNeighbor::South | TileNeighbor::West,
           EdgeType::W, "n+s+w"},
      Case{TileNeighbor::North | TileNeighbor::West | TileNeighbor::East,
           EdgeType::N, "n+w+e"},
      Case{TileNeighbor::South | TileNeighbor::West | TileNeighbor::East,
           EdgeType::S, "s+w+e"},
      Case{TileNeighbor::North | TileNeighbor::South | TileNeighbor::East |
               TileNeighbor::West,
           EdgeType::Center, "n+s+e+w"},
      // The diagonal-override cases require DNW/DNE/DSE/DSW items in
      // the brush. The "red carpet" XML doesn't ship those, so we
      // skip them at the brush level — but we keep them in the lookup
      // parity sweep above to confirm the table matches RME.
  };

  for (const auto &testCase : cases) {
    // Make sure the centre tile has an owned anchor item. `rebuildTile`
    // only updates existing owned items — it never adds a fresh one —
    // so without this anchor the planner reports an empty plan.
    requireSingleCarpetItem(map, registry, brush, center, "anchor");

    const auto previewId = brush.getPreviewItemId();
    const uint16_t ownedId = previewId == 0 ? 1u : previewId;

    // Place owned items on the 8 neighbour slots according to the mask.
    for (const auto &[dx, dy, bit] :
         MapEditor::Brushes::Helpers::kAlignedNeighborOffsets) {
      const bool hasBit =
          (static_cast<uint8_t>(testCase.mask) & static_cast<uint8_t>(bit)) != 0;
      if (!hasBit) {
        continue;
      }
      const auto neighborPos = MapEditor::Domain::Position{
          static_cast<int16_t>(center.x + dx),
          static_cast<int16_t>(center.y + dy), center.z};
      auto *neighbor = map.getOrCreateTile(neighborPos);
      require(neighbor != nullptr, "neighbour tile missing during sweep");
      placeCarpetItem(*neighbor, registry, brush, ownedId);
    }

    brush.rebuildTile(map, center);

    const auto plan = brush.planTile(map, center);
    require(!plan.empty(),
            std::string("sweep case ").append(testCase.label).append(
                " produced no plan"));
    if (plan[0].alignment != testCase.expected) {
      const int actualValue = static_cast<int>(plan[0].alignment);
      const int expectedValue = static_cast<int>(testCase.expected);
      throw std::runtime_error(
          std::string("sweep case ").append(testCase.label).append(
              " produced wrong alignment actual=")
              .append(std::to_string(actualValue))
              .append(" expected=")
              .append(std::to_string(expectedValue)));
    }

    // Wipe centre and neighbour tiles so the next iteration starts clean.
    for (int dy = -1; dy <= 1; ++dy) {
      for (int dx = -1; dx <= 1; ++dx) {
        const auto pos = MapEditor::Domain::Position{
            static_cast<int16_t>(center.x + dx),
            static_cast<int16_t>(center.y + dy), center.z};
        if (auto *n = map.getTile(pos)) {
          n->removeItemsIf([&brush](const MapEditor::Domain::Item *item) {
            return brush.ownsItem(item);
          });
        }
      }
    }
  }
}

// ─────────────────────────────────────────────────────────────────────────
// Section 4: drag-painting propagates to all affected tiles
// ─────────────────────────────────────────────────────────────────────────

} // namespace
