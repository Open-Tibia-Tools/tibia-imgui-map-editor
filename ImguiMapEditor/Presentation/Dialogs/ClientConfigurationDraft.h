#pragma once

#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "Services/ClientAssetDetector.h"
#include <cctype>
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

namespace MapEditor {
namespace Presentation {

enum class ClientReadinessStatus : uint8_t {
    Ready,
    MissingFiles,
    NeedsSetup
};

enum class ClientSortColumn : uint8_t {
    Name = 0,
    Version = 1,
    Type = 2,
    Default = 3
};

struct ClientReadinessInfo {
    ClientReadinessStatus status = ClientReadinessStatus::NeedsSetup;
    bool has_client_folder = false;
    bool has_metadata = false;
    bool has_sprites = false;
    bool has_items_db = true;
    bool has_items_xml = false;
    bool has_data_dir = false;

    std::string resolved_metadata_path;
    std::string resolved_sprites_path;
    std::string resolved_items_db_path;
    std::string resolved_items_xml_path;
    std::string resolved_data_dir_path;
    std::string items_db_hint;
    std::string items_xml_hint;

    Services::AssetSourceOrigin metadata_origin = Services::AssetSourceOrigin::None;
    Services::AssetSourceOrigin sprites_origin = Services::AssetSourceOrigin::None;
    Services::AssetSourceOrigin items_db_origin = Services::AssetSourceOrigin::None;
    Services::AssetSourceOrigin items_xml_origin = Services::AssetSourceOrigin::None;
    Services::AssetSourceOrigin data_dir_origin = Services::AssetSourceOrigin::None;

    std::vector<std::string> missing_files;
    std::string summary;
};

struct ClientConfigDraft {
    Domain::ClientVersion client;
    bool is_dirty = false;
    bool is_new = false;
    bool user_edited_name = false;
    bool user_edited_desc = false;

    Services::AssetSourceOrigin metadata_origin = Services::AssetSourceOrigin::None;
    Services::AssetSourceOrigin sprites_origin = Services::AssetSourceOrigin::None;
    Services::AssetSourceOrigin items_db_origin = Services::AssetSourceOrigin::None;
    Services::AssetSourceOrigin items_xml_origin = Services::AssetSourceOrigin::None;
    Services::AssetSourceOrigin data_dir_origin = Services::AssetSourceOrigin::None;

    std::unordered_map<std::string, Domain::PropertyVisualState> property_states;
    std::optional<Services::DetailedAssetDetection> last_detection;
    ClientReadinessInfo readiness;
};

[[nodiscard]] inline bool hasRuntimeRelevantChanges(const Domain::ClientVersion& a,
                                                    const Domain::ClientVersion& b) {
    return a.getVersion() != b.getVersion() ||
           a.getClientPath() != b.getClientPath() ||
           a.getDataDirectory() != b.getDataDirectory() ||
           a.getMetadataFile() != b.getMetadataFile() ||
           a.getSpritesFile() != b.getSpritesFile() ||
           a.getCustomItemsDbPath() != b.getCustomItemsDbPath() ||
           a.getCustomItemsXmlPath() != b.getCustomItemsXmlPath() ||
           a.getDataSource() != b.getDataSource() ||
           a.getDatFormat() != b.getDatFormat() ||
           a.isTransparent() != b.isTransparent() ||
           a.supportsExtendedSprites() != b.supportsExtendedSprites() ||
           a.supportsFrameDurations() != b.supportsFrameDurations() ||
           a.supportsFrameGroups() != b.supportsFrameGroups();
}

[[nodiscard]] inline std::string formatClientVersionNumber(uint32_t version) {
    if (version == 0u) return "-";
    if (version >= 100u) {
        return std::format("{}.{:02}", version / 100u, version % 100u);
    }
    return std::to_string(version);
}

[[nodiscard]] inline const char* formatDataSourceShort(Domain::ItemDataSource ds) noexcept {
    switch (ds) {
    case Domain::ItemDataSource::OTB: return "OTB";
    case Domain::ItemDataSource::SRV: return "SRV";
    case Domain::ItemDataSource::DAT: return "DAT";
    case Domain::ItemDataSource::Protobuf: return "PROTO";
    default: return "???";
    }
}

[[nodiscard]] inline std::string toLowerAscii(std::string_view sv) {
    std::string out(sv);
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

[[nodiscard]] inline std::filesystem::path normalizeNativePath(const std::filesystem::path& p) {
    if (p.empty()) return {};
    auto norm = p.lexically_normal().make_preferred();
    if (norm.has_relative_path() && norm.filename().empty()) {
        norm = norm.parent_path();
    }
    return norm;
}

[[nodiscard]] inline std::string formatNativePath(const std::filesystem::path& p) {
    return normalizeNativePath(p).string();
}

[[nodiscard]] inline std::optional<std::string> tryRelativeToBaseDir(
    const std::filesystem::path& child_path,
    const std::filesystem::path& base_dir) {
    if (child_path.empty() || base_dir.empty()) return std::nullopt;
    if (child_path.is_relative()) {
        const std::string gen = normalizeNativePath(child_path).generic_string();
        if (gen.empty() || gen == "." || gen.starts_with("..")) return std::nullopt;
        return gen;
    }

    std::error_code ec;
    const auto norm_child = normalizeNativePath(child_path);
    auto norm_base = normalizeNativePath(base_dir);
    if (norm_base.is_relative()) {
        const auto abs_base = std::filesystem::absolute(norm_base, ec);
        if (!ec && !abs_base.empty()) norm_base = normalizeNativePath(abs_base);
        ec.clear();
    }

    std::filesystem::path rel = std::filesystem::relative(norm_child, norm_base, ec);
    if (ec || rel.empty()) {
        rel = norm_child.lexically_relative(norm_base);
    }
    std::string gen = rel.generic_string();
    if (!gen.empty() && gen != "." && !gen.starts_with("..")) {
        return gen;
    }

#ifdef _WIN32
    const std::string child_gen = norm_child.generic_string();
    const std::string base_gen = norm_base.generic_string();
    const std::string child_low = toLowerAscii(child_gen);
    const std::string base_low = toLowerAscii(base_gen);
    if (child_low.size() > base_low.size() && child_low.starts_with(base_low) &&
        (base_low.ends_with('/') || child_low[base_low.size()] == '/')) {
        const size_t offset = base_low.ends_with('/') ? base_low.size() : (base_low.size() + 1u);
        std::string sub = child_gen.substr(offset);
        if (!sub.empty() && sub != "." && !sub.starts_with("..")) return sub;
    }
#endif
    return std::nullopt;
}

[[nodiscard]] inline std::optional<std::string> tryRelativeToClientDir(
    const std::filesystem::path& file_path,
    const std::filesystem::path& client_dir) {
    return tryRelativeToBaseDir(file_path, client_dir);
}

[[nodiscard]] inline bool pathsEquivalent(const std::filesystem::path& a,
                                          const std::filesystem::path& b) {
    if (a.empty() || b.empty()) return a.empty() && b.empty();
    std::error_code ec;
    if (std::filesystem::equivalent(a, b, ec) && !ec) return true;
    const std::string na = normalizeNativePath(a).generic_string();
    const std::string nb = normalizeNativePath(b).generic_string();
#ifdef _WIN32
    return toLowerAscii(na) == toLowerAscii(nb);
#else
    return na == nb;
#endif
}

[[nodiscard]] inline std::string folderLeafName(const std::filesystem::path& folder) {
    if (folder.empty()) return {};
    std::string leaf = folder.filename().string();
    if (leaf.empty() && folder.has_parent_path()) {
        leaf = folder.parent_path().filename().string();
    }
    return leaf;
}

[[nodiscard]] inline bool isAutoClientItemsDb(const std::filesystem::path& items_db_path,
                                              const std::filesystem::path& client_dir) {
    const auto rel = tryRelativeToClientDir(items_db_path, client_dir);
    if (!rel.has_value()) return false;
    std::string low = toLowerAscii(*rel);
    for (char& ch : low) if (ch == '\\') ch = '/';
    return low == "items.otb" || low == "items.srv" ||
           low == "items/items.otb" || low == "items/items.srv";
}

[[nodiscard]] inline bool isPlaceholderClientName(std::string_view raw) {
    while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.front())) != 0) raw.remove_prefix(1);
    while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.back())) != 0) raw.remove_suffix(1);
    return raw.empty() || raw.starts_with("New Client");
}

[[nodiscard]] inline std::string formatDefaultNameFromTemplate(const Domain::ClientTemplate& tpl) {
    if (!tpl.name.empty()) {
        if (std::isdigit(static_cast<unsigned char>(tpl.name.front())) != 0) {
            return "Tibia " + tpl.name;
        }
        return tpl.name;
    }
    if (tpl.version > 0u) {
        return "Tibia " + formatClientVersionNumber(tpl.version);
    }
    return "Tibia Client";
}

[[nodiscard]] inline bool parseHexSignature(std::string_view raw, uint32_t& out_val) {
    while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.front())) != 0) raw.remove_prefix(1);
    while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.back())) != 0) raw.remove_suffix(1);
    if (raw.empty()) { out_val = 0; return true; }
    if (raw.starts_with("0x") || raw.starts_with("0X")) raw.remove_prefix(2);
    if (raw.empty() || raw.size() > 8u) return false;
    uint32_t parsed = 0;
    const auto [ptr, ec] = std::from_chars(raw.data(), raw.data() + raw.size(), parsed, 16);
    if (ec != std::errc{} || ptr != raw.data() + raw.size()) return false;
    out_val = parsed;
    return true;
}

[[nodiscard]] inline std::filesystem::path resolveBundledItemsDbPath(
    const Domain::ClientVersion& cv, const std::filesystem::path& data_root) {
    if (cv.getDataSource() != Domain::ItemDataSource::OTB &&
        cv.getDataSource() != Domain::ItemDataSource::SRV) return {};
    const char* expected = (cv.getDataSource() == Domain::ItemDataSource::SRV) ? "items.srv" : "items.otb";
    std::error_code ec;
    const auto resolved_dir = cv.resolveDataPath(data_root);
    if (!resolved_dir.empty() && std::filesystem::is_regular_file(resolved_dir / expected, ec)) {
        return normalizeNativePath(resolved_dir / expected);
    }
    if (!data_root.empty() && std::filesystem::is_regular_file(data_root / expected, ec)) {
        return normalizeNativePath(data_root / expected);
    }
    return {};
}

[[nodiscard]] inline std::filesystem::path resolveBundledItemsXmlPath(
    const Domain::ClientVersion& cv, const std::filesystem::path& data_root) {
    const auto resolved_dir = cv.resolveDataPath(data_root);
    if (resolved_dir.empty()) return {};
    std::error_code ec;
    if (std::filesystem::is_regular_file(resolved_dir / "items" / "items.xml", ec)) {
        return normalizeNativePath(resolved_dir / "items" / "items.xml");
    }
    if (std::filesystem::is_regular_file(resolved_dir / "items.xml", ec)) {
        return normalizeNativePath(resolved_dir / "items.xml");
    }
    return {};
}

[[nodiscard]] inline std::filesystem::path findClientFolderItemsDb(
    const std::filesystem::path& client_dir, Domain::ItemDataSource ds) {
    if (client_dir.empty() || ds == Domain::ItemDataSource::DAT ||
        ds == Domain::ItemDataSource::Protobuf) return {};
    const bool prefer_srv = (ds == Domain::ItemDataSource::SRV);
    const char* cands[4] = {
        prefer_srv ? "items.srv" : "items.otb", prefer_srv ? "items.otb" : "items.srv",
        prefer_srv ? "items/items.srv" : "items/items.otb", prefer_srv ? "items/items.otb" : "items/items.srv",
    };
    std::error_code ec;
    for (const char* name : cands) {
        const auto p = client_dir / name;
        if (std::filesystem::is_regular_file(p, ec)) return normalizeNativePath(p);
    }
    return {};
}

[[nodiscard]] inline std::pair<std::string, Services::AssetSourceOrigin> resolveAssetFileStorage(
    const std::string& file, const std::filesystem::path& client_dir,
    Services::AssetSourceOrigin fallback_origin) {
    if (file.empty()) return {{}, Services::AssetSourceOrigin::None};
    const std::filesystem::path p(file);
    if (auto rel = tryRelativeToClientDir(p, client_dir); rel.has_value()) {
        return {*rel, Services::AssetSourceOrigin::ClientFolder};
    }
    return {p.is_absolute() ? formatNativePath(p) : file,
            p.is_absolute() ? Services::AssetSourceOrigin::UserOverride : fallback_origin};
}

} // namespace Presentation
} // namespace MapEditor
