#include "CatalogContentCodec.h"
#include "IO/SidecarPathUtils.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"

#include <algorithm>
#include <array>
#include <format>
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>
#include <system_error>

namespace MapEditor::IO {
namespace {

constexpr uint16_t kProtobufSheetPixels = 384u;

consteval SpriteSheetLayoutInfo makeLayout(uint8_t sprite_type, uint16_t width, uint16_t height) noexcept {
    const uint16_t columns = static_cast<uint16_t>(kProtobufSheetPixels / width);
    const uint16_t rows = static_cast<uint16_t>(kProtobufSheetPixels / height);
    return SpriteSheetLayoutInfo{
        .spriteType = sprite_type,
        .width = width,
        .height = height,
        .columns = columns,
        .rows = rows,
        .capacity = static_cast<uint16_t>(columns * rows),
    };
}

constexpr std::array<SpriteSheetLayoutInfo, 36> kSpriteSheetLayouts{{
    // 0..3
    makeLayout(0u, 32u, 32u),
    makeLayout(1u, 32u, 64u),
    makeLayout(2u, 64u, 32u),
    makeLayout(3u, 64u, 64u),
    // 4..7
    makeLayout(4u, 32u, 96u),
    makeLayout(5u, 32u, 128u),
    makeLayout(6u, 32u, 192u),
    makeLayout(7u, 32u, 384u),
    // 8..11
    makeLayout(8u, 64u, 96u),
    makeLayout(9u, 64u, 128u),
    makeLayout(10u, 64u, 192u),
    makeLayout(11u, 64u, 384u),
    // 12..17
    makeLayout(12u, 96u, 32u),
    makeLayout(13u, 96u, 64u),
    makeLayout(14u, 96u, 96u),
    makeLayout(15u, 96u, 128u),
    makeLayout(16u, 96u, 192u),
    makeLayout(17u, 96u, 384u),
    // 18..23
    makeLayout(18u, 128u, 32u),
    makeLayout(19u, 128u, 64u),
    makeLayout(20u, 128u, 96u),
    makeLayout(21u, 128u, 128u),
    makeLayout(22u, 128u, 192u),
    makeLayout(23u, 128u, 384u),
    // 24..29
    makeLayout(24u, 192u, 32u),
    makeLayout(25u, 192u, 64u),
    makeLayout(26u, 192u, 96u),
    makeLayout(27u, 192u, 128u),
    makeLayout(28u, 192u, 192u),
    makeLayout(29u, 192u, 384u),
    // 30..35
    makeLayout(30u, 384u, 32u),
    makeLayout(31u, 384u, 64u),
    makeLayout(32u, 384u, 96u),
    makeLayout(33u, 384u, 128u),
    makeLayout(34u, 384u, 192u),
    makeLayout(35u, 384u, 384u),
}};

template <typename UInt>
[[nodiscard]] bool readBoundedUnsigned(const nlohmann::json& obj,
                                       std::string_view key,
                                       UInt& out,
                                       std::string& error,
                                       size_t entry_index) {
    const auto it = obj.find(key);
    if (it == obj.end()) {
        error = std::format("Sprite entry at index {} is missing '{}'.", entry_index, key);
        return false;
    }
    if (!it->is_number_integer()) {
        error = std::format("Sprite entry at index {} field '{}' must be an integer.", entry_index, key);
        return false;
    }
    uint64_t parsed = 0;
    if (it->is_number_unsigned()) {
        parsed = it->get<uint64_t>();
    } else {
        const int64_t signed_val = it->get<int64_t>();
        if (signed_val < 0) {
            error = std::format("Sprite entry at index {} field '{}' must be non-negative.", entry_index, key);
            return false;
        }
        parsed = static_cast<uint64_t>(signed_val);
    }
    if (parsed > static_cast<uint64_t>(std::numeric_limits<UInt>::max())) {
        error = std::format("Sprite entry at index {} field '{}' value {} overflows target width.", entry_index, key, parsed);
        return false;
    }
    out = static_cast<UInt>(parsed);
    return true;
}

} // namespace

std::optional<std::string> CatalogContentDocument::appearancesFile() const {
    for (const auto& entry : entries) {
        if (entry.kind == CatalogEntryKind::Appearances && !entry.file.empty()) {
            return entry.file;
        }
    }
    return std::nullopt;
}

std::vector<CatalogSpriteSheetEntry> CatalogContentDocument::spriteSheets() const {
    std::vector<CatalogSpriteSheetEntry> result;
    for (const auto& entry : entries) {
        if (entry.kind == CatalogEntryKind::Sprite && entry.sprite.has_value()) {
            result.push_back(*entry.sprite);
        }
    }
    return result;
}

uint32_t CatalogContentDocument::maxSpriteId() const noexcept {
    uint32_t max_id = 0;
    for (const auto& entry : entries) {
        if (entry.kind == CatalogEntryKind::Sprite && entry.sprite.has_value()) {
            max_id = std::max(max_id, entry.sprite->lastSpriteId);
        }
    }
    return max_id;
}

bool CatalogContentDocument::validate(std::vector<std::string>& warnings, std::string& error) const {
    error.clear();

    size_t appearances_count = 0;
    bool has_non_empty_appearances = false;
    for (const auto& entry : entries) {
        if (entry.kind == CatalogEntryKind::Appearances) {
            ++appearances_count;
            if (!entry.file.empty()) {
                if (!isSafeSidecarPath(entry.file)) {
                    error = std::format("Appearances file '{}' is not a safe relative path.",
                                        entry.file);
                    return false;
                }
                has_non_empty_appearances = true;
            }
        }
    }

    if (appearances_count == 0u) {
        warnings.push_back("Catalog does not contain an appearances entry.");
    } else if (!has_non_empty_appearances) {
        warnings.push_back("Catalog appearances entry has an empty file path.");
    } else if (appearances_count > 1u) {
        warnings.push_back("Catalog contains multiple appearances entries; using the first non-empty entry.");
    }

    struct SpriteRangeRef {
        uint32_t firstSpriteId = 0;
        uint32_t lastSpriteId = 0;
        std::string file;
    };
    std::vector<SpriteRangeRef> ranges;

    for (size_t i = 0; i < entries.size(); ++i) {
        const auto& entry = entries[i];
        if (entry.kind != CatalogEntryKind::Sprite) {
            continue;
        }
        if (!entry.sprite.has_value()) {
            error = std::format("Sprite catalog entry at index {} is missing sprite metadata.", i);
            return false;
        }

        const auto& sheet = *entry.sprite;
        if (sheet.file.empty()) {
            warnings.push_back(std::format("Sprite sheet entry at index {} has an empty file path.", i));
        } else if (!isSafeSidecarPath(sheet.file)) {
            error = std::format("Sprite sheet '{}' is not a safe relative path.", sheet.file);
            return false;
        }

        const auto layout = CatalogContentCodec::spriteSheetLayoutInfo(sheet.spriteType);
        if (!layout.has_value()) {
            error = std::format("Sprite sheet '{}' has invalid spritetype {} (expected 0..35).",
                                sheet.file, sheet.spriteType);
            return false;
        }

        if (sheet.firstSpriteId > sheet.lastSpriteId) {
            error = std::format("Sprite sheet '{}' has invalid sprite range [{}, {}].",
                                sheet.file, sheet.firstSpriteId, sheet.lastSpriteId);
            return false;
        }

        const uint64_t count = static_cast<uint64_t>(sheet.lastSpriteId) - sheet.firstSpriteId + 1ull;
        if (count > static_cast<uint64_t>(layout->capacity)) {
            error = std::format("Sprite sheet '{}' range [{}, {}] contains {} sprites, exceeding layout {} capacity {}.",
                                sheet.file, sheet.firstSpriteId, sheet.lastSpriteId,
                                count, sheet.spriteType, layout->capacity);
            return false;
        }

        ranges.push_back(SpriteRangeRef{sheet.firstSpriteId, sheet.lastSpriteId, sheet.file});
    }

    std::sort(ranges.begin(), ranges.end(), [](const SpriteRangeRef& a, const SpriteRangeRef& b) {
        return a.firstSpriteId != b.firstSpriteId
                   ? a.firstSpriteId < b.firstSpriteId
                   : a.lastSpriteId < b.lastSpriteId;
    });

    for (size_t i = 1; i < ranges.size(); ++i) {
        const auto& prev = ranges[i - 1u];
        const auto& curr = ranges[i];
        if (curr.firstSpriteId <= prev.lastSpriteId) {
            error = std::format("Sprite sheet '{}' range [{}, {}] overlaps '{}' range [{}, {}].",
                                curr.file, curr.firstSpriteId, curr.lastSpriteId,
                                prev.file, prev.firstSpriteId, prev.lastSpriteId);
            return false;
        }
    }

    return true;
}

std::optional<SpriteSheetLayoutInfo> CatalogContentCodec::spriteSheetLayoutInfo(uint8_t sprite_type) noexcept {
    if (sprite_type >= kSpriteSheetLayouts.size()) {
        return std::nullopt;
    }
    return kSpriteSheetLayouts[sprite_type];
}

std::optional<uint8_t> CatalogContentCodec::findSpriteSheetLayout(uint16_t width, uint16_t height) noexcept {
    for (const auto& info : kSpriteSheetLayouts) {
        if (info.width == width && info.height == height) {
            return info.spriteType;
        }
    }
    return std::nullopt;
}

bool CatalogContentCodec::loadFromJson(std::string_view json_text,
                                       CatalogContentDocument& out,
                                       std::string& error) {
    out = {};
    error.clear();

    if (json_text.size() >= 3u &&
        static_cast<uint8_t>(json_text[0]) == 0xEFu &&
        static_cast<uint8_t>(json_text[1]) == 0xBBu &&
        static_cast<uint8_t>(json_text[2]) == 0xBFu) {
        json_text.remove_prefix(3u);
    }

    nlohmann::json root;
    try {
        root = nlohmann::json::parse(json_text.begin(), json_text.end());
    } catch (const std::exception& e) {
        error = std::format("Failed to parse catalog-content.json: {}", e.what());
        return false;
    }

    if (!root.is_array()) {
        error = "Invalid catalog-content.json: root must be a JSON array.";
        return false;
    }

    CatalogContentDocument parsed;
    parsed.entries.reserve(root.size());

    for (size_t i = 0; i < root.size(); ++i) {
        const auto& entry = root[i];
        if (!entry.is_object()) {
            error = std::format("Invalid catalog-content.json: entry at index {} must be a JSON object.", i);
            return false;
        }

        CatalogRawEntry raw;
        if (const auto type_it = entry.find("type"); type_it != entry.end()) {
            if (!type_it->is_string()) {
                error = std::format("Invalid catalog-content.json: entry at index {} has non-string 'type'.", i);
                return false;
            }
            raw.typeString = type_it->get<std::string>();
        }

        if (raw.typeString == "appearances") {
            raw.kind = CatalogEntryKind::Appearances;
            if (const auto file_it = entry.find("file"); file_it != entry.end()) {
                if (!file_it->is_string()) {
                    error = std::format("Appearances entry at index {} has non-string 'file'.", i);
                    return false;
                }
                raw.file = file_it->get<std::string>();
            }
        } else if (raw.typeString == "sprite") {
            raw.kind = CatalogEntryKind::Sprite;
            CatalogSpriteSheetEntry sheet;

            if (const auto file_it = entry.find("file"); file_it != entry.end()) {
                if (!file_it->is_string()) {
                    error = std::format("Sprite entry at index {} has non-string 'file'.", i);
                    return false;
                }
                sheet.file = file_it->get<std::string>();
            }

            if (!readBoundedUnsigned(entry, "spritetype", sheet.spriteType, error, i) ||
                !readBoundedUnsigned(entry, "firstspriteid", sheet.firstSpriteId, error, i) ||
                !readBoundedUnsigned(entry, "lastspriteid", sheet.lastSpriteId, error, i)) {
                return false;
            }

            if (const auto area_it = entry.find("area"); area_it != entry.end() && !area_it->is_null()) {
                uint32_t area_val = 0;
                if (!readBoundedUnsigned(entry, "area", area_val, error, i)) {
                    return false;
                }
                sheet.area = area_val;
            }

            raw.file = sheet.file;
            raw.sprite = std::move(sheet);
        } else {
            raw.kind = CatalogEntryKind::Other;
            if (const auto file_it = entry.find("file"); file_it != entry.end() && file_it->is_string()) {
                raw.file = file_it->get<std::string>();
            }
        }

        parsed.entries.push_back(std::move(raw));
    }

    out = std::move(parsed);
    return true;
}

bool CatalogContentCodec::loadFromFile(const std::filesystem::path& path,
                                       CatalogContentDocument& out,
                                       std::string& error) {
    out = {};
    error.clear();
    if (path.empty()) {
        error = "Catalog path is empty.";
        return false;
    }

    const std::string path_utf8 = Utils::fromUtf8Path(path);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        error = std::format("Catalog file '{}' does not exist or is not a regular file.", path_utf8);
        return false;
    }

    const uintmax_t file_size = std::filesystem::file_size(path, ec);
    if (ec) {
        error = std::format("Failed to query size of '{}': {}", path_utf8,
                            Utils::formatErrorCode(ec));
        return false;
    }

    std::ifstream stream(path, std::ios::in | std::ios::binary);
    if (!stream.is_open()) {
        error = std::format("Failed to open catalog file '{}'.", path_utf8);
        return false;
    }

    std::string content(static_cast<size_t>(file_size), '\0');
    if (file_size > 0u) {
        stream.read(content.data(), static_cast<std::streamsize>(file_size));
        if (!stream.good() && static_cast<size_t>(stream.gcount()) != static_cast<size_t>(file_size)) {
            error = std::format("Failed to read catalog file '{}'.", path_utf8);
            return false;
        }
    }

    return loadFromJson(content, out, error);
}

namespace {

[[nodiscard]] bool isCatalogRegularFile(const std::filesystem::path& path) noexcept {
    std::error_code ec;
    return !path.empty() && std::filesystem::is_regular_file(path, ec) && !ec;
}

[[nodiscard]] bool isJsonFilePath(const std::filesystem::path& path) {
    if (path.empty()) return false;
    return Utils::equalsIgnoreCaseAscii(Utils::fromUtf8Path(path.extension()), ".json") ||
           Utils::equalsIgnoreCaseAscii(Utils::fromUtf8Path(path.filename()), "catalog-content.json");
}

[[nodiscard]] bool isDistinctPathOverride(
    const std::filesystem::path& configured_client_path,
    const std::filesystem::path& override_path) {
    return !override_path.empty() &&
           Utils::pathComparisonKey(override_path) !=
               Utils::pathComparisonKey(configured_client_path);
}

[[nodiscard]] bool isPathWithinBase(
    const std::filesystem::path& candidate,
    const std::filesystem::path& base_dir) {
    if (candidate.empty() || base_dir.empty()) {
        return false;
    }
    const std::filesystem::path rel =
        candidate.lexically_normal().lexically_relative(
            base_dir.lexically_normal());
    if (rel.empty() || rel.is_absolute()) {
        return false;
    }
    for (const auto& part : rel) {
        if (part == "..") {
            return false;
        }
    }
    return true;
}

[[nodiscard]] std::filesystem::path resolveConfiguredFile(
    const std::filesystem::path& base_dir,
    std::string_view raw,
    bool force_within_base = false) {
    if (raw.empty()) return {};
    const std::filesystem::path p = Utils::toUtf8Path(raw);
    if (p.is_absolute()) {
        if (!force_within_base) {
            return p.lexically_normal();
        }
        return isPathWithinBase(p, base_dir) ? p.lexically_normal()
                                             : std::filesystem::path{};
    }
    if (base_dir.empty() || !isSafeSidecarPath(raw)) {
        return {};
    }
    return (base_dir / p).lexically_normal();
}

[[nodiscard]] bool isAppearancesDatName(const std::filesystem::path& path) {
    const std::string fn = Utils::toLowerAscii(Utils::fromUtf8Path(path.filename()));
    return (fn.starts_with("appearances-") || fn == "appearances.dat") && fn.ends_with(".dat");
}

[[nodiscard]] std::filesystem::path findCatalogPathImpl(
    const std::filesystem::path& client_path,
    std::string_view metadata_file,
    std::string_view sprites_file,
    bool fail_closed_on_explicit) {
    if (!sprites_file.empty()) {
        const auto spr = resolveConfiguredFile(client_path, sprites_file,
                                               !client_path.empty());
        if (isJsonFilePath(Utils::toUtf8Path(sprites_file))) {
            if (isJsonFilePath(spr) && isCatalogRegularFile(spr)) {
                return spr;
            }
            if (fail_closed_on_explicit) {
                return {};
            }
        }
    }
    if (!metadata_file.empty()) {
        const auto meta = resolveConfiguredFile(client_path, metadata_file,
                                                !client_path.empty());
        if (isJsonFilePath(Utils::toUtf8Path(metadata_file))) {
            if (isJsonFilePath(meta) && isCatalogRegularFile(meta)) {
                return meta;
            }
            if (fail_closed_on_explicit) {
                return {};
            }
        } else if (!meta.empty()) {
            const auto sibling = (meta.parent_path() / "catalog-content.json").lexically_normal();
            if (isCatalogRegularFile(sibling)) {
                return sibling;
            }
        }
    }
    if (!client_path.empty()) {
        for (const auto& cand : {client_path / "assets" / "catalog-content.json",
                                 client_path / "catalog-content.json"}) {
            if (isCatalogRegularFile(cand)) {
                return cand.lexically_normal();
            }
        }
    }
    return {};
}

} // namespace

std::filesystem::path CatalogContentCodec::findCatalogPath(
    const std::filesystem::path& client_path,
    std::string_view metadata_file,
    std::string_view sprites_file) {
    // Non-strict fallback supports folder-browsing discovery (ClientAssetDetector)
    // when a previously configured JSON path does not exist inside a new folder.
    return findCatalogPathImpl(client_path, metadata_file, sprites_file,
                               /*fail_closed_on_explicit=*/false);
}

std::filesystem::path CatalogContentCodec::findCatalogPath(
    const Domain::ClientVersion& client_version,
    const std::filesystem::path& client_path_override) {
    if (isDistinctPathOverride(client_version.getClientPath(),
                               client_path_override)) {
        return findCatalogPathImpl(client_path_override,
                                   client_version.getMetadataFile(),
                                   client_version.getSpritesFile(),
                                   /*fail_closed_on_explicit=*/true);
    }
    if (!client_version.getSpritesFile().empty() &&
        isJsonFilePath(Utils::toUtf8Path(client_version.getSpritesFile()))) {
        const auto spr = client_version.getSprPath();
        return isCatalogRegularFile(spr) ? spr.lexically_normal()
                                  : std::filesystem::path{};
    }
    if (!client_version.getMetadataFile().empty() &&
        isJsonFilePath(Utils::toUtf8Path(client_version.getMetadataFile()))) {
        const auto meta = client_version.getDatPath();
        return isCatalogRegularFile(meta) ? meta.lexically_normal()
                                   : std::filesystem::path{};
    }
    const auto direct = client_version.getCatalogPath();
    if (isJsonFilePath(direct) && isCatalogRegularFile(direct)) {
        return direct.lexically_normal();
    }
    return findCatalogPath(client_version.getClientPath(),
                           client_version.getMetadataFile(),
                           client_version.getSpritesFile());
}

std::filesystem::path CatalogContentCodec::findAppearancesPath(
    const std::filesystem::path& catalog_path,
    const std::filesystem::path& client_path,
    const CatalogContentDocument& doc,
    const std::filesystem::path& configured_metadata_path) {
    if (catalog_path.empty()) {
        return {};
    }
    const auto catalog_dir = catalog_path.parent_path();

    if (const auto app_file = doc.appearancesFile()) {
        if (!isSafeSidecarPath(*app_file)) {
            return {};
        }
        const std::filesystem::path app_rel = Utils::toUtf8Path(*app_file);
        if (isCatalogRegularFile(catalog_dir / app_rel)) {
            return (catalog_dir / app_rel).lexically_normal();
        }
        if (!client_path.empty()) {
            for (const auto& cand : {client_path / app_rel, client_path / "assets" / app_rel}) {
                if (isCatalogRegularFile(cand)) {
                    return cand.lexically_normal();
                }
            }
        }
        return {};
    }

    if (!configured_metadata_path.empty() &&
        Utils::equalsIgnoreCaseAscii(
            Utils::fromUtf8Path(configured_metadata_path.extension()), ".dat")) {
        return isCatalogRegularFile(configured_metadata_path)
                   ? configured_metadata_path.lexically_normal()
                   : std::filesystem::path{};
    }

    std::error_code ec;
    if (catalog_dir.empty() || !std::filesystem::is_directory(catalog_dir, ec) || ec) {
        return {};
    }
    std::filesystem::directory_iterator it(catalog_dir, ec);
    std::vector<std::filesystem::path> matches;
    for (; !ec && it != std::filesystem::directory_iterator{}; it.increment(ec)) {
        std::error_code file_ec;
        if (it->is_regular_file(file_ec) && !file_ec && isAppearancesDatName(it->path())) {
            matches.push_back(it->path().lexically_normal());
        }
    }
    if (matches.empty()) {
        return {};
    }
    std::sort(matches.begin(), matches.end());
    return matches.front();
}

std::filesystem::path CatalogContentCodec::resolveAppearancesPath(
    const Domain::ClientVersion& client_version,
    const std::filesystem::path& client_path_override) {
    const auto catalog_path = findCatalogPath(client_version, client_path_override);
    if (catalog_path.empty()) {
        return {};
    }
    CatalogContentDocument doc;
    std::string err;
    if (!loadFromFile(catalog_path, doc, err)) {
        return {};
    }
    const bool has_override = isDistinctPathOverride(
        client_version.getClientPath(), client_path_override);
    const auto& effective_client_path =
        has_override ? client_path_override : client_version.getClientPath();
    return findAppearancesPath(catalog_path, effective_client_path, doc,
                               has_override ? std::filesystem::path{}
                                            : client_version.getDatPath());
}

bool CatalogContentCodec::validateClientProtobufFiles(
    const Domain::ClientVersion& client_version,
    std::string* out_error,
    const std::filesystem::path& client_path_override) {
    const auto catalog_path = findCatalogPath(client_version, client_path_override);
    if (catalog_path.empty() || !isCatalogRegularFile(catalog_path)) {
        if (out_error) {
            *out_error = "Protobuf catalog-content.json was not found.";
        }
        return false;
    }
    CatalogContentDocument doc;
    std::string err;
    if (!loadFromFile(catalog_path, doc, err)) {
        if (out_error) {
            *out_error = err.empty()
                             ? "Failed to parse Protobuf catalog-content.json."
                             : std::move(err);
        }
        return false;
    }
    std::vector<std::string> warnings;
    if (!doc.validate(warnings, err)) {
        if (out_error) {
            *out_error = err.empty()
                             ? "Protobuf catalog-content.json failed validation."
                             : std::move(err);
        }
        return false;
    }
    const bool has_override = isDistinctPathOverride(
        client_version.getClientPath(), client_path_override);
    const auto& effective_client_path =
        has_override ? client_path_override : client_version.getClientPath();
    const auto appearances_path =
        findAppearancesPath(catalog_path, effective_client_path, doc,
                            has_override ? std::filesystem::path{}
                                         : client_version.getDatPath());
    if (appearances_path.empty() || !isCatalogRegularFile(appearances_path)) {
        if (out_error) {
            *out_error = "Appearances .dat file declared in catalog-content.json was not found.";
        }
        return false;
    }
    return true;
}

} // namespace MapEditor::IO
