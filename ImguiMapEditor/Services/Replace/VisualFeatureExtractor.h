#pragma once

#include "Domain/Replace/ReplaceTypes.h"

#include <cstdint>
#include <optional>

namespace MapEditor::Domain {
class ItemDefinition;
using ItemType = ItemDefinition;
class ItemDefinitionStore;
} // namespace MapEditor::Domain

namespace MapEditor::IO {
class ISpriteSource;
} // namespace MapEditor::IO

namespace MapEditor::Services::Replace {

struct SmartMetaEntry;

// Bit 0: ReduxClassic aHash + packed alpha mask.
// Bit 1: P08 Hybrid OKLab Top-24 + canonical 32x32 mask + dHash + fill_ratio.
inline constexpr uint32_t kVisualIndexScorerFlags = 0x0000'0003u;

/**
 * Compute a deterministic 64-bit asset-content fingerprint combining
 * `sprite_source->getContentFingerprint()` with FNV-1a over valid item
 * definitions (`server_id`, `client_id`, dimensions, layers, frames,
 * sprite_ids, flags). Never depends on client display name or version string.
 * Returns 0 when the source cannot be fingerprinted (uncacheable).
 */
[[nodiscard]] uint64_t computeClientAssetFingerprint(
    const Domain::ItemDefinitionStore* item_store,
    const IO::ISpriteSource* sprite_source) noexcept;

/**
 * Pure-CPU sprite rasterization and feature extraction for a single item.
 * Reads sprites via `loadDecodedSpriteUncached` (never polluting caches).
 */
[[nodiscard]] std::optional<Domain::Replace::VisualIndexEntrySnapshot>
extractItemFeatures(const Domain::ItemType& type,
                    IO::ISpriteSource& sprite_source);

/**
 * Validate structural integrity of a `VisualIndexEntrySnapshot`.
 */
[[nodiscard]] bool isValidVisualEntry(
    const Domain::Replace::VisualIndexEntrySnapshot& entry) noexcept;

/**
 * Compute similarity score in [0.0, 1.0] between two indexed items under the
 * requested profile (`ReduxClassic` or P08 OKLab Hybrid profiles with optional
 * precomputed `SmartMetaEntry` attribute/name signals).
 */
[[nodiscard]] double scoreVisualCandidate(
    const Domain::Replace::VisualIndexEntrySnapshot& src,
    const Domain::Replace::VisualIndexEntrySnapshot& tgt,
    Domain::Replace::SimilarityProfile profile,
    double min_score,
    const SmartMetaEntry* src_meta = nullptr,
    const SmartMetaEntry* tgt_meta = nullptr,
    const Domain::Replace::OklabTuningParams& tuning = {}) noexcept;

} // namespace MapEditor::Services::Replace
