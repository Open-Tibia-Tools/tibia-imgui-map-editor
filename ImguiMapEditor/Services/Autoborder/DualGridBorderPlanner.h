#pragma once

#include "Brushes/Core/AutoborderExperimentalConfig.h"
#include "Domain/Position.h"
#include "Services/Autoborder/TileDiff.h"
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace MapEditor::Brushes {
class BorderBlock;
class BorderBrush;
class CarpetBrush;
struct DrawContext;
class GroundBrush;
class IBrush;
} // namespace MapEditor::Brushes

namespace MapEditor::Domain {
class ChunkedMap;
class Tile;
} // namespace MapEditor::Domain

namespace MapEditor::Services::Autoborder {

struct ResolvedDualGridBorder {
  const ::MapEditor::Brushes::BorderBlock *block = nullptr;
  bool isInner = false;
};

/**
 * Resolves the best border block on `brush` for 45-deg dual-grid border art,
 * preferring generic outer rules with all 4 diagonals (DNW/DNE/DSW/DSE).
 */
[[nodiscard]] const ::MapEditor::Brushes::BorderBlock *
resolveDualGridBorderBlock(const ::MapEditor::Brushes::GroundBrush &brush) noexcept;

/**
 * Resolves the best border block on `brush` along with whether it is an inner
 * border rule (such as lava or sandstone inner banks).
 */
[[nodiscard]] ResolvedDualGridBorder
resolveDualGridBorderBlockEx(const ::MapEditor::Brushes::GroundBrush &brush) noexcept;

/**
 * Detects 2.5D cliff/mountain ground brushes whose generic rules require full
 * 3D autoborder reconstruction (partial generic inner rule or dual generic
 * inner+outer rules).
 */
[[nodiscard]] bool
is25DCliffGroundBrush(const ::MapEditor::Brushes::GroundBrush &brush) noexcept;

/**
 * Returns true iff `brush` defines all 4 diagonal edges (DNW/DNE/DSW/DSE)
 * required for 45-deg dual-grid carpet art.
 */
[[nodiscard]] bool
supportsDualGridCarpet(const ::MapEditor::Brushes::CarpetBrush &brush) noexcept;

[[nodiscard]] bool
supportsDualGridBorder(const ::MapEditor::Brushes::BorderBrush &brush) noexcept;

/**
 * Returns true iff `brush` supports 45-deg dual-grid border art
 * (`GroundBrush`, or `CarpetBrush`/`BorderBrush` with all 4 diagonal edges
 * defined).
 */
[[nodiscard]] bool
supportsDualGridBrush(const ::MapEditor::Brushes::IBrush *brush) noexcept;

/**
 * Decodes existing border items of `block` on `tile` into either a 4-bit
 * corner mask (`sharpJagged == false`) or 8-bit packed `edgeMask | (corner<<4)`
 * mask (`sharpJagged == true`) for seamless overlapping patch fusion.
 */
[[nodiscard]] uint8_t decodeTileBorderMask(const Domain::Tile &tile,
                                           const ::MapEditor::Brushes::BorderBlock &block,
                                           bool sharpJagged) noexcept;

[[nodiscard]] uint8_t decodeTileCarpetMask(const Domain::Tile &tile,
                                           const ::MapEditor::Brushes::CarpetBrush &brush,
                                           bool sharpJagged) noexcept;

[[nodiscard]] uint8_t decodeTileBorderBrushMask(const Domain::Tile &tile,
                                                const ::MapEditor::Brushes::BorderBrush &brush,
                                                bool sharpJagged) noexcept;

/**
 * Generates cursor-relative procedural dual-grid vertices for Detail Stamp
 * patterns (`MicroPatch` or `BranchingVein`). Deterministically seeded from
 * `(seed, brushSpan, pattern)` only so preview follows the cursor smoothly.
 */
[[nodiscard]] std::vector<Domain::Position> generateBorderArtStampVertices(
    const Domain::Position &anchor,
    std::span<const Domain::Position> footprint, uint32_t seed,
    ::MapEditor::Brushes::BorderArtStampPattern pattern);

/**
 * Plans pure `TileDiffList` mutations from dual-grid vertices using either
 * `SharpJagged` (edge-cross dual-grid) or `Clean45` (corner marching squares).
 */
[[nodiscard]] TileDiffList planDualGridBorderArtFromVertices(
    const Domain::ChunkedMap &baseMap, const ::MapEditor::Brushes::GroundBrush &brush,
    std::span<const Domain::Position> vertices,
    const ::MapEditor::Brushes::AutoborderExperimentalConfig &expCfg,
    const ::MapEditor::Brushes::DrawContext &ctx, uint32_t seed,
    bool includeUnchangedPlanned = false,
    std::optional<Domain::Position> anchorPos = std::nullopt);

/**
 * High-level entry point for Detail Stamp Border Art placement.
 */
[[nodiscard]] TileDiffList planDualGridBorderArt(
    const Domain::ChunkedMap &baseMap, const ::MapEditor::Brushes::GroundBrush &brush,
    std::span<const Domain::Position> positions,
    const ::MapEditor::Brushes::AutoborderExperimentalConfig &expCfg,
    const ::MapEditor::Brushes::DrawContext &ctx, uint32_t seed,
    bool includeUnchangedPlanned = false,
    std::optional<Domain::Position> anchorPos = std::nullopt);

/**
 * Erases only `brush`'s borders (and `brush`-owned ground) across the 12-tile
 * diamond (4 inner diagonals + 8 outer small-corner tiles) - or 16-tile 4x4
 * footprint when `is25DCliff` is true - incident to each dual-grid cursor
 * position while preserving foreign content.
 */
[[nodiscard]] TileDiffList planDualGridBorderArtErase(
    const Domain::ChunkedMap &baseMap, const ::MapEditor::Brushes::GroundBrush &brush,
    std::span<const Domain::Position> positions, bool is25DCliff = false);

[[nodiscard]] TileDiffList planDualGridCarpetArtFromVertices(
    const Domain::ChunkedMap &baseMap, const ::MapEditor::Brushes::CarpetBrush &brush,
    std::span<const Domain::Position> vertices,
    const ::MapEditor::Brushes::AutoborderExperimentalConfig &expCfg,
    const ::MapEditor::Brushes::DrawContext &ctx, uint32_t seed,
    bool includeUnchangedPlanned = false,
    std::optional<Domain::Position> anchorPos = std::nullopt);

[[nodiscard]] TileDiffList planDualGridCarpetArt(
    const Domain::ChunkedMap &baseMap, const ::MapEditor::Brushes::CarpetBrush &brush,
    std::span<const Domain::Position> positions,
    const ::MapEditor::Brushes::AutoborderExperimentalConfig &expCfg,
    const ::MapEditor::Brushes::DrawContext &ctx, uint32_t seed,
    bool includeUnchangedPlanned = false,
    std::optional<Domain::Position> anchorPos = std::nullopt);

[[nodiscard]] TileDiffList planDualGridCarpetArtErase(
    const Domain::ChunkedMap &baseMap, const ::MapEditor::Brushes::CarpetBrush &brush,
    std::span<const Domain::Position> positions);

[[nodiscard]] TileDiffList planDualGridBorderBrushArtFromVertices(
    const Domain::ChunkedMap &baseMap, const ::MapEditor::Brushes::BorderBrush &brush,
    std::span<const Domain::Position> vertices,
    const ::MapEditor::Brushes::AutoborderExperimentalConfig &expCfg,
    const ::MapEditor::Brushes::DrawContext &ctx, uint32_t seed,
    bool includeUnchangedPlanned = false,
    std::optional<Domain::Position> anchorPos = std::nullopt);

[[nodiscard]] TileDiffList planDualGridBorderBrushArt(
    const Domain::ChunkedMap &baseMap, const ::MapEditor::Brushes::BorderBrush &brush,
    std::span<const Domain::Position> positions,
    const ::MapEditor::Brushes::AutoborderExperimentalConfig &expCfg,
    const ::MapEditor::Brushes::DrawContext &ctx, uint32_t seed,
    bool includeUnchangedPlanned = false,
    std::optional<Domain::Position> anchorPos = std::nullopt);

[[nodiscard]] TileDiffList planDualGridBorderBrushArtErase(
    const Domain::ChunkedMap &baseMap, const ::MapEditor::Brushes::BorderBrush &brush,
    std::span<const Domain::Position> positions);

} // namespace MapEditor::Services::Autoborder
