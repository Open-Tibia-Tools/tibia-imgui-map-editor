#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::IO {

enum class CatalogEntryKind : uint8_t {
    Appearances,
    Sprite,
    Other,
};

struct CatalogSpriteSheetEntry {
    std::string file;
    uint8_t spriteType = 0;
    uint32_t firstSpriteId = 0;
    uint32_t lastSpriteId = 0;
    std::optional<uint32_t> area;

    [[nodiscard]] bool operator==(const CatalogSpriteSheetEntry&) const = default;
};

struct CatalogRawEntry {
    CatalogEntryKind kind = CatalogEntryKind::Other;
    std::string typeString;
    std::string file;
    std::optional<CatalogSpriteSheetEntry> sprite;

    [[nodiscard]] bool operator==(const CatalogRawEntry&) const = default;
};

struct SpriteSheetLayoutInfo {
    uint8_t spriteType = 0;
    uint16_t width = 32;
    uint16_t height = 32;
    uint16_t columns = 12;
    uint16_t rows = 12;
    uint16_t capacity = 144;

    [[nodiscard]] bool operator==(const SpriteSheetLayoutInfo&) const = default;
};

struct CatalogContentDocument {
    std::vector<CatalogRawEntry> entries;

    [[nodiscard]] std::optional<std::string> appearancesFile() const;
    [[nodiscard]] std::vector<CatalogSpriteSheetEntry> spriteSheets() const;
    [[nodiscard]] uint32_t maxSpriteId() const noexcept;
    [[nodiscard]] bool validate(std::vector<std::string>& warnings, std::string& error) const;

    [[nodiscard]] bool operator==(const CatalogContentDocument&) const = default;
};

class CatalogContentCodec {
public:
    CatalogContentCodec() = delete;

    [[nodiscard]] static std::optional<SpriteSheetLayoutInfo> spriteSheetLayoutInfo(uint8_t sprite_type) noexcept;
    [[nodiscard]] static std::optional<uint8_t> findSpriteSheetLayout(uint16_t width, uint16_t height) noexcept;

    [[nodiscard]] static bool loadFromJson(std::string_view json_text,
                                           CatalogContentDocument& out,
                                           std::string& error);

    [[nodiscard]] static bool loadFromFile(const std::filesystem::path& path,
                                           CatalogContentDocument& out,
                                           std::string& error);
};

} // namespace MapEditor::IO
