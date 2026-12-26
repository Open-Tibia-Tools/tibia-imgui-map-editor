#include "Services/Replace/VisualStage2Reranker.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace MapEditor::Services::Replace {
namespace {

using Domain::Replace::OklabBadgeMetric;
using Domain::Replace::OklabSortMode;
using Domain::Replace::OklabTuningParams;
using Domain::Replace::SimilarItemMatch;

constexpr size_t kMaxPrimaryRerankGate = 96u;
constexpr float kMinPrimaryRerankFloor = 0.35f;
constexpr float kSameClassVisualFloor = 0.38f;

[[nodiscard]] float computeActiveSortMetric(const Stage1RichCandidate& c,
                                            OklabSortMode mode) noexcept {
    switch (mode) {
        case OklabSortMode::Color:
            return 0.85f * c.s_color + 0.15f * c.s_stage1;
        case OklabSortMode::Shape:
            return 0.85f * c.s_shape + 0.15f * c.s_stage1;
        case OklabSortMode::SimilarName:
            return 0.60f * c.s_name + 0.40f * c.s_stage1;
        case OklabSortMode::BestMatch:
        case OklabSortMode::SameClassFirst:
        default:
            return c.s_stage1;
    }
}

} // namespace

std::vector<SimilarItemMatch>
rerankStage1Candidates(std::span<const Stage1RichCandidate> pool,
                       const OklabTuningParams& tuning,
                       size_t max_results) {
    if (pool.empty() || max_results == 0u) {
        return {};
    }

    const float s_best = pool.front().s_stage1;
    const float gate_ratio =
        std::isfinite(tuning.rerank_gate_ratio)
            ? std::clamp(tuning.rerank_gate_ratio, 0.40f, 0.90f)
            : 0.72f;
    const float gate_threshold =
        std::max(kMinPrimaryRerankFloor, gate_ratio * s_best);

    // Primary Gate: strictly s_stage1 >= max(0.35, rerank_gate_ratio * s_best),
    // capped at <= 96 with NO forced minimum on rare items.
    size_t gate_end = 0u;
    const size_t gate_cap = std::min(pool.size(), kMaxPrimaryRerankGate);
    while (gate_end < gate_cap && pool[gate_end].s_stage1 >= gate_threshold) {
        ++gate_end;
    }

    std::vector<Stage1RichCandidate> ordered(pool.begin(), pool.end());

    const auto cmp = [&](const Stage1RichCandidate& a,
                         const Stage1RichCandidate& b) noexcept {
        if (tuning.sort_mode == OklabSortMode::SameClassFirst) {
            const uint8_t ta =
                (a.s_visual >= kSameClassVisualFloor) ? a.class_tier : uint8_t{4u};
            const uint8_t tb =
                (b.s_visual >= kSameClassVisualFloor) ? b.class_tier : uint8_t{4u};
            if (ta != tb) {
                return ta < tb;
            }
        }
        const int64_t ka = static_cast<int64_t>(
            computeActiveSortMetric(a, tuning.sort_mode) * 100000.0 + 0.5);
        const int64_t kb = static_cast<int64_t>(
            computeActiveSortMetric(b, tuning.sort_mode) * 100000.0 + 0.5);
        if (ka != kb) {
            return ka > kb;
        }
        const int64_t ma = static_cast<int64_t>(a.s_stage1 * 100000.0 + 0.5);
        const int64_t mb = static_cast<int64_t>(b.s_stage1 * 100000.0 + 0.5);
        if (ma != mb) {
            return ma > mb;
        }
        return a.item_id < b.item_id;
    };

    if (tuning.sort_mode != OklabSortMode::BestMatch) {
        if (gate_end > 1u) {
            std::sort(ordered.begin(),
                      ordered.begin() + static_cast<std::ptrdiff_t>(gate_end),
                      cmp);
        }
        if (ordered.size() - gate_end > 1u) {
            std::sort(ordered.begin() + static_cast<std::ptrdiff_t>(gate_end),
                      ordered.end(), cmp);
        }
    }

    const size_t out_count = std::min(max_results, ordered.size());
    std::vector<SimilarItemMatch> out;
    out.reserve(out_count);
    for (size_t i = 0u; i < out_count; ++i) {
        const Stage1RichCandidate& c = ordered[i];
        const float badge_score =
            (tuning.badge_metric == OklabBadgeMetric::ActiveSort)
                ? computeActiveSortMetric(c, tuning.sort_mode)
                : c.s_stage1;
        out.push_back(SimilarItemMatch{
            .item_id = c.item_id,
            .score = badge_score,
            .match_score = c.s_stage1,
            .shape_score = c.s_shape,
            .color_score = c.s_color,
            .affinity_multiplier = c.m_domain,
            .archetype = c.archetype,
            .has_breakdown = true,
        });
    }
    return out;
}

} // namespace MapEditor::Services::Replace
