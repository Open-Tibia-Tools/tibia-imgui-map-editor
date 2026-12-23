#pragma once

#include "Domain/Position.h"
#include <cstdint>
#include <span>
#include <vector>

namespace MapEditor::Brushes {
class IBrush;
} // namespace MapEditor::Brushes

namespace MapEditor::Services::Autoborder {

/**
 * Computes a deterministic seed from `(brush, intentSeed)` so preview and commit
 * share the exact same feathering silhouette across steps.
 */
[[nodiscard]] uint32_t
computeWorldStableFeatureSeed(const Brushes::IBrush *brush,
                              uint32_t intentSeed) noexcept;

/**
 * Deterministically feathers a ground/carpet footprint into an angular organic
 * silhouette in cursor-relative local coordinates (matching Raw-Shape so the
 * shape stays locked while hovering/moving across tiles and floors and only
 * changes when the seed changes via auto-reroll or Z/X):
 * - Small brushes (2x2..4x4): greedy 4-connected asymmetric micro-patches with
 *   local-space angular orientation and ridged noise.
 * - Medium/large brushes (5x5..101x101+): local-space domain-warped
 *   multi-octave value noise scaled proportionally to the brush span.
 * - Enforces solid 2x2 blocks via morphological opening so 2.5D cliff, water,
 *   and dirt-wall borders never emit stacked double borders or dead-end spikes.
 * - Always finishes with exterior BFS enclosed-hole closing.
 */
[[nodiscard]] std::vector<Domain::Position>
applyOrganicFeathering(std::span<const Domain::Position> positions,
                       uint32_t seed, float strength, int scale);

} // namespace MapEditor::Services::Autoborder
