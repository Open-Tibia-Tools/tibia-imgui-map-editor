#include "ProtobufSpriteStore.h"
#include "CipBmpLzma.h"

#include <algorithm>
#include <cstring>
#include <exception>
#include <iterator>
#include <string_view>

namespace MapEditor::IO {
namespace {

std::filesystem::path utf8ToPath(std::string_view utf8) {
    return std::filesystem::path(std::u8string_view(
        reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

} // namespace

ProtobufSpriteStore::ProtobufSpriteStore(std::filesystem::path assets_dir,
                                         CatalogContentDocument catalog_doc,
                                         size_t cache_limit)
    : assets_dir_(std::move(assets_dir)),
      catalog_doc_(std::move(catalog_doc)),
      cache_limit_(std::max<size_t>(1u, cache_limit)) {
    const std::vector<CatalogSpriteSheetEntry> raw_sheets = catalog_doc_.spriteSheets();
    sheets_.reserve(raw_sheets.size());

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

        max_sprite_id_ = std::max(max_sprite_id_, entry.lastSpriteId);
        sheets_.push_back(std::move(desc));
    }

    std::sort(sheets_.begin(), sheets_.end(), [](const SheetDescriptor& a, const SheetDescriptor& b) {
        if (a.firstSpriteId != b.firstSpriteId) {
            return a.firstSpriteId < b.firstSpriteId;
        }
        return a.lastSpriteId < b.lastSpriteId;
    });
    cache_slots_.resize(sheets_.size());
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
    if (sheets_.empty() || id == 0u) {
        return std::nullopt;
    }
    const auto it = std::upper_bound(
        sheets_.begin(), sheets_.end(), id,
        [](uint32_t sprite_id, const SheetDescriptor& sheet) {
            return sprite_id < sheet.firstSpriteId;
        });
    if (it == sheets_.begin()) {
        return std::nullopt;
    }
    const auto candidate = std::prev(it);
    if (id < candidate->firstSpriteId || id > candidate->lastSpriteId) {
        return std::nullopt;
    }
    return static_cast<size_t>(std::distance(sheets_.begin(), candidate));
}

bool ProtobufSpriteStore::hasSprite(uint32_t id) const noexcept {
    return id > 0u && id <= max_sprite_id_;
}

std::pair<uint16_t, uint16_t> ProtobufSpriteStore::getSpriteDimensions(uint32_t sprite_id) const {
    const auto sheet_idx = findSheetIndex(sprite_id);
    if (!sheet_idx.has_value()) {
        return {32u, 32u};
    }
    const SheetDescriptor& sheet = sheets_[*sheet_idx];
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
    if (sheet_index >= sheets_.size()) {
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
        sheet_file = sheets_[sheet_index].file;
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
        std::shared_ptr<std::vector<uint8_t>> decoded;
        bool ok = false;
        try {
            decoded = std::make_shared<std::vector<uint8_t>>();
            std::string error;
            const std::filesystem::path full_path = assets_dir_ / utf8ToPath(sheet_file);
            ok = CipBmpLzma::decodeFile(full_path, *decoded, error) &&
                 decoded->size() >= CipBmpLzma::kSheetRgbaBytes;
        } catch (const std::exception&) {
            ok = false;
        }
        if (!ok) {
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
        DecodedSprite blank;
        blank.width = 32u;
        blank.height = 32u;
        blank.rgba_data.assign(32u * 32u * 4u, 0u);
        return blank;
    }

    const SheetDescriptor& sheet = sheets_[*sheet_idx];
    const uint32_t offset = sprite_id - sheet.firstSpriteId;
    const uint32_t col = offset % sheet.columns;
    const uint32_t row = offset / sheet.columns;
    if (row >= sheet.rows) {
        return std::nullopt;
    }

    const std::shared_ptr<std::vector<uint8_t>> sheet_rgba = getOrDecodeSheet(*sheet_idx);
    if (!sheet_rgba || sheet_rgba->size() < CipBmpLzma::kSheetRgbaBytes) {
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
        std::memcpy(out.rgba_data.data() + dst_offset, sheet_rgba->data() + src_offset, row_bytes);
    }

    return out;
}

bool ProtobufSpriteStore::hasVisiblePixels(uint32_t sprite_id) {
    if (!hasSprite(sprite_id)) {
        return false;
    }

    const auto sheet_idx = findSheetIndex(sprite_id);
    if (!sheet_idx.has_value()) {
        return false;
    }

    const SheetDescriptor& sheet = sheets_[*sheet_idx];
    const uint32_t offset = sprite_id - sheet.firstSpriteId;
    const uint32_t col = offset % sheet.columns;
    const uint32_t row = offset / sheet.columns;
    if (row >= sheet.rows) {
        return false;
    }

    const std::shared_ptr<std::vector<uint8_t>> sheet_rgba = getOrDecodeSheet(*sheet_idx);
    if (!sheet_rgba || sheet_rgba->size() < CipBmpLzma::kSheetRgbaBytes) {
        return false;
    }

    constexpr size_t kSheetStride = static_cast<size_t>(CipBmpLzma::kSheetDimension) * 4u;
    const size_t src_x_bytes = static_cast<size_t>(col) * sheet.width * 4u;
    const size_t src_y_base = static_cast<size_t>(row) * sheet.height;
    const uint8_t* data = sheet_rgba->data();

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

} // namespace MapEditor::IO
