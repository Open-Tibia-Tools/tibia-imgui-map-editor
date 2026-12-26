#pragma once

#include "Domain/Replace/ReplaceTypes.h"
#include "Services/Replace/SemanticFlagTable.h"
#include "Services/Replace/SmartMetaTable.h"
#include "Services/Replace/VisualStage2Reranker.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

namespace MapEditor::Brushes {
class BrushRegistry;
}

namespace MapEditor::Domain {
class ItemDefinitionStore;
}

namespace MapEditor::IO {
class ISpriteSource;
}

namespace MapEditor::Services::Replace {

struct VisualSimilarityContext {
    const Domain::ItemDefinitionStore* item_store = nullptr;
    std::shared_ptr<IO::ISpriteSource> sprite_source;
    const Brushes::BrushRegistry* brush_registry = nullptr;
    uint64_t catalog_epoch = 0;
    uint64_t brush_epoch = 0;
    std::filesystem::path cache_dir;
    bool enable_disk_cache = true;
};

/**
 * Pure-CPU Find Similar Items engine supporting:
 *   - Classic RME Redux `aHash + Dice` (`SimilarityProfile::ReduxClassic`)
 *   - Visual V2 Two-Stage Retrieve -> Instant Re-Rank (`OKLab Hybrid`)
 *   - 10-stage Redux property filter + 16-bit `kSemanticFlags`
 *   - Synchronous/incremental indexing (`indexAll`, `stepIndexingCount`, `stepIndexing`)
 *   - Background `std::jthread` worker pool + asset-hash-keyed binary disk cache (v2)
 */
class VisualSimilarityService {
public:
    VisualSimilarityService();
    ~VisualSimilarityService();

    VisualSimilarityService(const VisualSimilarityService&) = delete;
    VisualSimilarityService& operator=(const VisualSimilarityService&) = delete;
    VisualSimilarityService(VisualSimilarityService&&) = delete;
    VisualSimilarityService& operator=(VisualSimilarityService&&) = delete;

    [[nodiscard]] static uint64_t computeClientAssetFingerprint(
        const Domain::ItemDefinitionStore* item_store,
        const IO::ISpriteSource* sprite_source) noexcept;

    // Lifecycle & epoch validation (Q3 fix)
    void reset();
    void onClientUnloaded();
    [[nodiscard]] bool isIndexed(const VisualSimilarityContext& ctx) const noexcept;
    [[nodiscard]] bool isBackgroundIndexing() const noexcept;
    [[nodiscard]] Domain::Replace::VisualIndexingProgress
    getIndexingProgress() const noexcept;

    // Synchronous / incremental indexing (headless, MCP, deterministic tests)
    void indexAll(const VisualSimilarityContext& ctx);
    bool stepIndexingCount(const VisualSimilarityContext& ctx, size_t count);
    bool stepIndexing(const VisualSimilarityContext& ctx,
                      std::chrono::microseconds budget);

    // Background indexing & hash-keyed binary disk cache (schema v2)
    bool startBackgroundIndexing(const VisualSimilarityContext& ctx);
    bool pollBackgroundIndexing();
    void stopBackgroundIndexing();

    // Similarity query (ReduxClassic + Two-Stage OKLab Hybrid V2)
    [[nodiscard]] std::vector<Domain::Replace::SimilarItemMatch>
    findSimilar(const VisualSimilarityContext& ctx,
                const Domain::Replace::SimilarItemsQuery& query);

    // Single-item extraction & read-only index/metadata inspection
    [[nodiscard]] std::optional<Domain::Replace::VisualIndexEntrySnapshot>
    calculateItemData(const VisualSimilarityContext& ctx,
                      uint16_t item_id) const;

    [[nodiscard]] const Domain::Replace::VisualIndexEntrySnapshot*
    findEntry(uint16_t item_id) const noexcept;

    [[nodiscard]] const SmartMetaEntry*
    findSmartMeta(uint16_t item_id) const noexcept {
        return smart_meta_.find(item_id);
    }

    [[nodiscard]] const char*
    getItemClassLabel(uint16_t item_id) const noexcept {
        const SmartMetaEntry* meta = smart_meta_.find(item_id);
        return meta ? smartMetaDisplayLabel(*meta) : "Item";
    }

    [[nodiscard]] const std::vector<Domain::Replace::VisualIndexEntrySnapshot>&
    getIndexedEntries() const noexcept {
        return entries_;
    }

    // Diagnostic counter of Stage-1 full-catalog scans (tests verify Stage-2 cache hits).
    [[nodiscard]] uint64_t getStage1ComputeCount() const noexcept {
        return stage1_compute_count_;
    }

    // Count of top candidates inside the Primary Gate for the latest OKLab V2 query.
    [[nodiscard]] size_t getLastRerankGateCount() const noexcept {
        return last_rerank_gate_count_;
    }

private:
    struct BackgroundJobState;

    struct ClassicCacheKey {
        uint16_t item_id = 0u;
        Domain::Replace::SuggestionFilterMode filter_mode =
            Domain::Replace::SuggestionFilterMode::None;
        uint32_t min_score_quantized = 55000u;

        [[nodiscard]] bool operator==(const ClassicCacheKey&) const noexcept = default;
    };

    struct ClassicCacheKeyHash {
        [[nodiscard]] size_t operator()(const ClassicCacheKey& key) const noexcept {
            const uint64_t packed =
                static_cast<uint64_t>(key.item_id) |
                (static_cast<uint64_t>(key.filter_mode) << 16u) |
                (static_cast<uint64_t>(key.min_score_quantized) << 20u);
            return std::hash<uint64_t>{}(packed);
        }
    };

    // Stage-1 cache key: depends ONLY on retrieval params (NEVER sort_mode,
    // rerank_gate_ratio, or badge_metric!).
    struct Stage1CacheKey {
        uint16_t item_id = 0u;
        Domain::Replace::OklabMatchMode match_mode =
            Domain::Replace::OklabMatchMode::Auto;
        Domain::Replace::SuggestionFilterMode hard_filter =
            Domain::Replace::SuggestionFilterMode::None;
        uint32_t min_score_quantized = 15000u;
        uint32_t affinity_strength_quantized = 10000u;
        int32_t color_shape_bias_quantized = 0;

        [[nodiscard]] bool operator==(const Stage1CacheKey&) const noexcept = default;
    };

    struct Stage1CacheKeyHash {
        [[nodiscard]] size_t operator()(const Stage1CacheKey& k) const noexcept {
            uint64_t h = 14695981039346656037ULL;
            const auto mix = [&](uint64_t v) noexcept {
                h ^= v + 0x9E3779B97F4A7C15ULL + (h << 6u) + (h >> 2u);
            };
            mix(k.item_id);
            mix(static_cast<uint64_t>(k.match_mode) |
                (static_cast<uint64_t>(k.hard_filter) << 8u));
            mix(k.min_score_quantized);
            mix(k.affinity_strength_quantized);
            mix(static_cast<uint64_t>(static_cast<uint32_t>(k.color_shape_bias_quantized)));
            return static_cast<size_t>(h);
        }
    };

    static constexpr uint32_t kInvalidEntryIndex = 0xFFFF'FFFFu;
    static constexpr size_t kMaxResultCacheEntries = 256u;

    [[nodiscard]] bool epochsMatch(const VisualSimilarityContext& ctx) const noexcept;
    void ensureEpochAndSyncPlan(const VisualSimilarityContext& ctx);
    void rebuildEntryLookup() noexcept;
    void finalizeEntries(std::vector<Domain::Replace::VisualIndexEntrySnapshot>&& items,
                         bool from_cache);

    [[nodiscard]] std::vector<Domain::Replace::SimilarItemMatch>
    findSimilarClassic(const VisualSimilarityContext& ctx,
                       const Domain::Replace::SimilarItemsQuery& query,
                       const Domain::Replace::VisualIndexEntrySnapshot& source_entry);

    [[nodiscard]] std::vector<Domain::Replace::SimilarItemMatch>
    findSimilarOklabV2(const VisualSimilarityContext& ctx,
                       const Domain::Replace::SimilarItemsQuery& query,
                       const Domain::Replace::VisualIndexEntrySnapshot& source_entry);

    std::vector<Domain::Replace::VisualIndexEntrySnapshot> entries_;
    std::vector<uint32_t> id_to_entry_index_;
    SemanticFlagTable semantic_flags_;
    SmartMetaTable smart_meta_;

    std::unordered_map<ClassicCacheKey,
                       std::vector<Domain::Replace::SimilarItemMatch>,
                       ClassicCacheKeyHash>
        classic_result_cache_;

    std::unordered_map<Stage1CacheKey,
                       std::vector<Stage1RichCandidate>,
                       Stage1CacheKeyHash>
        stage1_pool_cache_;

    uint64_t stage1_compute_count_ = 0u;
    size_t last_rerank_gate_count_ = 0u;

    // Synchronous incremental state
    std::vector<uint16_t> sync_work_ids_;
    size_t sync_cursor_ = 0u;
    bool sync_initialized_ = false;
    uint32_t sync_indexed_count_ = 0u;
    uint32_t sync_total_count_ = 0u;

    // Epoch & completion state
    bool has_epoch_ = false;
    uint64_t indexed_catalog_epoch_ = 0u;
    uint64_t indexed_brush_epoch_ = 0u;
    bool indexed_ = false;
    bool loaded_from_cache_ = false;

    std::unique_ptr<BackgroundJobState> bg_job_;
};

} // namespace MapEditor::Services::Replace
