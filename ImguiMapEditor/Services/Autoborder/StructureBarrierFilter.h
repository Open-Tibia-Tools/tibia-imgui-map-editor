#pragma once

#include "Domain/Position.h"
#include <cstdint>
#include <span>
#include <vector>

namespace MapEditor::Brushes {
class BrushRegistry;
struct DrawContext;
class IBrush;
} // namespace MapEditor::Brushes

namespace MapEditor::Domain {
class ChunkedMap;
class Item;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class ClientDataService;
} // namespace MapEditor::Services

namespace MapEditor::Services::Autoborder {

/**
 * Returns true when `tile` contains a building wall, window, door, or archway
 * barrier item. Registered border items (such as 2.5D mountain/earth cliff
 * borders that also carry Unpassable+BlockMissiles) are excluded so wall
 * protection stays strictly decoupled from mountain protection.
 */
[[nodiscard]] bool isWallOrDoorBarrierTile(
    const Domain::Tile &tile, const ::MapEditor::Brushes::BrushRegistry *registry,
    const Services::ClientDataService *clientData) noexcept;

/**
 * Returns true when `ground` represents a blocking 2.5D mountain or earth wall
 * ground tile (Unpassable + BlockMissiles + !Moveable, or resolved 2.5D cliff
 * GroundBrush fallback when OTB flags are absent in synthetic tests).
 */
[[nodiscard]] bool isBlockingMountainGround(
    const Domain::Item *ground, const ::MapEditor::Brushes::BrushRegistry *registry,
    const Services::ClientDataService *clientData) noexcept;

/**
 * Returns true when `activeBrush` itself is a mountain/earth cliff brush, in
 * which case mountain protection yields so the user can sculpt mountains.
 */
[[nodiscard]] bool isActiveBrushMountainOrEarth(
    const ::MapEditor::Brushes::IBrush *activeBrush, const ::MapEditor::Brushes::BrushRegistry *registry,
    const Services::ClientDataService *clientData) noexcept;

/**
 * Returns true when `tile` holds protected 2.5D mountain/earth ground or cliff
 * border items (topOrder==2 Unpassable+BlockMissiles registered border items),
 * unless `activeBrush` itself is a mountain/earth brush.
 */
[[nodiscard]] bool isMountainStructureTile(
    const Domain::Tile &tile, const ::MapEditor::Brushes::IBrush *activeBrush,
    const ::MapEditor::Brushes::BrushRegistry *registry,
    const Services::ClientDataService *clientData) noexcept;

/**
 * Filters `candidates` in deterministic original order:
 * - When `protectWalls` is true, runs a 4-connected BFS from `anchor` across
 *   the bounding box covering `candidates` and `anchor`, blocking traversal at
 *   wall/window/door tiles and excluding those barrier tiles themselves.
 * - When `protectMountains` is true, drops tiles matching
 *   `isMountainStructureTile`.
 */
[[nodiscard]] std::vector<Domain::Position> filterProtectedPositions(
    const Domain::ChunkedMap &map, const ::MapEditor::Brushes::IBrush *activeBrush,
    const Domain::Position &anchor, std::span<const Domain::Position> candidates,
    const ::MapEditor::Brushes::DrawContext &ctx, bool protectWalls, bool protectMountains);

/**
 * Same barrier semantics as `filterProtectedPositions`, intended for expanded
 * border-rebuild `affected` sets so outer borders never leak across walls or
 * overwrite protected mountain/cliff tiles.
 */
[[nodiscard]] std::vector<Domain::Position> filterProtectedAffectedPositions(
    const Domain::ChunkedMap &map, const ::MapEditor::Brushes::IBrush *activeBrush,
    const Domain::Position &anchor, std::span<const Domain::Position> affected,
    const ::MapEditor::Brushes::DrawContext &ctx, bool protectWalls, bool protectMountains);

} // namespace MapEditor::Services::Autoborder
