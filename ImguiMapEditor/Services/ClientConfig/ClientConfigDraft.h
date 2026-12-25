#pragma once

#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "Services/ClientAssetDetector.h"
#include "Utils/PathUtf8.h"
#include <cstdint>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace MapEditor::Services::ClientConfig {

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

    AssetSourceOrigin metadata_origin = AssetSourceOrigin::None;
    AssetSourceOrigin sprites_origin = AssetSourceOrigin::None;
    AssetSourceOrigin items_db_origin = AssetSourceOrigin::None;
    AssetSourceOrigin items_xml_origin = AssetSourceOrigin::None;
    AssetSourceOrigin data_dir_origin = AssetSourceOrigin::None;

    std::vector<std::string> missing_files;
    std::string summary;
};

struct ClientConfigDraft {
    Domain::ClientVersion client;
    bool is_dirty = false;
    bool is_new = false;
    bool user_edited_name = false;
    bool user_edited_desc = false;

    AssetSourceOrigin metadata_origin = AssetSourceOrigin::None;
    AssetSourceOrigin sprites_origin = AssetSourceOrigin::None;
    AssetSourceOrigin items_db_origin = AssetSourceOrigin::None;
    AssetSourceOrigin items_xml_origin = AssetSourceOrigin::None;
    AssetSourceOrigin data_dir_origin = AssetSourceOrigin::None;

    std::unordered_map<std::string, Domain::PropertyVisualState> property_states;
    std::optional<DetailedAssetDetection> last_detection;
    ClientReadinessInfo readiness;
};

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

[[nodiscard]] inline std::filesystem::path normalizeNativePath(const std::filesystem::path& p) {
    if (p.empty()) return {};
    auto norm = p.lexically_normal().make_preferred();
    if (norm.has_relative_path() && norm.filename().empty()) {
        norm = norm.parent_path();
    }
    return norm;
}

[[nodiscard]] inline std::string formatNativePath(const std::filesystem::path& p) {
    return Utils::fromUtf8Path(normalizeNativePath(p));
}

} // namespace MapEditor::Services::ClientConfig
