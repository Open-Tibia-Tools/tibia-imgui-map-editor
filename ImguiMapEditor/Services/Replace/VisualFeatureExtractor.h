#pragma once

#include "Domain/Replace/ReplaceTypes.h"
#include "Services/Replace/VisualShapeDescriptors.h"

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
// Bit 2: Visual V2 tight_mask_16x16 + VisualShapeDescriptors + outline-stripped OKLab + tight dHash.
inline constexpr uint32_t kVisualIndexScorerFlags = 0x0000'0007u;

/**
 * Precomputed query-side state for fast zero-allocation Stage-1 retrieval
 * across tens of thousands of catalog entries.
 */
struct PreparedVisualQuery {
    const Domain::Replace::VisualIndexEntrySnapshot* src_entry = nullptr;
    const SmartMetaEntry* src_meta = nullptr;
    CanonicalContour32 src_contour{};
    Domain::Replace::ItemArchetype src_archetype =
        Domain::Replace::ItemArchetype::WorldProp;
    double w_shape = 0.85;
    double w_color = 0.15;
    double effective_affinity_strength = 1.0;
    double name_weight = 0.04;
    bool src_is_full_opaque = false;
    bool pure_visual = false;
};

/**
 * Per-candidate Stage-1 visual + domain breakdown for Stage-2 instant re-ranking.
 */
struct VisualCandidateScore {
    double s_stage1 = 0.0;
    double s_visual = 0.0;
    double s_shape = 0.0;
    double s_color = 0.0;
    double s_name = 0.0;
    double m_domain = 1.0;
    Domain::Replace::ItemArchetype tgt_archetype =
        Domain::Replace::ItemArchetype::WorldProp;
    uint8_t class_tier = 3u;
};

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
 * Pure-CPU sprite rasterization and Visual V2 feature extraction for a single item.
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
 * Precompute query-side canonical contour, archetype weights, and affinity
 * parameters once before scanning the catalog in Stage 1.
 */
[[nodiscard]] PreparedVisualQuery prepareOklabQuery(
    const Domain::Replace::VisualIndexEntrySnapshot& src,
    const SmartMetaEntry* src_meta,
    const Domain::Replace::OklabTuningParams& tuning) noexcept;

/**
 * Score a single candidate against a prepared OKLab Hybrid V2 query, returning
 * full `S_stage1`, `S_visual`, `S_shape`, `S_color`, `S_name`, `M_domain`, and
 * `class_tier` breakdown. Returns zeroed `s_stage1` when pruned below `min_score`.
 */
[[nodiscard]] VisualCandidateScore scoreOklabCandidate(
    const PreparedVisualQuery& prepared,
    const Domain::Replace::VisualIndexEntrySnapshot& tgt,
    const SmartMetaEntry* tgt_meta,
    double min_score) noexcept;

/**
 * Compute similarity score in [0.0, 1.0] between two indexed items under the
 * requested profile (`ReduxClassic` or OKLab Hybrid V2 with optional
 * precomputed `SmartMetaEntry` archetype/domain/name signals).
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
