#pragma once

#include "Services/Autoborder/AutoborderResolver.h"
#include <memory>
#include <span>
#include <vector>

namespace MapEditor::Brushes {
class GroundBrush;
struct DrawContext;
} // namespace MapEditor::Brushes

namespace MapEditor::Domain {
class ChunkedMap;
class ChunkTileMask;
class Tile;
struct Position;
} // namespace MapEditor::Domain

namespace MapEditor::Services::Autoborder {

[[nodiscard]] std::vector<Domain::Position>
expandByOne(std::span<const Domain::Position> centers);

void extractSortedPositions(const Domain::ChunkTileMask &mask,
                            std::vector<Domain::Position> &out);

Domain::Tile *getOrCloneTile(Domain::ChunkedMap &scratchMap,
                             const Domain::ChunkedMap &sourceMap,
                             const Domain::Position &pos);

void rebuildGroundPreservingMetadata(
    Domain::ChunkedMap &scratchMap, const Domain::ChunkedMap &sourceMap,
    const Domain::Position &pos, const Brushes::GroundBrush &groundBrush,
    const Brushes::DrawContext &ctx);

[[nodiscard]] bool resolveCarpetStackMode(const PlacementIntent &intent) noexcept;

[[nodiscard]] std::vector<Domain::Position> computeCarpetStackAffected(
    const Domain::ChunkedMap &map, PlacementIntent &localIntent,
    const Domain::Position &anchor, bool applyProtection);

[[nodiscard]] std::unique_ptr<AutoborderResolver> createWallDecorationResolver();
[[nodiscard]] std::unique_ptr<AutoborderResolver> createOptionalBorderResolver();
[[nodiscard]] std::unique_ptr<AutoborderResolver> createEraserResolver();
[[nodiscard]] std::unique_ptr<AutoborderResolver> createCarpetResolver();
[[nodiscard]] std::unique_ptr<AutoborderResolver> createBorderResolver();
[[nodiscard]] std::unique_ptr<AutoborderResolver> createTableResolver();

} // namespace MapEditor::Services::Autoborder
