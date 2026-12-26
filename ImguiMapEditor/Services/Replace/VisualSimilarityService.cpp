#include "Services/Replace/VisualSimilarityService.h"

#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "IO/ISpriteSource.h"
#include "IO/VisualIndexCacheCodec.h"
#include "Services/Replace/VisualFeatureExtractor.h"
#include "Utils/PathUtf8.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <stop_token>
#include <thread>
#include <utility>
#include <vector>

#include <spdlog/spdlog.h>

namespace MapEditor::Services::Replace {
namespace {

constexpr size_t kWorkerChunkSize = 32u;
constexpr size_t kMaxBackgroundWorkers = 8u;

[[nodiscard]] Domain::ItemType makeRasterWorkItemCopy(const Domain::ItemType& src) {
    Domain::ItemType copy;
    copy.server_id = src.server_id;
    copy.client_id = src.client_id;
    copy.group = src.group;
    copy.flags = src.flags;
    copy.width = src.width;
    copy.height = src.height;
    copy.layers = src.layers;
    copy.pattern_x = src.pattern_x;
    copy.pattern_y = src.pattern_y;
    copy.pattern_z = src.pattern_z;
    copy.frames = src.frames;
    copy.light_level = src.light_level;
    copy.has_animation_data = src.has_animation_data;
    copy.elevation = src.elevation;
    copy.sprite_ids = src.sprite_ids;
    return copy;
}

[[nodiscard]] uint64_t hashOklabTuningParams(
    const Domain::Replace::OklabTuningParams& p) noexcept {
    constexpr uint64_t kFnvOffset = 14695981039346656037ULL;
    constexpr uint64_t kFnvPrime = 1099511628211ULL;
    uint64_t h = kFnvOffset;
    const auto mixU32 = [&](uint32_t v) noexcept {
        for (unsigned shift = 0u; shift < 32u; shift += 8u) {
            h ^= static_cast<uint64_t>((v >> shift) & 0xFFu);
            h *= kFnvPrime;
        }
    };
    const auto mixFloat = [&](float f) noexcept {
        if (!std::isfinite(f) || f == 0.0f) {
            f = 0.0f;
        }
        mixU32(std::bit_cast<uint32_t>(f));
    };

    mixFloat(p.min_score);
    mixU32(p.separate_opaque_classes ? 1u : 0u);
    mixFloat(p.quasi_opaque_fill_ratio);
    mixFloat(p.trans_silhouette_weight);
    mixFloat(p.trans_color_weight);
    mixFloat(p.trans_structure_weight);
    mixFloat(p.trans_attributes_weight);
    mixFloat(p.trans_name_weight);
    mixFloat(p.opaque_color_weight);
    mixFloat(p.opaque_structure_weight);
    mixFloat(p.opaque_attributes_weight);
    mixFloat(p.opaque_name_weight);
    mixFloat(p.attr_footprint_weight);
    mixFloat(p.attr_physical_flags_weight);
    mixFloat(p.attr_brush_category_weight);
    mixFloat(p.attr_container_weight);
    mixFloat(p.attr_combat_weight);
    mixFloat(p.attr_ground_speed_weight);
    return h;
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

} // namespace

struct VisualSimilarityService::BackgroundJobState {
    std::shared_ptr<IO::ISpriteSource> sprite_source;
    std::vector<Domain::ItemType> work_items;
    std::vector<std::vector<Domain::Replace::VisualIndexEntrySnapshot>> worker_outputs;
    std::vector<std::jthread> workers;
    std::atomic<size_t> next_index{0u};
    std::atomic<uint32_t> indexed_count{0u};
    std::atomic<size_t> active_workers{0u};
    uint32_t total_count = 0u;
    uint64_t content_fingerprint = 0u;
    std::filesystem::path cache_dir;
    bool enable_disk_cache = true;
    bool cancelled = false;
};

VisualSimilarityService::VisualSimilarityService() = default;

VisualSimilarityService::~VisualSimilarityService() {
    stopBackgroundIndexing();
}

uint64_t VisualSimilarityService::computeClientAssetFingerprint(
    const Domain::ItemDefinitionStore* item_store,
    const IO::ISpriteSource* sprite_source) noexcept {
    return Services::Replace::computeClientAssetFingerprint(item_store, sprite_source);
}

bool VisualSimilarityService::epochsMatch(
    const VisualSimilarityContext& ctx) const noexcept {
    return has_epoch_ &&
           indexed_catalog_epoch_ == ctx.catalog_epoch &&
           indexed_brush_epoch_ == ctx.brush_epoch;
}

void VisualSimilarityService::reset() {
    stopBackgroundIndexing();
    entries_.clear();
    id_to_entry_index_.clear();
    semantic_flags_.clear();
    smart_meta_.clear();
    result_cache_.clear();
    sync_work_ids_.clear();
    sync_cursor_ = 0u;
    sync_initialized_ = false;
    sync_indexed_count_ = 0u;
    sync_total_count_ = 0u;
    has_epoch_ = false;
    indexed_catalog_epoch_ = 0u;
    indexed_brush_epoch_ = 0u;
    indexed_ = false;
    loaded_from_cache_ = false;
}

void VisualSimilarityService::onClientUnloaded() {
    reset();
}

bool VisualSimilarityService::isIndexed(
    const VisualSimilarityContext& ctx) const noexcept {
    return indexed_ && !bg_job_ && epochsMatch(ctx);
}

bool VisualSimilarityService::isBackgroundIndexing() const noexcept {
    return bg_job_ != nullptr;
}

Domain::Replace::VisualIndexingProgress
VisualSimilarityService::getIndexingProgress() const noexcept {
    if (bg_job_) {
        return Domain::Replace::VisualIndexingProgress{
            .indexed = std::min(bg_job_->indexed_count.load(std::memory_order_relaxed),
                                bg_job_->total_count),
            .total = bg_job_->total_count,
            .finished = false,
            .loaded_from_cache = false,
        };
    }
    return Domain::Replace::VisualIndexingProgress{
        .indexed = sync_indexed_count_,
        .total = sync_total_count_,
        .finished = indexed_,
        .loaded_from_cache = loaded_from_cache_,
    };
}

void VisualSimilarityService::rebuildEntryLookup() noexcept {
    uint16_t max_id = 0u;
    for (const auto& entry : entries_) {
        if (entry.item_id > max_id) {
            max_id = entry.item_id;
        }
    }
    id_to_entry_index_.assign(static_cast<size_t>(max_id) + 1u, kInvalidEntryIndex);
    for (size_t i = 0u; i < entries_.size(); ++i) {
        id_to_entry_index_[entries_[i].item_id] = static_cast<uint32_t>(i);
    }
}

void VisualSimilarityService::finalizeEntries(
    std::vector<Domain::Replace::VisualIndexEntrySnapshot>&& items,
    bool from_cache) {
    std::sort(items.begin(), items.end(),
              [](const auto& a, const auto& b) noexcept {
                  return a.item_id < b.item_id;
              });
    // Deduplicate by item_id while keeping valid entries only.
    std::vector<Domain::Replace::VisualIndexEntrySnapshot> clean;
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

    entries_ = std::move(clean);
    rebuildEntryLookup();
    result_cache_.clear();
    indexed_ = true;
    loaded_from_cache_ = from_cache;
}

void VisualSimilarityService::ensureEpochAndSyncPlan(
    const VisualSimilarityContext& ctx) {
    if (has_epoch_ && !epochsMatch(ctx)) {
        reset();
    }
    if (bg_job_) {
        stopBackgroundIndexing();
    }
    if (!has_epoch_) {
        has_epoch_ = true;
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
        result_cache_.clear();
        sync_initialized_ = true;
    }
}

bool VisualSimilarityService::stepIndexingCount(
    const VisualSimilarityContext& ctx,
    size_t count) {
    if (!ctx.item_store || !ctx.sprite_source) {
        reset();
        return false;
    }

    ensureEpochAndSyncPlan(ctx);
    if (indexed_) {
        return false;
    }

    const size_t batch = std::max<size_t>(1u, count);
    size_t processed = 0u;
    while (processed < batch && sync_cursor_ < sync_work_ids_.size()) {
        const uint16_t item_id = sync_work_ids_[sync_cursor_++];
        if (const Domain::ItemType* def =
                ctx.item_store->getItemTypeByServerId(item_id)) {
            if (auto extracted = extractItemFeatures(*def, *ctx.sprite_source)) {
                entries_.push_back(std::move(*extracted));
            }
        }
        ++sync_indexed_count_;
        ++processed;
    }

    if (sync_cursor_ >= sync_work_ids_.size()) {
        finalizeEntries(std::move(entries_), /*from_cache=*/false);
        sync_work_ids_.clear();
        sync_work_ids_.shrink_to_fit();
        return false;
    }
    return true;
}

bool VisualSimilarityService::stepIndexing(
    const VisualSimilarityContext& ctx,
    std::chrono::microseconds budget) {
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
    while (sync_cursor_ < sync_work_ids_.size()) {
        const uint16_t item_id = sync_work_ids_[sync_cursor_++];
        if (const Domain::ItemType* def =
                ctx.item_store->getItemTypeByServerId(item_id)) {
            if (auto extracted = extractItemFeatures(*def, *ctx.sprite_source)) {
                entries_.push_back(std::move(*extracted));
            }
        }
        ++sync_indexed_count_;
        ++processed;

        if (budget <= std::chrono::microseconds::zero()) {
            break;
        }
        if ((processed & 7u) == 0u &&
            (std::chrono::steady_clock::now() - start_time) >= budget) {
            break;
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

void VisualSimilarityService::indexAll(const VisualSimilarityContext& ctx) {
    if (!ctx.item_store || !ctx.sprite_source) {
        reset();
        return;
    }
    while (stepIndexingCount(ctx, 512u)) {
    }
}

bool VisualSimilarityService::startBackgroundIndexing(
    const VisualSimilarityContext& ctx) {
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
    indexed_catalog_epoch_ = ctx.catalog_epoch;
    indexed_brush_epoch_ = ctx.brush_epoch;
    semantic_flags_.ensureBuilt(ctx.item_store, ctx.brush_registry,
                                ctx.catalog_epoch, ctx.brush_epoch);
    smart_meta_.ensureBuilt(ctx.item_store, semantic_flags_, ctx.brush_registry,
                            ctx.catalog_epoch, ctx.brush_epoch);

    const uint64_t fingerprint =
        computeClientAssetFingerprint(ctx.item_store, ctx.sprite_source.get());

    // Warm-start: check hash-keyed persistent binary cache first.
    if (ctx.enable_disk_cache && !ctx.cache_dir.empty() && fingerprint != 0u) {
        const auto cache_path =
            IO::VisualIndexCacheCodec::cacheFilePathForFingerprint(
                ctx.cache_dir, fingerprint);
        if (auto snapshot = IO::VisualIndexCacheCodec::loadFromFile(
                cache_path, fingerprint, kVisualIndexScorerFlags)) {
            finalizeEntries(std::move(snapshot->entries), /*from_cache=*/true);
            sync_total_count_ = static_cast<uint32_t>(entries_.size());
            sync_indexed_count_ = sync_total_count_;
            spdlog::info(
                "[VisualSimilarity] Loaded {} items from binary cache '{}'",
                entries_.size(), Utils::fromUtf8Path(cache_path));
            return false;
        }
    }

    const auto ids = collectIndexableItemIds(*ctx.item_store);
    if (ids.empty()) {
        finalizeEntries({}, /*from_cache=*/false);
        sync_total_count_ = 0u;
        sync_indexed_count_ = 0u;
        return false;
    }

    auto job = std::make_unique<BackgroundJobState>();
    job->sprite_source = ctx.sprite_source;
    job->content_fingerprint = fingerprint;
    job->cache_dir = ctx.cache_dir;
    job->enable_disk_cache = ctx.enable_disk_cache;
    job->total_count = static_cast<uint32_t>(ids.size());
    job->work_items.reserve(ids.size());
    for (const uint16_t id : ids) {
        if (const Domain::ItemType* def = ctx.item_store->getItemTypeByServerId(id)) {
            job->work_items.push_back(makeRasterWorkItemCopy(*def));
        }
    }
    job->total_count = static_cast<uint32_t>(job->work_items.size());

    const unsigned int hw = std::thread::hardware_concurrency();
    const size_t desired_workers =
        std::clamp<size_t>(hw == 0u ? 4u : static_cast<size_t>(hw),
                           1u, kMaxBackgroundWorkers);
    const size_t worker_count = std::min(desired_workers, job->work_items.size());
    job->worker_outputs.resize(worker_count);
    job->active_workers.store(worker_count, std::memory_order_release);

    BackgroundJobState* job_ptr = job.get();
    job->workers.reserve(worker_count);
    for (size_t worker_idx = 0u; worker_idx < worker_count; ++worker_idx) {
        job->workers.emplace_back([job_ptr, worker_idx](std::stop_token stop_token) {
            struct ActiveGuard {
                std::atomic<size_t>& active;
                ~ActiveGuard() noexcept {
                    active.fetch_sub(1u, std::memory_order_release);
                }
            } guard{job_ptr->active_workers};

            std::unique_ptr<IO::ISpriteSource> local_reader =
                job_ptr->sprite_source->createThreadLocalReader();
            IO::ISpriteSource& reader =
                local_reader ? *local_reader : *job_ptr->sprite_source;

            auto& out = job_ptr->worker_outputs[worker_idx];
            const size_t total = job_ptr->work_items.size();
            out.reserve((total / std::max<size_t>(1u, job_ptr->worker_outputs.size())) +
                        kWorkerChunkSize);

            while (!stop_token.stop_requested()) {
                const size_t start =
                    job_ptr->next_index.fetch_add(kWorkerChunkSize,
                                                  std::memory_order_relaxed);
                if (start >= total) {
                    break;
                }
                const size_t end = std::min(start + kWorkerChunkSize, total);
                for (size_t i = start; i < end && !stop_token.stop_requested(); ++i) {
                    if (auto entry = extractItemFeatures(job_ptr->work_items[i], reader)) {
                        out.push_back(std::move(*entry));
                    }
                    job_ptr->indexed_count.fetch_add(1u, std::memory_order_relaxed);
                }
            }
        });
    }

    sync_work_ids_.clear();
    sync_initialized_ = false;
    sync_indexed_count_ = 0u;
    sync_total_count_ = job->total_count;
    bg_job_ = std::move(job);
    return true;
}

bool VisualSimilarityService::pollBackgroundIndexing() {
    if (!bg_job_) {
        return false;
    }
    if (bg_job_->active_workers.load(std::memory_order_acquire) > 0u) {
        return false;
    }

    // All workers exited; join cleanly on main thread.
    bg_job_->workers.clear();
    if (bg_job_->cancelled) {
        bg_job_.reset();
        return false;
    }

    size_t total_entries = 0u;
    for (const auto& bucket : bg_job_->worker_outputs) {
        total_entries += bucket.size();
    }

    std::vector<Domain::Replace::VisualIndexEntrySnapshot> merged;
    merged.reserve(total_entries);
    for (auto& bucket : bg_job_->worker_outputs) {
        for (auto& entry : bucket) {
            merged.push_back(std::move(entry));
        }
    }

    const uint32_t total_items = bg_job_->total_count;
    const uint64_t fingerprint = bg_job_->content_fingerprint;
    const std::filesystem::path cache_dir = bg_job_->cache_dir;
    const bool enable_disk_cache = bg_job_->enable_disk_cache;

    bg_job_.reset();

    finalizeEntries(std::move(merged), /*from_cache=*/false);
    sync_total_count_ = total_items;
    sync_indexed_count_ = total_items;

    if (enable_disk_cache && !cache_dir.empty() && fingerprint != 0u) {
        Domain::Replace::VisualIndexSnapshot snapshot;
        snapshot.header.schema_version =
            Domain::Replace::kVisualIndexCacheSchemaVersion;
        snapshot.header.scorer_flags = kVisualIndexScorerFlags;
        snapshot.header.content_fingerprint = fingerprint;
        snapshot.header.item_count = static_cast<uint32_t>(entries_.size());
        snapshot.entries = entries_;

        IO::VisualIndexCacheCodec::ensureCacheReadme(cache_dir);
        const auto cache_path =
            IO::VisualIndexCacheCodec::cacheFilePathForFingerprint(
                cache_dir, fingerprint);
        const auto write_res =
            IO::VisualIndexCacheCodec::saveToFile(cache_path, snapshot);
        if (!write_res.ok) {
            spdlog::warn("[VisualSimilarity] Failed to save cache '{}': {}",
                         Utils::fromUtf8Path(cache_path), write_res.error);
        }
    }

    return true;
}

void VisualSimilarityService::stopBackgroundIndexing() {
    if (!bg_job_) {
        return;
    }
    bg_job_->cancelled = true;
    for (auto& worker : bg_job_->workers) {
        worker.request_stop();
    }
    bg_job_->workers.clear();
    bg_job_.reset();
}

const Domain::Replace::VisualIndexEntrySnapshot*
VisualSimilarityService::findEntry(uint16_t item_id) const noexcept {
    if (item_id >= id_to_entry_index_.size()) {
        return nullptr;
    }
    const uint32_t idx = id_to_entry_index_[item_id];
    if (idx == kInvalidEntryIndex || idx >= entries_.size()) {
        return nullptr;
    }
    return &entries_[idx];
}

std::optional<Domain::Replace::VisualIndexEntrySnapshot>
VisualSimilarityService::calculateItemData(
    const VisualSimilarityContext& ctx,
    uint16_t item_id) const {
    if (!ctx.item_store || !ctx.sprite_source) {
        return std::nullopt;
    }
    const Domain::ItemType* def = ctx.item_store->getItemTypeByServerId(item_id);
    if (!def) {
        return std::nullopt;
    }
    return extractItemFeatures(*def, *ctx.sprite_source);
}

std::vector<Domain::Replace::SimilarItemMatch>
VisualSimilarityService::findSimilar(
    const VisualSimilarityContext& ctx,
    const Domain::Replace::SimilarItemsQuery& query) {
    if (!ctx.item_store || query.max_results == 0u) {
        return {};
    }

    if (!epochsMatch(ctx)) {
        if (has_epoch_) {
            reset();
        }
        return {};
    }
    if (!indexed_) {
        return {};
    }

    semantic_flags_.ensureBuilt(ctx.item_store, ctx.brush_registry,
                                ctx.catalog_epoch, ctx.brush_epoch);
    smart_meta_.ensureBuilt(ctx.item_store, semantic_flags_, ctx.brush_registry,
                            ctx.catalog_epoch, ctx.brush_epoch);

    const bool is_classic =
        query.profile == Domain::Replace::SimilarityProfile::ReduxClassic;
    const Domain::Replace::OklabTuningParams effective_tuning =
        (!is_classic &&
         query.profile != Domain::Replace::SimilarityProfile::Balanced &&
         query.oklab_tuning == Domain::Replace::OklabTuningParams{})
            ? Domain::Replace::makeDefaultOklabTuningParams(query.profile)
            : query.oklab_tuning;

    const double min_score =
        std::isfinite(query.min_score)
            ? std::clamp(query.min_score, 0.0, 1.0)
            : Domain::Replace::kMinimumSimilarityScore;
    const uint32_t min_score_q =
        static_cast<uint32_t>(std::llround(min_score * 100000.0));
    const ResultCacheKey cache_key{
        .item_id = query.item_id,
        .filter_mode = query.filter_mode,
        .profile = query.profile,
        .min_score_quantized = min_score_q,
        .tuning_hash = is_classic ? 0u : hashOklabTuningParams(effective_tuning),
    };

    // Q8-safe lookup: cache always stores up to kDefaultSimilarLimit (300).
    if (query.max_results <= Domain::Replace::kDefaultSimilarLimit) {
        if (const auto it = result_cache_.find(cache_key);
            it != result_cache_.end()) {
            const auto& cached = it->second;
            const size_t take = std::min(query.max_results, cached.size());
            return std::vector<Domain::Replace::SimilarItemMatch>(
                cached.begin(),
                cached.begin() + static_cast<std::ptrdiff_t>(take));
        }
    }

    std::optional<Domain::Replace::VisualIndexEntrySnapshot> fallback_source;
    const Domain::Replace::VisualIndexEntrySnapshot* source_entry =
        findEntry(query.item_id);
    if (!source_entry && ctx.sprite_source) {
        if (const Domain::ItemType* def =
                ctx.item_store->getItemTypeByServerId(query.item_id)) {
            fallback_source = extractItemFeatures(*def, *ctx.sprite_source);
            if (fallback_source) {
                source_entry = &(*fallback_source);
            }
        }
    }
    if (!source_entry || !isValidVisualEntry(*source_entry)) {
        return {};
    }

    struct ScoredCandidate {
        uint16_t item_id = 0u;
        double score = 0.0;

        [[nodiscard]] bool operator<(const ScoredCandidate& other) const noexcept {
            const int64_t s1 = static_cast<int64_t>(score * 100000.0 + 0.5);
            const int64_t s2 = static_cast<int64_t>(other.score * 100000.0 + 0.5);
            if (s1 != s2) {
                return s1 > s2;
            }
            return item_id < other.item_id;
        }
    };

    std::vector<ScoredCandidate> candidates;
    candidates.reserve(256u);

    const SmartMetaEntry* src_meta =
        query.profile == Domain::Replace::SimilarityProfile::ReduxClassic
            ? nullptr
            : smart_meta_.find(query.item_id);

    for (const auto& target : entries_) {
        if (target.item_id == query.item_id || !isValidVisualEntry(target)) {
            continue;
        }
        if (!matchesSuggestionFilter(query.item_id, target.item_id,
                                     query.filter_mode, *ctx.item_store,
                                     semantic_flags_, *source_entry, target)) {
            continue;
        }
        const SmartMetaEntry* tgt_meta =
            src_meta ? smart_meta_.find(target.item_id) : nullptr;
        const double score = scoreVisualCandidate(
            *source_entry, target, query.profile, min_score,
            src_meta, tgt_meta, effective_tuning);
        if (score > 0.0 && score >= min_score) {
            candidates.push_back(ScoredCandidate{target.item_id, score});
        }
    }

    const size_t compute_limit =
        std::max(query.max_results, Domain::Replace::kDefaultSimilarLimit);
    const size_t keep = std::min(compute_limit, candidates.size());
    std::partial_sort(candidates.begin(),
                      candidates.begin() + static_cast<std::ptrdiff_t>(keep),
                      candidates.end());

    std::vector<Domain::Replace::SimilarItemMatch> ranked;
    ranked.reserve(keep);
    for (size_t i = 0u; i < keep; ++i) {
        ranked.push_back(Domain::Replace::SimilarItemMatch{
            .item_id = candidates[i].item_id,
            .score = static_cast<float>(candidates[i].score),
        });
    }

    if (result_cache_.size() >= kMaxResultCacheEntries) {
        result_cache_.clear();
    }
    const size_t cache_len =
        std::min(ranked.size(), Domain::Replace::kDefaultSimilarLimit);
    result_cache_.insert_or_assign(
        cache_key,
        std::vector<Domain::Replace::SimilarItemMatch>(
            ranked.begin(),
            ranked.begin() + static_cast<std::ptrdiff_t>(cache_len)));

    const size_t out_len = std::min(query.max_results, ranked.size());
    ranked.resize(out_len);
    return ranked;
}

} // namespace MapEditor::Services::Replace
