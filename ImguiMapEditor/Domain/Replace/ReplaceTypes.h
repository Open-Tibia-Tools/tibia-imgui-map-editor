#pragma once

#include "Domain/Position.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace MapEditor::Domain::Replace {

// ============================================================================
// Constants
// ============================================================================

inline constexpr uint16_t kTrashItemId = 0xFFFFu;
inline constexpr int32_t kChanceMax = 100;
inline constexpr int32_t kChanceScale = 1;
inline constexpr size_t kMaxRuleSetNameLength = 64;
inline constexpr size_t kRuleUndoMaxDepth = 64;
inline constexpr size_t kDefaultSimilarLimit = 300;
inline constexpr double kMinimumSimilarityScore = 0.55;
inline constexpr double kDefaultOklabMinScore = 0.15;
inline constexpr size_t kVisualIndexSparseOklabBins = 24;
inline constexpr size_t kCanonicalMaskWords = 16;
inline constexpr uint32_t kVisualIndexCacheSchemaVersion = 1;
inline constexpr size_t kDefaultMaxPostBorderizeTiles = 25000;

// ============================================================================
// Core Rule Model
// ============================================================================

enum class RuleAction : uint8_t {
    Replace = 0,
    Add = 1,
};

enum class ReplaceScope : uint8_t {
    Selection = 0,
    Viewport = 1,
    AllMap = 2,
};

enum class SelectionTargetMode : uint8_t {
    SelectedEntities = 0,
    SelectedTiles = 1,
};

enum class SuggestionFilterMode : uint8_t {
    None = 0,
    Similar = 1,
    Exact = 2,
};

struct ReplacementTarget {
    uint16_t id = 0;
    int32_t probability = 0;

    [[nodiscard]] bool operator==(const ReplacementTarget&) const noexcept = default;
};

struct RuleGroup {
    std::vector<uint16_t> sources;
    std::vector<ReplacementTarget> targets;
    RuleAction action = RuleAction::Replace;
    bool remove = false;

    [[nodiscard]] bool operator==(const RuleGroup&) const = default;
};

struct ReplacementRule {
    uint16_t from_id = 0;
    std::vector<ReplacementTarget> targets;
    RuleAction action = RuleAction::Replace;
    bool remove = false;
    size_t source_row = 0;

    [[nodiscard]] bool operator==(const ReplacementRule&) const = default;
};

struct RuleSet {
    std::string name;
    std::vector<RuleGroup> rules;

    [[nodiscard]] bool operator==(const RuleSet&) const = default;
};

struct ReplaceRulesDocument {
    uint32_t schema_version = 1;
    int32_t chance_scale = kChanceScale;
    std::vector<RuleSet> rule_sets;

    [[nodiscard]] bool operator==(const ReplaceRulesDocument&) const = default;
};

// ============================================================================
// Viewport & Plan-Then-Apply Contracts
// ============================================================================

struct ViewportFloorSlice {
    int16_t z = Domain::FLOOR_GROUND;
    Domain::ViewportTileBounds bounds{};

    [[nodiscard]] bool operator==(const ViewportFloorSlice&) const noexcept = default;
};

struct ViewportRegion {
    std::vector<ViewportFloorSlice> floors;

    [[nodiscard]] bool empty() const noexcept { return floors.empty(); }
    [[nodiscard]] bool operator==(const ViewportRegion&) const = default;
};

enum class ItemLocationKind : uint8_t {
    Ground = 0,
    Stack = 1,
    ContainerChild = 2,
};

struct PlannedItemTarget {
    ItemLocationKind kind = ItemLocationKind::Stack;
    uint32_t stack_index = 0;
    uint64_t entity_instance_id = 0;
    std::vector<uint32_t> container_path;

    [[nodiscard]] bool operator==(const PlannedItemTarget&) const = default;
};

enum class PlannedOpKind : uint8_t {
    Replace = 0,
    AddToTile = 1,
    Remove = 2,
};

struct PlannedItemOp {
    PlannedOpKind kind = PlannedOpKind::Replace;
    PlannedItemTarget location{};
    uint16_t source_id = 0;
    uint16_t target_id = 0;
    size_t source_row = 0;

    [[nodiscard]] bool operator==(const PlannedItemOp&) const = default;
};

struct PlannedTileOps {
    Domain::Position pos{};
    std::vector<PlannedItemOp> ops;

    [[nodiscard]] bool operator==(const PlannedTileOps&) const = default;
};

struct RuleMatchStats {
    size_t row_index = 0;
    size_t source_count = 0;
    uint64_t potential_hits = 0;
    uint64_t rolled_ops = 0;

    [[nodiscard]] bool operator==(const RuleMatchStats&) const noexcept = default;
};

struct ReplacePlan {
    uint64_t map_revision = 0;
    uint64_t map_mutation_epoch = 0;
    uint64_t seed = 0;
    bool use_position_hash_rng = false;
    ReplaceScope scope = ReplaceScope::Viewport;
    uint64_t total_potential_matches = 0;
    uint64_t total_planned_ops = 0;
    std::vector<RuleMatchStats> per_row_stats;
    std::vector<PlannedTileOps> tile_ops;

    [[nodiscard]] bool empty() const noexcept { return tile_ops.empty(); }
};

struct ReplacePlanRequest {
    std::vector<RuleGroup> groups;
    ReplaceScope scope = ReplaceScope::Viewport;
    ViewportRegion viewport{};
    SelectionTargetMode selection_mode = SelectionTargetMode::SelectedEntities;
    uint64_t seed = 0;
    bool use_position_hash_rng = false;
};

struct ReplaceApplyOptions {
    bool post_borderize = false;
    size_t max_post_borderize_tiles = kDefaultMaxPostBorderizeTiles;

    [[nodiscard]] bool operator==(const ReplaceApplyOptions&) const noexcept = default;
};

enum class ReplaceApplyStatus : uint8_t {
    Ok = 0,
    EmptyPlan = 1,
    StalePlan = 2,
    InvalidContext = 3,
};

struct ReplaceApplyResult {
    ReplaceApplyStatus status = ReplaceApplyStatus::Ok;
    uint64_t replaced_count = 0;
    uint64_t added_count = 0;
    uint64_t removed_count = 0;
    uint64_t affected_tiles = 0;
    bool post_borderize_applied = false;
    bool post_borderize_skipped_limit = false;
    std::vector<Domain::Position> mutated_positions;
    std::string error;
};

// ============================================================================
// P01 — Live Rule Telemetry & Diagnostics
// ============================================================================

enum class RuleDiagnosticFlags : uint32_t {
    None = 0u,
    DuplicateSource = 1u << 0u,
    ShadowedSource = 1u << 1u,
    GroundMismatch = 1u << 2u,
    IncompleteRule = 1u << 3u,
    ZeroProbability = 1u << 4u,
};

constexpr inline RuleDiagnosticFlags operator|(RuleDiagnosticFlags a,
                                               RuleDiagnosticFlags b) noexcept {
    return static_cast<RuleDiagnosticFlags>(static_cast<uint32_t>(a) |
                                            static_cast<uint32_t>(b));
}

constexpr inline RuleDiagnosticFlags operator&(RuleDiagnosticFlags a,
                                               RuleDiagnosticFlags b) noexcept {
    return static_cast<RuleDiagnosticFlags>(static_cast<uint32_t>(a) &
                                            static_cast<uint32_t>(b));
}

constexpr inline RuleDiagnosticFlags& operator|=(RuleDiagnosticFlags& a,
                                                 RuleDiagnosticFlags b) noexcept {
    a = a | b;
    return a;
}

[[nodiscard]] constexpr inline bool hasFlag(RuleDiagnosticFlags flags,
                                            RuleDiagnosticFlags flag) noexcept {
    return (static_cast<uint32_t>(flags) & static_cast<uint32_t>(flag)) != 0u;
}

struct RuleRowTelemetry {
    size_t row_index = 0;
    uint64_t potential_hits = 0;
    bool hits_known = false;
    int32_t duplicate_with_row = -1;
    bool ground_mismatch = false;
    RuleDiagnosticFlags flags = RuleDiagnosticFlags::None;

    [[nodiscard]] bool operator==(const RuleRowTelemetry&) const noexcept = default;
};

// ============================================================================
// P04 — Non-Destructive Live Preview Snapshot
// ============================================================================

struct ReplacePreviewTileOp {
    Domain::Position pos{};
    PlannedOpKind kind = PlannedOpKind::Replace;
    uint16_t source_id = 0;
    uint16_t target_id = 0;
    bool is_ground = false;

    [[nodiscard]] bool operator==(const ReplacePreviewTileOp&) const noexcept = default;
};

struct ReplacePreviewSnapshot {
    bool enabled = false;
    bool highlight_only = false;
    uint64_t seed = 0;
    uint64_t rules_epoch = 0;
    uint64_t map_revision = 0;
    uint64_t map_mutation_epoch = 0;
    ReplaceScope scope = ReplaceScope::Viewport;
    ViewportRegion viewport{};
    uint64_t total_affected_tiles = 0;
    std::vector<ReplacePreviewTileOp> ops;

    [[nodiscard]] bool empty() const noexcept { return ops.empty(); }
};

// ============================================================================
// P08 — Visual Similarity Query & Profiles
// ============================================================================

enum class SimilarityProfile : uint8_t {
    ReduxClassic = 0,
    Balanced = 1,
    ColorPalette = 2,
    ShapeOnly = 3,
};

struct SimilarItemMatch {
    uint16_t item_id = 0;
    float score = 0.0f;

    [[nodiscard]] bool operator==(const SimilarItemMatch&) const noexcept = default;
};

struct OklabTuningParams {
    float min_score = static_cast<float>(kDefaultOklabMinScore); // 0.00 .. 0.95 (15% default)
    bool separate_opaque_classes = true;
    float quasi_opaque_fill_ratio = 0.96f; // 0.80 .. 1.00

    // Transparent weights (auto-normalized by active sum)
    float trans_silhouette_weight = 75.0f;
    float trans_color_weight = 10.0f;
    float trans_structure_weight = 5.0f;
    float trans_attributes_weight = 6.0f;
    float trans_name_weight = 4.0f;

    // Opaque / quasi-opaque full-tile weights (auto-normalized by active sum)
    float opaque_color_weight = 45.0f;
    float opaque_structure_weight = 35.0f;
    float opaque_attributes_weight = 12.0f;
    float opaque_name_weight = 8.0f;

    // Soft attribute sub-group weights inside S_attr (0.0 disables group)
    float attr_footprint_weight = 1.0f;
    float attr_physical_flags_weight = 1.0f;
    float attr_brush_category_weight = 2.5f;
    float attr_container_weight = 3.5f;
    float attr_combat_weight = 3.0f;
    float attr_ground_speed_weight = 1.5f;

    [[nodiscard]] bool operator==(const OklabTuningParams&) const noexcept = default;
};

[[nodiscard]] constexpr OklabTuningParams
makeDefaultOklabTuningParams(SimilarityProfile profile) noexcept {
    OklabTuningParams p{};
    switch (profile) {
        case SimilarityProfile::ColorPalette:
            p.trans_silhouette_weight = 25.0f;
            p.trans_color_weight = 55.0f;
            p.trans_structure_weight = 6.0f;
            p.trans_attributes_weight = 9.0f;
            p.trans_name_weight = 5.0f;
            p.opaque_color_weight = 70.0f;
            p.opaque_structure_weight = 14.0f;
            p.opaque_attributes_weight = 10.0f;
            p.opaque_name_weight = 6.0f;
            break;
        case SimilarityProfile::ShapeOnly:
            p.trans_silhouette_weight = 80.0f;
            p.trans_color_weight = 0.0f;
            p.trans_structure_weight = 14.0f;
            p.trans_attributes_weight = 6.0f;
            p.trans_name_weight = 0.0f;
            p.opaque_color_weight = 14.0f;
            p.opaque_structure_weight = 78.0f;
            p.opaque_attributes_weight = 8.0f;
            p.opaque_name_weight = 0.0f;
            break;
        case SimilarityProfile::Balanced:
        case SimilarityProfile::ReduxClassic:
        default:
            break;
    }
    return p;
}

struct SimilarItemsQuery {
    uint16_t item_id = 0;
    size_t max_results = kDefaultSimilarLimit;
    SuggestionFilterMode filter_mode = SuggestionFilterMode::None;
    SimilarityProfile profile = SimilarityProfile::ReduxClassic;
    double min_score = kMinimumSimilarityScore;
    OklabTuningParams oklab_tuning{};

    [[nodiscard]] bool operator==(const SimilarItemsQuery&) const noexcept = default;
};

// ============================================================================
// P09 — Background Indexing Progress & Binary Cache Value Snapshot
// ============================================================================

struct VisualIndexingProgress {
    uint32_t indexed = 0;
    uint32_t total = 0;
    bool finished = false;
    bool loaded_from_cache = false;

    [[nodiscard]] float fraction() const noexcept {
        if (total == 0u) {
            return finished ? 1.0f : 0.0f;
        }
        return static_cast<float>(indexed) / static_cast<float>(total);
    }

    [[nodiscard]] bool operator==(const VisualIndexingProgress&) const noexcept = default;
};

struct VisualIndexCacheHeader {
    uint32_t schema_version = kVisualIndexCacheSchemaVersion;
    uint32_t scorer_flags = 0;
    uint64_t content_fingerprint = 0;
    uint32_t item_count = 0;
    uint64_t payload_checksum = 0;

    [[nodiscard]] bool operator==(const VisualIndexCacheHeader&) const noexcept = default;
};

struct VisualIndexEntrySnapshot {
    uint16_t item_id = 0;
    uint16_t width = 0;
    uint16_t height = 0;
    bool is_opaque = false;
    bool has_light = false;
    bool is_animated = false;
    uint16_t draw_height = 0;
    uint8_t tile_width = 1;
    uint8_t tile_height = 1;
    uint64_t a_hash = 0;
    uint64_t d_hash = 0;
    uint32_t true_pixels = 0;
    float fill_ratio = 0.0f;
    std::vector<uint64_t> packed_mask;
    std::array<uint64_t, kCanonicalMaskWords> canonical_mask_32x32{};
    std::array<std::pair<uint16_t, uint16_t>, kVisualIndexSparseOklabBins> oklab_bins{};
    uint8_t oklab_bin_count = 0;

    [[nodiscard]] bool operator==(const VisualIndexEntrySnapshot&) const = default;
};

struct VisualIndexSnapshot {
    VisualIndexCacheHeader header{};
    std::vector<VisualIndexEntrySnapshot> entries;

    [[nodiscard]] bool empty() const noexcept { return entries.empty(); }
};

// ============================================================================
// P10 — Extended Brush Auto-Matcher Options & Diagnostics
// ============================================================================

struct AutoMatchOptions {
    bool strict_door_matching = false;
    bool enable_extended_brushes = true;

    [[nodiscard]] bool operator==(const AutoMatchOptions&) const noexcept = default;
};

enum class AutoMatchDiagnosticKind : uint8_t {
    Info = 0,
    MissingDoorType = 1,
    MissingBorderEdge = 2,
    SkippedCompositeDoodad = 3,
    MixedSourceRoles = 4,
    UnsupportedBrushType = 5,
    NoCompatibleMatch = 6,
};

struct AutoMatchDiagnostic {
    size_t row_index = 0;
    uint16_t source_id = 0;
    AutoMatchDiagnosticKind kind = AutoMatchDiagnosticKind::Info;
    std::string message;

    [[nodiscard]] bool operator==(const AutoMatchDiagnostic&) const = default;
};

struct AutoMatchReport {
    size_t matched_rules = 0;
    size_t skipped_incompatible = 0;
    size_t unmatched_rules_considered = 0;
    std::vector<AutoMatchDiagnostic> diagnostics;

    [[nodiscard]] bool hasWarnings() const noexcept { return !diagnostics.empty(); }
};

} // namespace MapEditor::Domain::Replace
