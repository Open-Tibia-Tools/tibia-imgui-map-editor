#pragma once

#include "IO/ISpriteSource.h"
#include "IO/Protobuf/CatalogContentCodec.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <future>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace MapEditor::IO {

/**
 * Thread-safe ISpriteSource backed by Protobuf `.bmp.lzma` sprite sheets
 * with an O(log N) sheet range index, single-flight decode deduplication, and
 * a bounded 512-sheet LRU cache.
 */
class ProtobufSpriteStore final : public ISpriteSource {
public:
    static constexpr size_t kDecodedSheetCacheLimit = 512;

    struct SheetDescriptor {
        uint32_t firstSpriteId = 0;
        uint32_t lastSpriteId = 0;
        uint8_t spriteType = 0;
        uint16_t width = 32;
        uint16_t height = 32;
        uint16_t columns = 12;
        uint16_t rows = 12;
        std::string file;
    };

    ProtobufSpriteStore(std::filesystem::path assets_dir,
                        CatalogContentDocument catalog_doc,
                        size_t cache_limit = kDecodedSheetCacheLimit);

    [[nodiscard]] static std::shared_ptr<ProtobufSpriteStore> createFromCatalogFile(
        const std::filesystem::path& catalog_path,
        std::string& error,
        size_t cache_limit = kDecodedSheetCacheLimit);

    [[nodiscard]] const std::filesystem::path& assetsDir() const noexcept { return index_->assets_dir; }
    [[nodiscard]] const CatalogContentDocument& catalogDocument() const noexcept { return catalog_doc_; }
    [[nodiscard]] size_t sheetCount() const noexcept { return index_->sheets.size(); }
    [[nodiscard]] std::span<const SheetDescriptor> sheets() const noexcept { return index_->sheets; }

    [[nodiscard]] std::optional<size_t> findSheetIndex(uint32_t id) const noexcept;
    [[nodiscard]] bool hasSprite(uint32_t id) const noexcept;

    // ISpriteSource
    [[nodiscard]] AsyncPreviewDecodeMode
    asyncPreviewDecodeMode() const noexcept override {
        return AsyncPreviewDecodeMode::SharedSourceWorkers;
    }
    [[nodiscard]] uint32_t getSpriteCount() const override { return index_->max_sprite_id; }
    [[nodiscard]] uint32_t getSignature() const override { return 0u; }
    [[nodiscard]] bool isTransparent() const override { return true; }
    [[nodiscard]] uint64_t getContentFingerprint() const noexcept override { return index_->content_fingerprint; }
    [[nodiscard]] std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t sprite_id) const override;
    [[nodiscard]] std::optional<DecodedSprite> loadDecodedSprite(uint32_t sprite_id) override;
    [[nodiscard]] std::optional<DecodedSprite> loadDecodedSpriteUncached(uint32_t sprite_id) override;
    [[nodiscard]] std::unique_ptr<ISpriteSource> createThreadLocalReader() const override;
    [[nodiscard]] bool hasVisiblePixels(uint32_t sprite_id) override;

private:
    struct ImmutableSheetIndex {
        std::filesystem::path assets_dir;
        std::vector<SheetDescriptor> sheets;
        uint32_t max_sprite_id = 0;
        uint64_t content_fingerprint = 0;
    };

    class ThreadLocalReader;

    struct CachedSheetSlot {
        std::shared_ptr<std::vector<uint8_t>> pixels;
        std::list<size_t>::iterator lru_it;
        bool in_lru = false;
    };

    [[nodiscard]] std::shared_ptr<std::vector<uint8_t>> getOrDecodeSheet(size_t sheet_index) const;
    void touchCacheSlotLocked(size_t sheet_index) const noexcept;
    void pruneCacheLocked(size_t keep_sheet_index) const noexcept;

    std::shared_ptr<const ImmutableSheetIndex> index_;
    CatalogContentDocument catalog_doc_;
    size_t cache_limit_ = kDecodedSheetCacheLimit;

    mutable std::mutex cache_mutex_;
    mutable std::vector<CachedSheetSlot> cache_slots_;
    mutable std::list<size_t> lru_order_;
    mutable std::unordered_map<size_t, std::shared_future<std::shared_ptr<std::vector<uint8_t>>>> in_flight_decodes_;
};

} // namespace MapEditor::IO
