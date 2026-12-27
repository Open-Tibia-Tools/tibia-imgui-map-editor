#include "Services/Replace/VisualSimilarityService.h"

#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "IO/ISpriteSource.h"
#include "IO/VisualIndexCacheCodec.h"
#include "Services/Replace/VisualFeatureExtractor.h"
#include "Utils/PathUtf8.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <exception>
#include <limits>
#include <stop_token>
#include <thread>
#include <utility>
#include <vector>

#include <spdlog/spdlog.h>

namespace MapEditor::Services::Replace {
namespace {

using Domain::Replace::OklabTuningParams;
using Domain::Replace::SimilarItemMatch;
using Domain::Replace::SimilarItemsQuery;
using Domain::Replace::SuggestionFilterMode;
using Domain::Replace::VisualIndexEntrySnapshot;

constexpr size_t kWorkerChunkSize = 32u;
constexpr size_t kMaxBackgroundWorkers = 8u;

// Compact projection of Domain::ItemType containing only the geometry,
// animation, lighting, flag, and sprite-ID fields read by rasterizeItemSprite()
// and extractItemFeatures(). Avoids cloning per-item metadata strings on the
// main thread before handing work to background workers.
template <typename Dst, typename Src>
void copyRasterFields(Dst& dst, Src&& src) {
    dst.server_id = src.server_id;
    dst.client_id = src.client_id;
    dst.group = src.group;
    dst.flags = src.flags;
    dst.width = src.width;
    dst.height = src.height;
    dst.layers = src.layers;
    dst.pattern_x = src.pattern_x;
    dst.pattern_y = src.pattern_y;
    dst.pattern_z = src.pattern_z;
    dst.frames = src.frames;
    dst.light_level = src.light_level;
    dst.elevation = src.elevation;
    dst.animate_always = src.animate_always;
    dst.has_animation_data = src.has_animation_data;
    dst.sprite_ids = std::forward<Src>(src).sprite_ids;
}

struct RasterWorkItem {
    uint32_t server_id = 0u;
    uint32_t client_id = 0u;
    Domain::ItemGroup group = Domain::ItemGroup::None;
    Domain::ItemFlag flags = Domain::ItemFlag::None;
    uint8_t width = 1u;
    uint8_t height = 1u;
    uint8_t layers = 1u;
    uint8_t pattern_x = 1u;
    uint8_t pattern_y = 1u;
    uint8_t pattern_z = 1u;
    uint8_t frames = 1u;
    uint8_t light_level = 0u;
    uint16_t elevation = 0u;
    bool animate_always = false;
    bool has_animation_data = false;
    std::vector<uint32_t> sprite_ids;

    [[nodiscard]] static RasterWorkItem fromItemType(const Domain::ItemType& src) {
        RasterWorkItem work;
        copyRasterFields(work, src);
        return work;
    }

    [[nodiscard]] Domain::ItemType intoItemType() && {
        Domain::ItemType item;
        copyRasterFields(item, std::move(*this));
        return item;
    }
};

[[nodiscard]] std::vector<VisualIndexEntrySnapshot>
normalizeAndDeduplicateEntries(std::vector<VisualIndexEntrySnapshot>&& items) {
    std::sort(items.begin(), items.end(),
              [](const auto& a, const auto& b) noexcept {
                  return a.item_id < b.item_id;
              });
    std::vector<VisualIndexEntrySnapshot> clean;
    clean.reserve(items.size());
    for (auto& entry : items) {
        if (!isValidVisualEntry(entry)) {
            continue;
        }
        if (!clean.empty() && clean.back().item_id == entry.item_id) {
            clean.back() = std::move(entry);
        } else {
            clean.push_back(std::move(entry));
        }
    }
    return clean;
}

[[nodiscard]] std::vector<uint16_t> collectIndexableItemIds(
    const Domain::ItemDefinitionStore& store) {
    const uint32_t max_id = std::min<uint32_t>(store.getMaxServerId(), 0xFFFFu);
    std::vector<uint16_t> ids;
    ids.reserve(store.getItemTypes().size());
    for (uint32_t id = 1u; id <= max_id; ++id) {
        const Domain::ItemType* def = store.getItemTypeByServerId(id);
        if (def && def->client_id != 0u) {
            ids.push_back(static_cast<uint16_t>(id));
        }
    }
    return ids;
}

[[nodiscard]] double resolveOklabMinScore(const SimilarItemsQuery& query,
                                          const OklabTuningParams& tuning) noexcept {
    const double raw =
        (query.min_score.has_value() && std::isfinite(*query.min_score))
            ? *query.min_score
            : static_cast<double>(tuning.min_score);
    return std::isfinite(raw) ? std::clamp(raw, 0.0, 1.0)
                              : Domain::Replace::kDefaultOklabMinScore;
}

} // namespace

struct VisualSimilarityService::BackgroundJobState {
    std::shared_ptr<IO::ISpriteSource> sprite_source;
    std::vector<RasterWorkItem> work_items;
    std::vector<VisualIndexEntrySnapshot> finalized_entries;
    std::atomic<uint32_t> indexed_count{0u};
    std::atomic<bool> completed{false};
    std::atomic<bool> failed{false};
    uint32_t total_count = 0u;
    uint64_t content_fingerprint = 0u;
    std::filesystem::path cache_dir;
    bool enable_disk_cache = true;
    bool loaded_from_cache = false;
    std::jthread coordinator;

    void run(std::stop_token stop_token);
};

void VisualSimilarityService::BackgroundJobState::run(std::stop_token stop_token) {
    struct CompletionGuard {
        std::atomic<bool>& completed;
        ~CompletionGuard() noexcept {
            completed.store(true, std::memory_order_release);
        }
    } done_guard{completed};

    try {
        const bool use_cache =
            enable_disk_cache && !cache_dir.empty() && content_fingerprint != 0u;
        const std::filesystem::path cache_path =
            use_cache ? IO::VisualIndexCacheCodec::cacheFilePathForFingerprint(
                            cache_dir, content_fingerprint)
                      : std::filesystem::path{};

        // Step 1: Attempt warm load from binary disk cache off the UI thread.
        if (use_cache && !stop_token.stop_requested()) {
            if (auto snapshot = IO::VisualIndexCacheCodec::loadFromFile(
                    cache_path, content_fingerprint, kVisualIndexScorerFlags)) {
                work_items.clear();
                work_items.shrink_to_fit();
                if (stop_token.stop_requested()) {
                    return;
                }
                finalized_entries =
                    normalizeAndDeduplicateEntries(std::move(snapshot->entries));
                loaded_from_cache = true;
                indexed_count.store(total_count, std::memory_order_relaxed);
                spdlog::info("[VisualSimilarity] Loaded {} items from binary cache '{}'",
                             finalized_entries.size(), Utils::fromUtf8Path(cache_path));
                return;
            }
        }

        if (stop_token.stop_requested() || work_items.empty()) {
            return;
        }

        // Step 2: Cache miss — extract visual features in parallel across workers.
        const unsigned int hw = std::thread::hardware_concurrency();
        const size_t desired_workers = std::clamp<size_t>(
            hw == 0u ? 4u : static_cast<size_t>(hw), 1u, kMaxBackgroundWorkers);
        const size_t worker_count = std::min(desired_workers, work_items.size());

        std::vector<std::vector<VisualIndexEntrySnapshot>> worker_outputs(worker_count);
        std::atomic<size_t> next_index{0u};
        const size_t total = work_items.size();

        auto runWorker = [&](size_t worker_idx) noexcept {
            try {
                std::unique_ptr<IO::ISpriteSource> local_reader =
                    sprite_source->createThreadLocalReader();
                IO::ISpriteSource& reader =
                    local_reader ? *local_reader : *sprite_source;

                auto& out = worker_outputs[worker_idx];
                out.reserve((total / std::max<size_t>(1u, worker_count)) + kWorkerChunkSize);

                while (!stop_token.stop_requested() &&
                       !failed.load(std::memory_order_relaxed)) {
                    const size_t start =
                        next_index.fetch_add(kWorkerChunkSize, std::memory_order_relaxed);
                    if (start >= total) {
                        break;
                    }
                    const size_t end = std::min(start + kWorkerChunkSize, total);
                    for (size_t i = start;
                         i < end && !stop_token.stop_requested() &&
                         !failed.load(std::memory_order_relaxed);
                         ++i) {
                        const Domain::ItemType item = std::move(work_items[i]).intoItemType();
                        if (auto entry = extractItemFeatures(item, reader)) {
                            out.push_back(std::move(*entry));
                        }
                        indexed_count.fetch_add(1u, std::memory_order_relaxed);
                    }
                }
            } catch (const std::exception& e) {
                failed.store(true, std::memory_order_release);
                spdlog::error("[VisualSimilarity] Background worker {} failed: {}",
                              worker_idx, e.what());
            } catch (...) {
                failed.store(true, std::memory_order_release);
                spdlog::error("[VisualSimilarity] Background worker {} failed with unknown exception.",
                              worker_idx);
            }
        };

        {
            std::vector<std::jthread> helpers;
            helpers.reserve(worker_count > 1u ? worker_count - 1u : 0u);
            for (size_t idx = 1u; idx < worker_count; ++idx) {
                helpers.emplace_back([&, idx]() { runWorker(idx); });
            }
            runWorker(0u);
        }

        work_items.clear();
        work_items.shrink_to_fit();

        if (stop_token.stop_requested() || failed.load(std::memory_order_acquire)) {
            return;
        }

        // Step 3: Sort, deduplicate, and save binary cache atomically off the UI thread.
        size_t total_entries = 0u;
        for (const auto& bucket : worker_outputs) {
            total_entries += bucket.size();
        }
        std::vector<VisualIndexEntrySnapshot> merged;
        merged.reserve(total_entries);
        for (auto& bucket : worker_outputs) {
            for (auto& entry : bucket) {
                merged.push_back(std::move(entry));
            }
        }
        worker_outputs.clear();

        std::vector<VisualIndexEntrySnapshot> normalized =
            normalizeAndDeduplicateEntries(std::move(merged));

        if (use_cache && !stop_token.stop_requested()) {
            Domain::Replace::VisualIndexSnapshot snapshot;
            snapshot.header.schema_version = Domain::Replace::kVisualIndexCacheSchemaVersion;
            snapshot.header.scorer_flags = kVisualIndexScorerFlags;
            snapshot.header.content_fingerprint = content_fingerprint;
            snapshot.header.item_count = static_cast<uint32_t>(normalized.size());
            snapshot.entries = std::move(normalized);

            IO::VisualIndexCacheCodec::ensureCacheReadme(cache_dir);
            const auto write_res =
                IO::VisualIndexCacheCodec::saveToFile(cache_path, snapshot);
            if (!write_res.ok) {
                spdlog::warn("[VisualSimilarity] Failed to save cache '{}': {}",
                             Utils::fromUtf8Path(cache_path), write_res.error);
            }
            normalized = std::move(snapshot.entries);
        }

        finalized_entries = std::move(normalized);
    } catch (const std::exception& e) {
        failed.store(true, std::memory_order_release);
        spdlog::error("[VisualSimilarity] Background indexing failed: {}", e.what());
    } catch (...) {
        failed.store(true, std::memory_order_release);
        spdlog::error("[VisualSimilarity] Background indexing failed with unknown exception.");
    }
}

VisualSimilarityService::VisualSimilarityService() = default;
VisualSimilarityService::~VisualSimilarityService() { stopBackgroundIndexing(); }

uint64_t VisualSimilarityService::computeClientAssetFingerprint(
    const Domain::ItemDefinitionStore* item_store,
    const IO::ISpriteSource* sprite_source) noexcept {
    return Services::Replace::computeClientAssetFingerprint(item_store, sprite_source);
}

bool VisualSimilarityService::epochsMatch(const VisualSimilarityContext& ctx) const noexcept {
    return has_epoch_ &&
           indexed_item_store_ == ctx.item_store &&
           indexed_sprite_source_ == ctx.sprite_source.get() &&
           indexed_catalog_epoch_ == ctx.catalog_epoch &&
           indexed_brush_epoch_ == ctx.brush_epoch;
}

void VisualSimilarityService::reset() {
    stopBackgroundIndexing();
    entries_.clear();
    id_to_entry_index_.clear();
    semantic_flags_.clear();
    smart_meta_.clear();
    stage1_pool_cache_.clear();
    stage1_compute_count_ = 0u;
    last_rerank_gate_count_ = 0u;
    sync_work_ids_.clear();
    sync_cursor_ = 0u;
    sync_initialized_ = false;
    sync_indexed_count_ = 0u;
    sync_total_count_ = 0u;
    has_epoch_ = false;
    indexed_item_store_ = nullptr;
    indexed_sprite_source_ = nullptr;
    indexed_catalog_epoch_ = 0u;
    indexed_brush_epoch_ = 0u;
    indexed_ = false;
    loaded_from_cache_ = false;
}

void VisualSimilarityService::onClientUnloaded() { reset(); }

bool VisualSimilarityService::isIndexed(const VisualSimilarityContext& ctx) const noexcept {
    return indexed_ && !bg_job_ && epochsMatch(ctx);
}

bool VisualSimilarityService::isBackgroundIndexing() const noexcept {
    return bg_job_ != nullptr;
}

Domain::Replace::VisualIndexingProgress
VisualSimilarityService::getIndexingProgress() const noexcept {
    if (bg_job_) {
        return {.indexed = std::min(bg_job_->indexed_count.load(std::memory_order_relaxed),
                                    bg_job_->total_count),
                .total = bg_job_->total_count,
                .finished = false,
                .loaded_from_cache = false};
    }
    return {.indexed = sync_indexed_count_,
            .total = sync_total_count_,
            .finished = indexed_,
            .loaded_from_cache = loaded_from_cache_};
}

void VisualSimilarityService::rebuildEntryLookup() noexcept {
    uint16_t max_id = 0u;
    for (const auto& entry : entries_) {
        max_id = std::max(max_id, entry.item_id);
    }
    id_to_entry_index_.assign(static_cast<size_t>(max_id) + 1u, kInvalidEntryIndex);
    for (size_t i = 0u; i < entries_.size(); ++i) {
        id_to_entry_index_[entries_[i].item_id] = static_cast<uint32_t>(i);
    }
}

void VisualSimilarityService::commitNormalizedEntries(
    std::vector<VisualIndexEntrySnapshot>&& clean_entries, bool from_cache) {
    entries_ = std::move(clean_entries);
    rebuildEntryLookup();
    stage1_pool_cache_.clear();
    indexed_ = true;
    loaded_from_cache_ = from_cache;
}

void VisualSimilarityService::finalizeEntries(
    std::vector<VisualIndexEntrySnapshot>&& items, bool from_cache) {
    commitNormalizedEntries(normalizeAndDeduplicateEntries(std::move(items)), from_cache);
}

void VisualSimilarityService::ensureEpochAndSyncPlan(const VisualSimilarityContext& ctx) {
    if (has_epoch_ && !epochsMatch(ctx)) {
        reset();
    }
    if (bg_job_) {
        stopBackgroundIndexing();
    }
    if (!has_epoch_) {
        has_epoch_ = true;
        indexed_item_store_ = ctx.item_store;
        indexed_sprite_source_ = ctx.sprite_source.get();
        indexed_catalog_epoch_ = ctx.catalog_epoch;
        indexed_brush_epoch_ = ctx.brush_epoch;
    }
    semantic_flags_.ensureBuilt(ctx.item_store, ctx.brush_registry,
                                ctx.catalog_epoch, ctx.brush_epoch);
    smart_meta_.ensureBuilt(ctx.item_store, semantic_flags_, ctx.brush_registry,
                            ctx.catalog_epoch, ctx.brush_epoch);
    if (!sync_initialized_ && !indexed_) {
        sync_work_ids_ = collectIndexableItemIds(*ctx.item_store);
        sync_cursor_ = 0u;
        sync_indexed_count_ = 0u;
        sync_total_count_ = static_cast<uint32_t>(sync_work_ids_.size());
        entries_.clear();
        entries_.reserve(sync_work_ids_.size());
        id_to_entry_index_.clear();
        stage1_pool_cache_.clear();
        sync_initialized_ = true;
    }
}

bool VisualSimilarityService::stepSyncIndexing(
    const VisualSimilarityContext& ctx,
    size_t max_items,
    std::optional<std::chrono::microseconds> budget) {
    if (!ctx.item_store || !ctx.sprite_source) {
        reset();
        return false;
    }
    ensureEpochAndSyncPlan(ctx);
    if (indexed_) {
        return false;
    }

    const auto start_time = std::chrono::steady_clock::now();
    size_t processed = 0u;
    while (processed < max_items && sync_cursor_ < sync_work_ids_.size()) {
        const uint16_t item_id = sync_work_ids_[sync_cursor_++];
        if (const Domain::ItemType* def = ctx.item_store->getItemTypeByServerId(item_id)) {
            if (auto extracted = extractItemFeatures(*def, *ctx.sprite_source)) {
                entries_.push_back(std::move(*extracted));
            }
        }
        ++sync_indexed_count_;
        ++processed;
        if (budget.has_value()) {
            if (*budget <= std::chrono::microseconds::zero()) {
                break;
            }
            if ((processed & 7u) == 0u &&
                (std::chrono::steady_clock::now() - start_time) >= *budget) {
                break;
            }
        }
    }

    if (sync_cursor_ >= sync_work_ids_.size()) {
        finalizeEntries(std::move(entries_), /*from_cache=*/false);
        sync_work_ids_.clear();
        sync_work_ids_.shrink_to_fit();
        return false;
    }
    return true;
}

bool VisualSimilarityService::stepIndexingCount(const VisualSimilarityContext& ctx, size_t count) {
    return stepSyncIndexing(ctx, std::max<size_t>(1u, count), std::nullopt);
}

bool VisualSimilarityService::stepIndexing(const VisualSimilarityContext& ctx,
                                           std::chrono::microseconds budget) {
    return stepSyncIndexing(ctx, std::numeric_limits<size_t>::max(), budget);
}

void VisualSimilarityService::indexAll(const VisualSimilarityContext& ctx) {
    if (!ctx.item_store || !ctx.sprite_source) {
        reset();
        return;
    }
    while (stepIndexingCount(ctx, 512u)) {}
}

bool VisualSimilarityService::startBackgroundIndexing(const VisualSimilarityContext& ctx) {
    if (!ctx.item_store || !ctx.sprite_source) {
        reset();
        return false;
    }
    if (has_epoch_ && !epochsMatch(ctx)) {
        reset();
    }
    if (indexed_ && epochsMatch(ctx)) {
        return false;
    }
    if (bg_job_ && epochsMatch(ctx)) {
        return true;
    }

    has_epoch_ = true;
    indexed_item_store_ = ctx.item_store;
    indexed_sprite_source_ = ctx.sprite_source.get();
    indexed_catalog_epoch_ = ctx.catalog_epoch;
    indexed_brush_epoch_ = ctx.brush_epoch;
    semantic_flags_.ensureBuilt(ctx.item_store, ctx.brush_registry,
                                ctx.catalog_epoch, ctx.brush_epoch);
    smart_meta_.ensureBuilt(ctx.item_store, semantic_flags_, ctx.brush_registry,
                            ctx.catalog_epoch, ctx.brush_epoch);

    const auto ids = collectIndexableItemIds(*ctx.item_store);
    if (ids.empty()) {
        finalizeEntries({}, /*from_cache=*/false);
        sync_total_count_ = 0u;
        sync_indexed_count_ = 0u;
        return false;
    }

    const uint64_t fingerprint =
        computeClientAssetFingerprint(ctx.item_store, ctx.sprite_source.get());

    auto job = std::make_unique<BackgroundJobState>();
    job->sprite_source = ctx.sprite_source;
    job->content_fingerprint = fingerprint;
    job->cache_dir = ctx.cache_dir;
    job->enable_disk_cache = ctx.enable_disk_cache;
    job->work_items.reserve(ids.size());
    for (const uint16_t id : ids) {
        if (const Domain::ItemType* def = ctx.item_store->getItemTypeByServerId(id)) {
            job->work_items.push_back(RasterWorkItem::fromItemType(*def));
        }
    }
    job->total_count = static_cast<uint32_t>(job->work_items.size());

    BackgroundJobState* job_ptr = job.get();
    job->coordinator = std::jthread([job_ptr](std::stop_token stop_token) {
        job_ptr->run(stop_token);
    });

    sync_work_ids_.clear();
    sync_initialized_ = false;
    sync_indexed_count_ = 0u;
    sync_total_count_ = job->total_count;
    bg_job_ = std::move(job);
    return true;
}

bool VisualSimilarityService::pollBackgroundIndexing() {
    if (!bg_job_ || !bg_job_->completed.load(std::memory_order_acquire)) {
        return false;
    }

    if (bg_job_->coordinator.joinable()) {
        bg_job_->coordinator.join();
    }
    if (bg_job_->coordinator.get_stop_token().stop_requested() ||
        bg_job_->failed.load(std::memory_order_acquire)) {
        bg_job_.reset();
        return false;
    }

    const uint32_t total_items = bg_job_->total_count;
    const bool from_cache = bg_job_->loaded_from_cache;
    std::vector<VisualIndexEntrySnapshot> ready = std::move(bg_job_->finalized_entries);
    bg_job_.reset();

    commitNormalizedEntries(std::move(ready), from_cache);
    sync_total_count_ =
        from_cache ? static_cast<uint32_t>(entries_.size()) : total_items;
    sync_indexed_count_ = sync_total_count_;
    return true;
}

void VisualSimilarityService::stopBackgroundIndexing() {
    if (!bg_job_) {
        return;
    }
    bg_job_->coordinator.request_stop();
    if (bg_job_->coordinator.joinable()) {
        bg_job_->coordinator.join();
    }
    bg_job_.reset();
}

const VisualIndexEntrySnapshot*
VisualSimilarityService::findEntry(uint16_t item_id) const noexcept {
    if (item_id >= id_to_entry_index_.size()) return nullptr;
    const uint32_t idx = id_to_entry_index_[item_id];
    return (idx == kInvalidEntryIndex || idx >= entries_.size()) ? nullptr : &entries_[idx];
}

std::optional<VisualIndexEntrySnapshot>
VisualSimilarityService::calculateItemData(const VisualSimilarityContext& ctx,
                                           uint16_t item_id) const {
    if (!ctx.item_store || !ctx.sprite_source) return std::nullopt;
    const Domain::ItemType* def = ctx.item_store->getItemTypeByServerId(item_id);
    return def ? extractItemFeatures(*def, *ctx.sprite_source) : std::nullopt;
}

std::vector<SimilarItemMatch>
VisualSimilarityService::findSimilarOklabV2(
    const VisualSimilarityContext& ctx,
    const SimilarItemsQuery& query,
    const VisualIndexEntrySnapshot& source_entry) {
    OklabTuningParams effective_tuning = query.oklab_tuning;
    const SuggestionFilterMode effective_filter =
        (effective_tuning.hard_filter != SuggestionFilterMode::None)
            ? effective_tuning.hard_filter
            : query.filter_mode;
    const double min_score = resolveOklabMinScore(query, effective_tuning);
    effective_tuning.min_score = static_cast<float>(min_score);

    const float clamped_aff =
        std::isfinite(effective_tuning.class_affinity_strength)
            ? std::clamp(effective_tuning.class_affinity_strength, 0.0f, 1.5f)
            : 1.0f;
    const float clamped_bias =
        std::isfinite(effective_tuning.color_shape_bias)
            ? std::clamp(effective_tuning.color_shape_bias, -1.0f, 1.0f)
            : 0.0f;

    const Stage1CacheKey stage1_key{
        .item_id = query.item_id,
        .hard_filter = effective_filter,
        .min_score_quantized = static_cast<uint32_t>(std::llround(min_score * 100000.0)),
        .affinity_strength_quantized =
            static_cast<uint32_t>(std::llround(static_cast<double>(clamped_aff) * 10000.0)),
        .color_shape_bias_quantized =
            static_cast<int32_t>(std::llround(static_cast<double>(clamped_bias) * 10000.0)),
    };

    // Stage-2 instant re-rank (< 0.05 ms) on cached top-300 Stage-1 pool.
    if (query.max_results <= Domain::Replace::kDefaultSimilarLimit) {
        if (const auto it = stage1_pool_cache_.find(stage1_key);
            it != stage1_pool_cache_.end()) {
            auto reranked = rerankStage1CandidatesWithStats(
                it->second, effective_tuning, query.max_results);
            last_rerank_gate_count_ = reranked.primary_gate_count;
            return std::move(reranked.matches);
        }
    }

    // Stage-1 catalog retrieval scan.
    ++stage1_compute_count_;
    const SmartMetaEntry* src_meta = smart_meta_.find(query.item_id);
    const PreparedVisualQuery prepared =
        prepareOklabQuery(source_entry, src_meta, effective_tuning);

    std::vector<Stage1RichCandidate> candidates;
    candidates.reserve(256u);

    for (const auto& target : entries_) {
        if (target.item_id == query.item_id || !isValidVisualEntry(target)) continue;
        if (effective_filter != SuggestionFilterMode::None &&
            !matchesSuggestionFilter(query.item_id, target.item_id, effective_filter,
                                     *ctx.item_store, semantic_flags_, source_entry, target)) {
            continue;
        }
        const SmartMetaEntry* tgt_meta = src_meta ? smart_meta_.find(target.item_id) : nullptr;
        const VisualCandidateScore sc =
            scoreOklabCandidate(prepared, target, tgt_meta, min_score);
        if (sc.s_stage1 > 0.0 && sc.s_stage1 >= min_score) {
            candidates.push_back(Stage1RichCandidate{
                .item_id = target.item_id,
                .s_stage1 = static_cast<float>(sc.s_stage1),
                .s_visual = static_cast<float>(sc.s_visual),
                .s_shape = static_cast<float>(sc.s_shape),
                .s_color = static_cast<float>(sc.s_color),
                .s_name = static_cast<float>(sc.s_name),
                .m_domain = static_cast<float>(sc.m_domain),
                .archetype = sc.tgt_archetype,
                .class_tier = sc.class_tier,
            });
        }
    }

    const size_t keep = std::min(
        std::max(query.max_results, Domain::Replace::kDefaultSimilarLimit),
        candidates.size());
    std::partial_sort(
        candidates.begin(),
        candidates.begin() + static_cast<std::ptrdiff_t>(keep),
        candidates.end(),
        [](const Stage1RichCandidate& a, const Stage1RichCandidate& b) noexcept {
            const int64_t sa = static_cast<int64_t>(a.s_stage1 * 100000.0 + 0.5);
            const int64_t sb = static_cast<int64_t>(b.s_stage1 * 100000.0 + 0.5);
            return sa != sb ? sa > sb : a.item_id < b.item_id;
        });
    candidates.resize(keep);

    if (stage1_pool_cache_.size() >= kMaxResultCacheEntries) stage1_pool_cache_.clear();
    const size_t cache_len = std::min(candidates.size(), Domain::Replace::kDefaultSimilarLimit);
    stage1_pool_cache_.insert_or_assign(
        stage1_key,
        std::vector<Stage1RichCandidate>(
            candidates.begin(),
            candidates.begin() + static_cast<std::ptrdiff_t>(cache_len)));

    auto reranked = rerankStage1CandidatesWithStats(
        candidates, effective_tuning, query.max_results);
    last_rerank_gate_count_ = reranked.primary_gate_count;
    return std::move(reranked.matches);
}

std::vector<SimilarItemMatch>
VisualSimilarityService::findSimilar(const VisualSimilarityContext& ctx,
                                     const SimilarItemsQuery& query) {
    if (!ctx.item_store || query.max_results == 0u) {
        last_rerank_gate_count_ = 0u;
        return {};
    }
    if (!epochsMatch(ctx)) {
        if (has_epoch_) reset();
        last_rerank_gate_count_ = 0u;
        return {};
    }
    if (!indexed_) {
        last_rerank_gate_count_ = 0u;
        return {};
    }

    semantic_flags_.ensureBuilt(ctx.item_store, ctx.brush_registry,
                                ctx.catalog_epoch, ctx.brush_epoch);
    smart_meta_.ensureBuilt(ctx.item_store, semantic_flags_, ctx.brush_registry,
                            ctx.catalog_epoch, ctx.brush_epoch);

    std::optional<VisualIndexEntrySnapshot> fallback_source;
    const VisualIndexEntrySnapshot* source_entry = findEntry(query.item_id);
    if (!source_entry && ctx.sprite_source) {
        if (const Domain::ItemType* def = ctx.item_store->getItemTypeByServerId(query.item_id)) {
            fallback_source = extractItemFeatures(*def, *ctx.sprite_source);
            if (fallback_source) source_entry = &(*fallback_source);
        }
    }
    if (!source_entry || !isValidVisualEntry(*source_entry)) {
        last_rerank_gate_count_ = 0u;
        return {};
    }

    return findSimilarOklabV2(ctx, query, *source_entry);
}

} // namespace MapEditor::Services::Replace
