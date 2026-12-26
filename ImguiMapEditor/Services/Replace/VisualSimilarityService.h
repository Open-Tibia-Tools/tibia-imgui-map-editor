#pragma once

#include "Domain/Replace/ReplaceTypes.h"
#include "Services/Replace/SemanticFlagTable.h"
#include "Services/Replace/SmartMetaTable.h"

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
 *   - P08 OKLab Hybrid (`Balanced` / `ColorPalette` / `ShapeOnly`)
 *   - 10-stage Redux property filter + 16-bit `kSemanticFlags`
 *   - Synchronous/incremental indexing (`indexAll`, `stepIndexingCount`, `stepIndexing`)
 *   - P09 background `std::jthread` worker pool + asset-hash-keyed binary disk cache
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

    // P09 Background indexing & hash-keyed binary disk cache
    bool startBackgroundIndexing(const VisualSimilarityContext& ctx);
    bool pollBackgroundIndexing();
    void stopBackgroundIndexing();

    // Similarity query (Q8-safe result cache)
    [[nodiscard]] std::vector<Domain::Replace::SimilarItemMatch>
    findSimilar(const VisualSimilarityContext& ctx,
                const Domain::Replace::SimilarItemsQuery& query);

    // Single-item extraction & read-only index inspection
    [[nodiscard]] std::optional<Domain::Replace::VisualIndexEntrySnapshot>
    calculateItemData(const VisualSimilarityContext& ctx,
                      uint16_t item_id) const;

    [[nodiscard]] const Domain::Replace::VisualIndexEntrySnapshot*
    findEntry(uint16_t item_id) const noexcept;

    [[nodiscard]] const std::vector<Domain::Replace::VisualIndexEntrySnapshot>&
    getIndexedEntries() const noexcept {
        return entries_;
    }

private:
    struct BackgroundJobState;

    struct ResultCacheKey {
        uint16_t item_id = 0;
        Domain::Replace::SuggestionFilterMode filter_mode =
            Domain::Replace::SuggestionFilterMode::None;
        Domain::Replace::SimilarityProfile profile =
            Domain::Replace::SimilarityProfile::ReduxClassic;
        uint32_t min_score_quantized = 55000u;
        uint64_t tuning_hash = 0u;

        [[nodiscard]] bool operator==(const ResultCacheKey&) const noexcept = default;
    };

    struct ResultCacheKeyHash {
        [[nodiscard]] size_t operator()(const ResultCacheKey& key) const noexcept {
            const uint64_t packed =
                static_cast<uint64_t>(key.item_id) |
                (static_cast<uint64_t>(key.filter_mode) << 16u) |
                (static_cast<uint64_t>(key.profile) << 20u) |
                (static_cast<uint64_t>(key.min_score_quantized) << 24u);
            return std::hash<uint64_t>{}(
                packed ^ (key.tuning_hash * 0x9E3779B97F4A7C15ULL));
        }
    };

    static constexpr uint32_t kInvalidEntryIndex = 0xFFFF'FFFFu;
    static constexpr size_t kMaxResultCacheEntries = 256u;

    [[nodiscard]] bool epochsMatch(const VisualSimilarityContext& ctx) const noexcept;
    void ensureEpochAndSyncPlan(const VisualSimilarityContext& ctx);
    void rebuildEntryLookup() noexcept;
    void finalizeEntries(std::vector<Domain::Replace::VisualIndexEntrySnapshot>&& items,
                         bool from_cache);

    std::vector<Domain::Replace::VisualIndexEntrySnapshot> entries_;
    std::vector<uint32_t> id_to_entry_index_;
    SemanticFlagTable semantic_flags_;
    SmartMetaTable smart_meta_;

    std::unordered_map<ResultCacheKey,
                       std::vector<Domain::Replace::SimilarItemMatch>,
                       ResultCacheKeyHash>
        result_cache_;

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
