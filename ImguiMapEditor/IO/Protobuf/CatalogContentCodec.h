#pragma once

#include "Domain/ClientVersion.h"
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

    /**
     * Locate catalog-content.json from configured metadata/sprites filenames
     * and client directory (assets/catalog-content.json or catalog-content.json).
     */
    [[nodiscard]] static std::filesystem::path findCatalogPath(
        const std::filesystem::path& client_path,
        std::string_view metadata_file = {},
        std::string_view sprites_file = {});

    /**
     * Locate catalog-content.json for a ClientVersion (with optional client_path override).
     */
    [[nodiscard]] static std::filesystem::path findCatalogPath(
        const Domain::ClientVersion& client_version,
        const std::filesystem::path& client_path_override = {});

    /**
     * Locate appearances-*.dat referenced by a parsed CatalogContentDocument
     * (falling back to configured .dat or directory scan only when the catalog
     * does not declare an appearances entry).
     */
    [[nodiscard]] static std::filesystem::path findAppearancesPath(
        const std::filesystem::path& catalog_path,
        const std::filesystem::path& client_path,
        const CatalogContentDocument& doc,
        const std::filesystem::path& configured_metadata_path = {});

    /**
     * Parse catalog-content.json (via nlohmann::json) and resolve the
     * authoritative appearances-*.dat file for a ClientVersion.
     */
    [[nodiscard]] static std::filesystem::path resolveAppearancesPath(
        const Domain::ClientVersion& client_version,
        const std::filesystem::path& client_path_override = {});

    /**
     * Authoritative Protobuf readiness check: verifies catalog-content.json
     * parses cleanly and its resolved appearances file exists on disk.
     */
    [[nodiscard]] static bool validateClientProtobufFiles(
        const Domain::ClientVersion& client_version,
        std::string* out_error = nullptr,
        const std::filesystem::path& client_path_override = {});
};

} // namespace MapEditor::IO
