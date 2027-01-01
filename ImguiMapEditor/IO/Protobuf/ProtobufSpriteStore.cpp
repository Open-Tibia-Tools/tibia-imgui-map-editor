#include "ProtobufSpriteStore.h"
#include "CipBmpLzma.h"
#include "IO/SidecarPathUtils.h"
#include "Utils/HashUtils.h"
#include "Utils/PathUtf8.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <exception>
#include <iterator>
#include <limits>
#include <string_view>
#include <system_error>

namespace MapEditor::IO {
namespace {

void fnvMixFileStat(uint64_t& h, const std::filesystem::path& path) noexcept {
    std::error_code ec;
    const auto sz = std::filesystem::file_size(path, ec);
    if (!ec) {
        Utils::fnv1a64MixU64(h, static_cast<uint64_t>(sz));
    }
    ec.clear();
    const auto mtime = std::filesystem::last_write_time(path, ec);
    if (!ec) {
        Utils::fnv1a64MixU64(h, static_cast<uint64_t>(mtime.time_since_epoch().count()));
    }
}

std::filesystem::path utf8ToPath(std::string_view utf8) {
    return Utils::toUtf8Path(utf8);
}

[[nodiscard]] std::optional<size_t> findSheetIndexIn(
    std::span<const ProtobufSpriteStore::SheetDescriptor> sheets,
    uint32_t id) noexcept {
    if (sheets.empty() || id == 0u) {
        return std::nullopt;
    }
    const auto it = std::upper_bound(
        sheets.begin(), sheets.end(), id,
        [](uint32_t sprite_id, const ProtobufSpriteStore::SheetDescriptor& sheet) {
            return sprite_id < sheet.firstSpriteId;
        });
    if (it == sheets.begin()) {
        return std::nullopt;
    }
    const auto candidate = std::prev(it);
    if (id < candidate->firstSpriteId || id > candidate->lastSpriteId) {
        return std::nullopt;
    }
    return static_cast<size_t>(std::distance(sheets.begin(), candidate));
}

[[nodiscard]] bool spriteCellInBounds(
    const ProtobufSpriteStore::SheetDescriptor& sheet,
    uint32_t sprite_id,
    uint32_t& out_col,
    uint32_t& out_row) noexcept {
    if (sprite_id < sheet.firstSpriteId || sprite_id > sheet.lastSpriteId ||
        sheet.columns == 0u || sheet.rows == 0u) {
        return false;
    }
    const uint32_t offset = sprite_id - sheet.firstSpriteId;
    out_col = offset % sheet.columns;
    out_row = offset / sheet.columns;
    return out_row < sheet.rows;
}

[[nodiscard]] bool decodeSheetFromDisk(const std::filesystem::path& assets_dir,
                                       std::string_view sheet_file,
                                       std::vector<uint8_t>& out_rgba,
                                       CipBmpLzma::DecodeScratch& scratch) {
    if (!IO::isSafeSidecarPath(sheet_file)) {
        return false;
    }
    try {
        std::string error;
        const std::filesystem::path full_path = assets_dir / utf8ToPath(sheet_file);
        return CipBmpLzma::decodeFile(full_path, out_rgba, scratch, error) &&
               out_rgba.size() >= CipBmpLzma::kSheetRgbaBytes;
    } catch (const std::exception&) {
        return false;
    }
}

[[nodiscard]] std::optional<DecodedSprite> sliceSpriteFromSheet(
    const ProtobufSpriteStore::SheetDescriptor& sheet,
    uint32_t col,
    uint32_t row,
    std::span<const uint8_t> sheet_rgba) {
    if (sheet_rgba.size() < CipBmpLzma::kSheetRgbaBytes) {
        return std::nullopt;
    }

    DecodedSprite out;
    out.width = sheet.width;
    out.height = sheet.height;
    out.rgba_data.resize(static_cast<size_t>(sheet.width) * sheet.height * 4u);

    constexpr size_t kSheetStride = static_cast<size_t>(CipBmpLzma::kSheetDimension) * 4u;
    const size_t row_bytes = static_cast<size_t>(sheet.width) * 4u;
    const size_t src_x_bytes = static_cast<size_t>(col) * row_bytes;
    const size_t src_y_base = static_cast<size_t>(row) * sheet.height;

    for (uint16_t y = 0; y < sheet.height; ++y) {
        const size_t src_offset = (src_y_base + y) * kSheetStride + src_x_bytes;
        const size_t dst_offset = static_cast<size_t>(y) * row_bytes;
        std::memcpy(out.rgba_data.data() + dst_offset, sheet_rgba.data() + src_offset, row_bytes);
    }

    return out;
}

[[nodiscard]] bool sheetSpriteHasVisiblePixels(
    const ProtobufSpriteStore::SheetDescriptor& sheet,
    uint32_t col,
    uint32_t row,
    std::span<const uint8_t> sheet_rgba) noexcept {
    if (sheet_rgba.size() < CipBmpLzma::kSheetRgbaBytes) {
        return false;
    }

    constexpr size_t kSheetStride = static_cast<size_t>(CipBmpLzma::kSheetDimension) * 4u;
    const size_t src_x_bytes = static_cast<size_t>(col) * sheet.width * 4u;
    const size_t src_y_base = static_cast<size_t>(row) * sheet.height;
    const uint8_t* data = sheet_rgba.data();

    for (uint16_t y = 0; y < sheet.height; ++y) {
        const size_t row_base = (src_y_base + y) * kSheetStride + src_x_bytes;
        for (uint16_t x = 0; x < sheet.width; ++x) {
            if (data[row_base + static_cast<size_t>(x) * 4u + 3u] != 0u) {
                return true;
            }
        }
    }

    return false;
}

} // namespace

/**
 * Lock-free dedicated per-worker reader backed by the shared immutable sheet
 * catalog and a small private decoded-sheet ring cache (~4.5 MB peak per
 * worker, freed on destruction). Avoids both `cache_mutex_` contention and
 * eviction churn in the main 256-sheet LRU cache during full-catalog scans.
 */
class ProtobufSpriteStore::ThreadLocalReader final : public ISpriteSource {
public:
    explicit ThreadLocalReader(std::shared_ptr<const ImmutableSheetIndex> index)
        : index_(std::move(index)) {}

    [[nodiscard]] uint32_t getSpriteCount() const override {
        return index_ ? index_->max_sprite_id : 0u;
    }
    [[nodiscard]] uint32_t getSignature() const override { return 0u; }
    [[nodiscard]] bool isTransparent() const override { return true; }
    [[nodiscard]] uint64_t getContentFingerprint() const noexcept override {
        return index_ ? index_->content_fingerprint : 0u;
    }

    [[nodiscard]] std::pair<uint16_t, uint16_t>
    getSpriteDimensions(uint32_t sprite_id) const override {
        if (!index_) {
            return {32u, 32u};
        }
        const auto sheet_idx = findSheetIndexIn(index_->sheets, sprite_id);
        if (!sheet_idx.has_value()) {
            return {32u, 32u};
        }
        const SheetDescriptor& sheet = index_->sheets[*sheet_idx];
        return {sheet.width, sheet.height};
    }

    [[nodiscard]] std::optional<DecodedSprite>
    loadDecodedSprite(uint32_t sprite_id) override {
        return loadDecodedSpriteUncached(sprite_id);
    }

    [[nodiscard]] std::optional<DecodedSprite>
    loadDecodedSpriteUncached(uint32_t sprite_id) override {
        if (!index_ || sprite_id == 0u || sprite_id > index_->max_sprite_id) {
            return std::nullopt;
        }
        const auto sheet_idx = findSheetIndexIn(index_->sheets, sprite_id);
        if (!sheet_idx.has_value()) {
            return std::nullopt;
        }
        const SheetDescriptor& sheet = index_->sheets[*sheet_idx];
        uint32_t col = 0;
        uint32_t row = 0;
        if (!spriteCellInBounds(sheet, sprite_id, col, row)) {
            return std::nullopt;
        }
        const std::vector<uint8_t>* sheet_rgba = getOrDecodeSheetLocal(*sheet_idx);
        if (sheet_rgba == nullptr) {
            return std::nullopt;
        }
        return sliceSpriteFromSheet(sheet, col, row, *sheet_rgba);
    }

    [[nodiscard]] bool hasVisiblePixels(uint32_t sprite_id) override {
        if (!index_ || sprite_id == 0u || sprite_id > index_->max_sprite_id) {
            return false;
        }
        const auto sheet_idx = findSheetIndexIn(index_->sheets, sprite_id);
        if (!sheet_idx.has_value()) {
            return false;
        }
        const SheetDescriptor& sheet = index_->sheets[*sheet_idx];
        uint32_t col = 0;
        uint32_t row = 0;
        if (!spriteCellInBounds(sheet, sprite_id, col, row)) {
            return false;
        }
        const std::vector<uint8_t>* sheet_rgba = getOrDecodeSheetLocal(*sheet_idx);
        if (sheet_rgba == nullptr) {
            return false;
        }
        return sheetSpriteHasVisiblePixels(sheet, col, row, *sheet_rgba);
    }

private:
    static constexpr size_t kLocalSheetCacheSlots = 16u;
    static constexpr size_t kInvalidSheet = std::numeric_limits<size_t>::max();

    struct LocalSheetSlot {
        size_t sheet_index = kInvalidSheet;
        uint64_t last_used = 0;
        std::vector<uint8_t> pixels;
    };

    [[nodiscard]] const std::vector<uint8_t>* getOrDecodeSheetLocal(size_t sheet_index) {
        size_t victim_idx = 0u;
        uint64_t oldest_tick = std::numeric_limits<uint64_t>::max();
        for (size_t i = 0u; i < slots_.size(); ++i) {
            if (slots_[i].sheet_index == sheet_index) {
                slots_[i].last_used = ++use_tick_;
                return &slots_[i].pixels;
            }
            if (slots_[i].sheet_index == kInvalidSheet) {
                victim_idx = i;
                oldest_tick = 0u;
            } else if (slots_[i].last_used < oldest_tick) {
                victim_idx = i;
                oldest_tick = slots_[i].last_used;
            }
        }

        LocalSheetSlot& victim = slots_[victim_idx];
        if (!decodeSheetFromDisk(index_->assets_dir, index_->sheets[sheet_index].file,
                                 victim.pixels, decode_scratch_)) {
            victim.sheet_index = kInvalidSheet;
            victim.last_used = 0u;
            return nullptr;
        }
        victim.sheet_index = sheet_index;
        victim.last_used = ++use_tick_;
        return &victim.pixels;
    }

    std::shared_ptr<const ImmutableSheetIndex> index_;
    std::array<LocalSheetSlot, kLocalSheetCacheSlots> slots_{};
    CipBmpLzma::DecodeScratch decode_scratch_;
    uint64_t use_tick_ = 0u;
};

ProtobufSpriteStore::ProtobufSpriteStore(std::filesystem::path assets_dir,
                                         CatalogContentDocument catalog_doc,
                                         size_t cache_limit)
    : catalog_doc_(std::move(catalog_doc)),
      cache_limit_(std::max<size_t>(1u, cache_limit)) {
    auto index = std::make_shared<ImmutableSheetIndex>();
    index->assets_dir = std::move(assets_dir);

    const std::vector<CatalogSpriteSheetEntry> raw_sheets = catalog_doc_.spriteSheets();
    index->sheets.reserve(raw_sheets.size());

    for (const auto& entry : raw_sheets) {
        if (entry.file.empty() || entry.lastSpriteId < entry.firstSpriteId) {
            continue;
        }
        const auto layout = CatalogContentCodec::spriteSheetLayoutInfo(entry.spriteType);
        if (!layout.has_value() || layout->columns == 0u || layout->rows == 0u) {
            continue;
        }

        SheetDescriptor desc;
        desc.firstSpriteId = entry.firstSpriteId;
        desc.lastSpriteId = entry.lastSpriteId;
        desc.spriteType = entry.spriteType;
        desc.width = layout->width;
        desc.height = layout->height;
        desc.columns = layout->columns;
        desc.rows = layout->rows;
        desc.file = entry.file;

        index->max_sprite_id = std::max(index->max_sprite_id, entry.lastSpriteId);
        index->sheets.push_back(std::move(desc));
    }

    std::sort(index->sheets.begin(), index->sheets.end(),
              [](const SheetDescriptor& a, const SheetDescriptor& b) {
                  if (a.firstSpriteId != b.firstSpriteId) {
                      return a.firstSpriteId < b.firstSpriteId;
                  }
                  return a.lastSpriteId < b.lastSpriteId;
              });
    cache_slots_.resize(index->sheets.size());

    if (!index->sheets.empty()) {
        uint64_t fp = Utils::kFnv64OffsetBasis;
        constexpr std::array<uint8_t, 5> kTag{'P', 'B', 'S', 'S', 1u};
        Utils::fnv1a64MixBytes(fp, kTag);
        Utils::fnv1a64MixU32(fp, index->max_sprite_id);
        Utils::fnv1a64MixU64(fp, static_cast<uint64_t>(index->sheets.size()));
        if (const auto app_file = catalog_doc_.appearancesFile(); app_file.has_value()) {
            Utils::fnv1a64MixString(fp, *app_file);
            if (!index->assets_dir.empty() && IO::isSafeSidecarPath(*app_file)) {
                fnvMixFileStat(fp, index->assets_dir / utf8ToPath(*app_file));
            }
        }
        for (const auto& sheet : index->sheets) {
            Utils::fnv1a64MixU32(fp, sheet.firstSpriteId);
            Utils::fnv1a64MixU32(fp, sheet.lastSpriteId);
            Utils::fnv1a64MixByte(fp, sheet.spriteType);
            Utils::fnv1a64MixU32(fp, (static_cast<uint32_t>(sheet.width) << 16u) | sheet.height);
            Utils::fnv1a64MixU32(fp, (static_cast<uint32_t>(sheet.columns) << 16u) | sheet.rows);
            Utils::fnv1a64MixString(fp, sheet.file);
        }
        if (!index->assets_dir.empty()) {
            constexpr size_t kStatSampleTarget = 16u;
            const size_t step = std::max<size_t>(1u, index->sheets.size() / kStatSampleTarget);
            size_t sampled = 0;
            for (size_t i = 0; i < index->sheets.size() && sampled < kStatSampleTarget; i += step) {
                if (IO::isSafeSidecarPath(index->sheets[i].file)) {
                    fnvMixFileStat(fp, index->assets_dir / utf8ToPath(index->sheets[i].file));
                }
                ++sampled;
            }
        }
        index->content_fingerprint = (fp == 0u) ? 1u : fp;
    }

    index_ = std::move(index);
}

std::shared_ptr<ProtobufSpriteStore> ProtobufSpriteStore::createFromCatalogFile(
    const std::filesystem::path& catalog_path,
    std::string& error,
    size_t cache_limit) {
    CatalogContentDocument doc;
    if (!CatalogContentCodec::loadFromFile(catalog_path, doc, error)) {
        return nullptr;
    }
    return std::make_shared<ProtobufSpriteStore>(catalog_path.parent_path(), std::move(doc), cache_limit);
}

std::optional<size_t> ProtobufSpriteStore::findSheetIndex(uint32_t id) const noexcept {
    return findSheetIndexIn(index_->sheets, id);
}

bool ProtobufSpriteStore::hasSprite(uint32_t id) const noexcept {
    return id > 0u && id <= index_->max_sprite_id;
}

std::pair<uint16_t, uint16_t> ProtobufSpriteStore::getSpriteDimensions(uint32_t sprite_id) const {
    const auto sheet_idx = findSheetIndex(sprite_id);
    if (!sheet_idx.has_value()) {
        return {32u, 32u};
    }
    const SheetDescriptor& sheet = index_->sheets[*sheet_idx];
    return {sheet.width, sheet.height};
}

void ProtobufSpriteStore::touchCacheSlotLocked(size_t sheet_index) const noexcept {
    CachedSheetSlot& slot = cache_slots_[sheet_index];
    if (slot.in_lru) {
        lru_order_.splice(lru_order_.begin(), lru_order_, slot.lru_it);
        return;
    }
    lru_order_.push_front(sheet_index);
    slot.lru_it = lru_order_.begin();
    slot.in_lru = true;
}

void ProtobufSpriteStore::pruneCacheLocked(size_t keep_sheet_index) const noexcept {
    while (lru_order_.size() > cache_limit_) {
        auto victim_it = std::prev(lru_order_.end());
        if (*victim_it == keep_sheet_index) {
            if (lru_order_.size() == 1u) {
                return;
            }
            --victim_it;
        }
        const size_t victim_idx = *victim_it;
        lru_order_.erase(victim_it);
        CachedSheetSlot& victim_slot = cache_slots_[victim_idx];
        victim_slot.pixels.reset();
        victim_slot.lru_it = {};
        victim_slot.in_lru = false;
    }
}

std::shared_ptr<std::vector<uint8_t>> ProtobufSpriteStore::getOrDecodeSheet(size_t sheet_index) const {
    if (sheet_index >= index_->sheets.size()) {
        return nullptr;
    }

    std::shared_ptr<std::vector<uint8_t>> pixels;
    std::string sheet_file;
    bool own_decode = false;
    std::shared_future<std::shared_ptr<std::vector<uint8_t>>> pending_decode;
    std::unique_ptr<std::promise<std::shared_ptr<std::vector<uint8_t>>>> own_promise;

    {
        std::scoped_lock lock(cache_mutex_);
        CachedSheetSlot& slot = cache_slots_[sheet_index];
        if (slot.pixels) {
            pixels = slot.pixels;
            touchCacheSlotLocked(sheet_index);
            pruneCacheLocked(sheet_index);
            return pixels;
        }
        sheet_file = index_->sheets[sheet_index].file;
        if (const auto it = in_flight_decodes_.find(sheet_index); it != in_flight_decodes_.end()) {
            pending_decode = it->second;
        } else {
            own_promise = std::make_unique<std::promise<std::shared_ptr<std::vector<uint8_t>>>>();
            pending_decode = own_promise->get_future().share();
            in_flight_decodes_.emplace(sheet_index, pending_decode);
            own_decode = true;
        }
    }

    if (own_decode) {
        struct InFlightCleanup {
            std::mutex& mutex;
            std::unordered_map<size_t, std::shared_future<std::shared_ptr<std::vector<uint8_t>>>>& in_flight;
            size_t idx;
            std::promise<std::shared_ptr<std::vector<uint8_t>>>* promise;
            bool committed = false;

            ~InFlightCleanup() {
                if (committed) {
                    return;
                }
                {
                    std::scoped_lock lock(mutex);
                    in_flight.erase(idx);
                }
                if (promise) {
                    try {
                        promise->set_value(nullptr);
                    } catch (...) {
                    }
                }
            }
        };
        InFlightCleanup cleanup{cache_mutex_, in_flight_decodes_, sheet_index, own_promise.get()};

        auto decoded = std::make_shared<std::vector<uint8_t>>();
        CipBmpLzma::DecodeScratch scratch;
        if (!decodeSheetFromDisk(index_->assets_dir, sheet_file, *decoded, scratch)) {
            decoded.reset();
        }

        {
            std::scoped_lock lock(cache_mutex_);
            in_flight_decodes_.erase(sheet_index);
            CachedSheetSlot& slot = cache_slots_[sheet_index];
            if (decoded && !slot.pixels) {
                slot.pixels = std::move(decoded);
            }
            pixels = slot.pixels;
            if (pixels) {
                touchCacheSlotLocked(sheet_index);
                pruneCacheLocked(sheet_index);
            }
        }
        cleanup.committed = true;
        own_promise->set_value(pixels);
        return pixels;
    }

    if (pending_decode.valid()) {
        try {
            pixels = pending_decode.get();
        } catch (const std::exception&) {
            pixels.reset();
        }
    }
    return pixels;
}

std::optional<DecodedSprite> ProtobufSpriteStore::loadDecodedSprite(uint32_t sprite_id) {
    if (!hasSprite(sprite_id)) {
        return std::nullopt;
    }

    const auto sheet_idx = findSheetIndex(sprite_id);
    if (!sheet_idx.has_value()) {
        return std::nullopt;
    }

    const SheetDescriptor& sheet = index_->sheets[*sheet_idx];
    uint32_t col = 0;
    uint32_t row = 0;
    if (!spriteCellInBounds(sheet, sprite_id, col, row)) {
        return std::nullopt;
    }

    const std::shared_ptr<std::vector<uint8_t>> sheet_rgba = getOrDecodeSheet(*sheet_idx);
    if (!sheet_rgba) {
        return std::nullopt;
    }
    return sliceSpriteFromSheet(sheet, col, row, *sheet_rgba);
}

std::optional<DecodedSprite> ProtobufSpriteStore::loadDecodedSpriteUncached(uint32_t sprite_id) {
    if (!hasSprite(sprite_id)) {
        return std::nullopt;
    }

    const auto sheet_idx = findSheetIndex(sprite_id);
    if (!sheet_idx.has_value()) {
        return std::nullopt;
    }

    const SheetDescriptor& sheet = index_->sheets[*sheet_idx];
    uint32_t col = 0;
    uint32_t row = 0;
    if (!spriteCellInBounds(sheet, sprite_id, col, row)) {
        return std::nullopt;
    }

    // Bypass cache_mutex_ and the 256-sheet main LRU cache completely.
    std::vector<uint8_t> scratch_rgba;
    CipBmpLzma::DecodeScratch scratch;
    if (!decodeSheetFromDisk(index_->assets_dir, sheet.file, scratch_rgba, scratch)) {
        return std::nullopt;
    }
    return sliceSpriteFromSheet(sheet, col, row, scratch_rgba);
}

std::unique_ptr<ISpriteSource> ProtobufSpriteStore::createThreadLocalReader() const {
    if (!index_ || index_->sheets.empty()) {
        return nullptr;
    }
    return std::make_unique<ThreadLocalReader>(index_);
}

bool ProtobufSpriteStore::hasVisiblePixels(uint32_t sprite_id) {
    if (!hasSprite(sprite_id)) {
        return false;
    }

    const auto sheet_idx = findSheetIndex(sprite_id);
    if (!sheet_idx.has_value()) {
        return false;
    }

    const SheetDescriptor& sheet = index_->sheets[*sheet_idx];
    uint32_t col = 0;
    uint32_t row = 0;
    if (!spriteCellInBounds(sheet, sprite_id, col, row)) {
        return false;
    }

    const std::shared_ptr<std::vector<uint8_t>> sheet_rgba = getOrDecodeSheet(*sheet_idx);
    if (!sheet_rgba) {
        return false;
    }
    return sheetSpriteHasVisiblePixels(sheet, col, row, *sheet_rgba);
}

} // namespace MapEditor::IO
