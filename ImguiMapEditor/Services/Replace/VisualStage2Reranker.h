#pragma once

#include "Domain/Replace/ReplaceTypes.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace MapEditor::Services::Replace {

/**
 * Cached Stage-1 retrieval candidate holding full visual/domain breakdown so
 * Stage-2 re-ranking (`SortMode`, `Re-Rank Gate`, `BadgeMetric`) runs in
 * `< 0.05 ms` without rescanning the item catalog.
 */
struct Stage1RichCandidate {
    uint16_t item_id = 0u;
    float s_stage1 = 0.0f;
    float s_visual = 0.0f;
    float s_shape = 0.0f;
    float s_color = 0.0f;
    float s_name = 0.0f;
    float m_domain = 1.0f;
    Domain::Replace::ItemArchetype archetype =
        Domain::Replace::ItemArchetype::WorldProp;
    uint8_t class_tier = 3u;
};

/**
 * Pure Stage-2 re-ranker over a Stage-1 pool (already sorted descending by
 * `s_stage1`). Partitions into Primary Gate (`s_stage1 >= max(0.35, gate * s_best)`,
 * cap `<= 96`, no forced minimum on rare items) and Tail, sorts each block
 * independently by `tuning.sort_mode`, and populates `SimilarItemMatch` with
 * monotonic badge scores and full breakdown fields.
 */
[[nodiscard]] std::vector<Domain::Replace::SimilarItemMatch>
rerankStage1Candidates(std::span<const Stage1RichCandidate> pool,
                       const Domain::Replace::OklabTuningParams& tuning,
                       size_t max_results);

} // namespace MapEditor::Services::Replace
