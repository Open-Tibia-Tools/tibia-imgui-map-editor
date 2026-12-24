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

// -------------------------------------------------------------------------
// Section 1: lookup table parity (D4-symmetric 256-entry cross-check)
// -------------------------------------------------------------------------

inline uint8_t rot90CwCarpetMask(uint8_t m) noexcept {
  constexpr uint8_t NW = 1, N = 2, NE = 4, W = 8, E = 16, SW = 32, S = 64,
                    SE = 128;
  uint8_t out = 0;
  if (m & NW) out |= NE;
  if (m & N) out |= E;
  if (m & NE) out |= SE;
  if (m & E) out |= S;
  if (m & SE) out |= SW;
  if (m & S) out |= W;
  if (m & SW) out |= NW;
  if (m & W) out |= N;
  return out;
}

inline EdgeType rot90CwCarpetEdge(EdgeType e) noexcept {
  switch (e) {
  case EdgeType::N: return EdgeType::E;
  case EdgeType::E: return EdgeType::S;
  case EdgeType::S: return EdgeType::W;
  case EdgeType::W: return EdgeType::N;
  case EdgeType::CNW: return EdgeType::CNE;
  case EdgeType::CNE: return EdgeType::CSE;
  case EdgeType::CSE: return EdgeType::CSW;
  case EdgeType::CSW: return EdgeType::CNW;
  case EdgeType::DNW: return EdgeType::DNE;
  case EdgeType::DNE: return EdgeType::DSE;
  case EdgeType::DSE: return EdgeType::DSW;
  case EdgeType::DSW: return EdgeType::DNW;
  default: return e;
  }
}

inline uint8_t flipHCarpetMask(uint8_t m) noexcept {
  constexpr uint8_t NW = 1, N = 2, NE = 4, W = 8, E = 16, SW = 32, S = 64,
                    SE = 128;
  uint8_t out = 0;
  if (m & NW) out |= NE;
  if (m & NE) out |= NW;
  if (m & N) out |= N;
  if (m & W) out |= E;
  if (m & E) out |= W;
  if (m & SW) out |= SE;
  if (m & SE) out |= SW;
  if (m & S) out |= S;
  return out;
}

inline EdgeType flipHCarpetEdge(EdgeType e) noexcept {
  switch (e) {
  case EdgeType::E: return EdgeType::W;
  case EdgeType::W: return EdgeType::E;
  case EdgeType::CNW: return EdgeType::CNE;
  case EdgeType::CNE: return EdgeType::CNW;
  case EdgeType::CSW: return EdgeType::CSE;
  case EdgeType::CSE: return EdgeType::CSW;
  case EdgeType::DNW: return EdgeType::DNE;
  case EdgeType::DNE: return EdgeType::DNW;
  case EdgeType::DSW: return EdgeType::DSE;
  case EdgeType::DSE: return EdgeType::DSW;
  default: return e;
  }
}

void requireLookupParity() {
  MapEditor::Services::Brushes::CarpetLookupService lookup;

  // Verify full D4 equivariance (90-degree rotations + horizontal reflections)
  // and valid edge range [1..13] across all 256 neighbor masks.
  for (int mask = 0; mask < 256; ++mask) {
    const uint8_t byteMask = static_cast<uint8_t>(mask);
    const auto actual = lookup.getCarpetTypes(
        static_cast<TileNeighbor>(byteMask));
    require(actual >= 1u && actual <= 13u,
            "CarpetLookupTable entry out of valid EdgeType range at mask=" +
                std::to_string(mask));
    const auto actualEdge = static_cast<EdgeType>(actual);
    const auto rotEdge = static_cast<EdgeType>(lookup.getCarpetTypes(
        static_cast<TileNeighbor>(rot90CwCarpetMask(byteMask))));
    const auto flipEdge = static_cast<EdgeType>(lookup.getCarpetTypes(
        static_cast<TileNeighbor>(flipHCarpetMask(byteMask))));
    require(rotEdge == rot90CwCarpetEdge(actualEdge),
            "CarpetLookupTable broke 90-deg rotational equivariance at mask=" +
                std::to_string(mask));
    require(flipEdge == flipHCarpetEdge(actualEdge),
            "CarpetLookupTable broke horizontal reflection equivariance at mask=" +
                std::to_string(mask));
  }

  // Verify explicit canonical mask vectors across every D4 orbit class.
  const auto N = TileNeighbor::North;
  const auto E = TileNeighbor::East;
  const auto S = TileNeighbor::South;
  const auto W = TileNeighbor::West;
  const auto NW = TileNeighbor::Northwest;
  const auto NE = TileNeighbor::Northeast;
  const auto SW = TileNeighbor::Southwest;
  const auto SE = TileNeighbor::Southeast;
  const std::array<std::pair<TileNeighbor, EdgeType>, 21> canonicalVectors{{
      {TileNeighbor::None, EdgeType::Center},
      {N, EdgeType::Center},
      {NW, EdgeType::CNW},
      {NW | NE, EdgeType::N},
      {NW | SE, EdgeType::Center},
      {NW | NE | SW, EdgeType::Center},
      {NW | NE | SW | SE, EdgeType::Center},
      {N | NW, EdgeType::CNW},
      {N | NE, EdgeType::CNE},
      {N | NW | NE, EdgeType::N},
      {N | SW, EdgeType::Center},
      {N | W, EdgeType::CNW},
      {N | S, EdgeType::Center},
      {N | S | NW, EdgeType::W},
      {N | S | NW | NE, EdgeType::Center},
      {N | W | E, EdgeType::N},
      {N | S | E | W, EdgeType::Center},
      {N | S | E | W | NW | NE | SW | SE, EdgeType::Center},
      {N | S | E | W | NE | SW | SE, EdgeType::DSE},
      {N | S | E | W | NW | SW | SE, EdgeType::DSW},
      {N | S | E | W | NW | NE | SW, EdgeType::DNW},
  }};
  for (const auto &[mask, expected] : canonicalVectors) {
    const auto actual = static_cast<EdgeType>(lookup.getCarpetTypes(mask));
    require(actual == expected,
            "Canonical carpet lookup vector mismatch for mask=" +
                std::to_string(static_cast<uint8_t>(mask)));
  }
}

// -------------------------------------------------------------------------
// Section 2: paint a tile with a single centre item via the brush API
// -------------------------------------------------------------------------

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

// -------------------------------------------------------------------------
// Section 3: per-neighbour alignment sweep on an empty map
// -------------------------------------------------------------------------

void requireNeighbourSweep(MapEditor::Domain::ChunkedMap &map,
                           MapEditor::Brushes::BrushRegistry &registry,
                           CarpetBrush &brush) {
  // Paint the centre tile (idempotent - gives us an anchor carpet item).
  const MapEditor::Domain::Position center{200, 200, 7};
  requireSingleCarpetItem(map, registry, brush, center, "anchor");

  struct Case {
    TileNeighbor mask;
    EdgeType expected;
    const char *label;
  };

  const std::array cases{
      // D4-symmetric carpet rules: isolated single cardinals map to Center,
      // single diagonals map to their corners, and cardinal + adjacent diagonal(s)
      // upgrade cleanly to corners or straight edges.
      Case{TileNeighbor::North, EdgeType::Center, "n_only"},
      Case{TileNeighbor::South, EdgeType::Center, "s_only"},
      Case{TileNeighbor::East, EdgeType::Center, "e_only"},
      Case{TileNeighbor::West, EdgeType::Center, "w_only"},
      Case{TileNeighbor::Northwest, EdgeType::CNW, "nw_only"},
      Case{TileNeighbor::Northeast, EdgeType::CNE, "ne_only"},
      Case{TileNeighbor::Southwest, EdgeType::CSW, "sw_only"},
      Case{TileNeighbor::Southeast, EdgeType::CSE, "se_only"},
      Case{TileNeighbor::South | TileNeighbor::Southwest, EdgeType::CSW, "s+sw"},
      Case{TileNeighbor::South | TileNeighbor::Southeast, EdgeType::CSE, "s+se"},
      Case{TileNeighbor::South | TileNeighbor::Southwest | TileNeighbor::Southeast,
           EdgeType::S, "s+sw+se"},
      Case{TileNeighbor::East | TileNeighbor::Southeast, EdgeType::CSE, "e+se"},
      Case{TileNeighbor::West | TileNeighbor::Northwest, EdgeType::CNW, "w+nw"},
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
      // skip them at the brush level - but we keep them in the lookup
      // parity sweep above to confirm the table matches RME.
  };

  for (const auto &testCase : cases) {
    // Make sure the centre tile has an owned anchor item. `rebuildTile`
    // only updates existing owned items - it never adds a fresh one -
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

// -------------------------------------------------------------------------
// Section 4: drag-painting propagates to all affected tiles
// -------------------------------------------------------------------------

} // namespace
