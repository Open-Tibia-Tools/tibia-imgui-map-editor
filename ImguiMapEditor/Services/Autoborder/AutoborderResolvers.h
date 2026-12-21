#pragma once

#include "Services/Autoborder/AutoborderResolver.h"
#include <memory>
#include <span>
#include <vector>

namespace MapEditor::Domain {
class ChunkedMap;
class Tile;
struct Position;
} // namespace MapEditor::Domain

namespace MapEditor::Services::Autoborder {

[[nodiscard]] std::vector<Domain::Position>
expandByOne(std::span<const Domain::Position> centers);

Domain::Tile *getOrCloneTile(Domain::ChunkedMap &scratchMap,
                             const Domain::ChunkedMap &sourceMap,
                             const Domain::Position &pos);

[[nodiscard]] std::unique_ptr<AutoborderResolver> createWallDecorationResolver();
[[nodiscard]] std::unique_ptr<AutoborderResolver> createOptionalBorderResolver();
[[nodiscard]] std::unique_ptr<AutoborderResolver> createEraserResolver();

} // namespace MapEditor::Services::Autoborder
