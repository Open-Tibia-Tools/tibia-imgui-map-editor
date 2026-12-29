#pragma once

#include "Domain/Replace/ReplaceTypes.h"
#include "Services/Replace/SemanticFlagTable.h"
#include "Services/Replace/SmartMetaTable.h"
#include "Services/Replace/VisualStage2Reranker.h"
#include "Utils/HashUtils.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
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
 * Pure-CPU Find Similar Items engine (unified OKLab Hybrid V2 Auto 2-Pass):
 *   - Visual V2 Two-Stage Retrieve -> Instant Re-Rank (< 0.05 ms)
 *   - Optional 10-stage property hard filter + 16-bit `kSemanticFlags`
 *   - Background `std::jthread` worker pool + asset-hash-keyed binary disk cache (v3)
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

    // Lifecycle & epoch validation
    void reset();
    void onClientUnloaded();
    [[nodiscard]] bool isIndexed(const VisualSimilarityContext& ctx) const noexcept;
    [[nodiscard]] bool isBackgroundIndexing() const noexcept;
    [[nodiscard]] Domain::Replace::VisualIndexingProgress
    getIndexingProgress() const noexcept;

    // Background indexing & hash-keyed binary disk cache (schema v3)
    bool startBackgroundIndexing(const VisualSimilarityContext& ctx);
    bool pollBackgroundIndexing();
    void stopBackgroundIndexing();

    // Similarity query (Two-Stage OKLab Hybrid V2 Auto 2-Pass)
    [[nodiscard]] std::vector<Domain::Replace::SimilarItemMatch>
    findSimilar(const VisualSimilarityContext& ctx,
                const Domain::Replace::SimilarItemsQuery& query);

    // Read-only index/metadata inspection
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

    // Count of top candidates inside the Primary Gate for the latest OKLab V2 query.
    [[nodiscard]] size_t getLastRerankGateCount() const noexcept {
        return last_rerank_gate_count_;
    }

private:
    struct BackgroundJobState;

    // Stage-1 cache key: depends ONLY on retrieval params (NEVER sort_mode,
    // rerank_gate_ratio, or badge_metric!).
    struct Stage1CacheKey {
        uint16_t item_id = 0u;
        Domain::Replace::SuggestionFilterMode hard_filter =
            Domain::Replace::SuggestionFilterMode::None;
        uint32_t min_score_quantized = 15000u;
        uint32_t affinity_strength_quantized = 10000u;
        int32_t color_shape_bias_quantized = 0;

        [[nodiscard]] bool operator==(const Stage1CacheKey&) const noexcept = default;
    };

    struct Stage1CacheKeyHash {
        [[nodiscard]] size_t operator()(const Stage1CacheKey& k) const noexcept {
            uint64_t h = Utils::kFnv64OffsetBasis;
            h = Utils::fnv1a64Mix(h, k.item_id);
            h = Utils::fnv1a64Mix(h, static_cast<uint64_t>(k.hard_filter));
            h = Utils::fnv1a64Mix(h, k.min_score_quantized);
            h = Utils::fnv1a64Mix(h, k.affinity_strength_quantized);
            h = Utils::fnv1a64Mix(
                h, static_cast<uint64_t>(static_cast<uint32_t>(k.color_shape_bias_quantized)));
            return static_cast<size_t>(h);
        }
    };

    static constexpr uint32_t kInvalidEntryIndex = 0xFFFF'FFFFu;
    static constexpr size_t kMaxResultCacheEntries = 256u;

    [[nodiscard]] bool epochsMatch(const VisualSimilarityContext& ctx) const noexcept;
    void rebuildEntryLookup() noexcept;
    void commitNormalizedEntries(
        std::vector<Domain::Replace::VisualIndexEntrySnapshot>&& clean_entries,
        bool from_cache);

    [[nodiscard]] std::vector<Domain::Replace::SimilarItemMatch>
    findSimilarOklabV2(const VisualSimilarityContext& ctx,
                       const Domain::Replace::SimilarItemsQuery& query,
                       const Domain::Replace::VisualIndexEntrySnapshot& source_entry);

    std::vector<Domain::Replace::VisualIndexEntrySnapshot> entries_;
    std::vector<uint32_t> id_to_entry_index_;
    SemanticFlagTable semantic_flags_;
    SmartMetaTable smart_meta_;

    std::unordered_map<Stage1CacheKey,
                       std::vector<Stage1RichCandidate>,
                       Stage1CacheKeyHash>
        stage1_pool_cache_;

    size_t last_rerank_gate_count_ = 0u;

    // Epoch, identity & completion state
    bool has_epoch_ = false;
    const Domain::ItemDefinitionStore* indexed_item_store_ = nullptr;
    const IO::ISpriteSource* indexed_sprite_source_ = nullptr;
    uint64_t indexed_catalog_epoch_ = 0u;
    uint64_t indexed_brush_epoch_ = 0u;
    bool indexed_ = false;
    bool loaded_from_cache_ = false;
    uint32_t completed_item_count_ = 0u;

    std::unique_ptr<BackgroundJobState> bg_job_;
};

} // namespace MapEditor::Services::Replace
