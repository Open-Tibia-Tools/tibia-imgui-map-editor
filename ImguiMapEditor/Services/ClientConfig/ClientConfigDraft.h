#pragma once

#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "Services/ClientAssetDetector.h"
#include "Utils/PathUtf8.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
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

    bool dat_sig_valid = true;
    bool spr_sig_valid = true;
    std::optional<std::string> pending_invalid_dat_sig;
    std::optional<std::string> pending_invalid_spr_sig;

    AssetSourceOrigin metadata_origin = AssetSourceOrigin::None;
    AssetSourceOrigin sprites_origin = AssetSourceOrigin::None;
    AssetSourceOrigin items_db_origin = AssetSourceOrigin::None;
    AssetSourceOrigin items_xml_origin = AssetSourceOrigin::None;
    AssetSourceOrigin data_dir_origin = AssetSourceOrigin::None;

    std::unordered_map<std::string, Domain::PropertyVisualState> property_states;
    std::optional<DetailedAssetDetection> last_detection;
    ClientReadinessInfo readiness;
};

enum class ClientConfigTextField : uint8_t {
    Name,
    Description,
    ClientPath,
    DataDirectory,
    MetadataFile,
    SpritesFile,
    ItemsDbPath,
    ItemsXmlPath,
    DatSignature,
    SprSignature,
};

enum class ClientConfigIntField : uint8_t {
    CustomVersion,
    OtbVersion,
    OtbMajor,
};

enum class ClientConfigBoolField : uint8_t {
    Transparent,
    Extended,
    FrameDurations,
    FrameGroups,
    IsDefault,
};

struct ClientConfigFormState {
    std::string name;
    std::string description;
    uint32_t version = 0;
    Domain::ItemDataSource data_source = Domain::ItemDataSource::OTB;
    Domain::DatFormat dat_format = Domain::DatFormat::Unknown;
    std::string data_dir;
    std::string client_path;
    std::string metadata_file;
    std::string sprites_file;
    std::string items_db;
    std::string items_xml;
    std::string dat_signature;
    std::string spr_signature;
    int otb_id = 0;
    int otb_major = 0;
    std::array<bool, 5> otbm_flags{};
    bool transparent = false;
    bool extended = false;
    bool frame_durations = false;
    bool frame_groups = false;
    bool is_default = false;

    bool operator==(const ClientConfigFormState&) const noexcept = default;
};

struct ClientConfigEditorStatus {
    bool is_open = false;
    bool reload_required = false;
    bool has_dirty = false;
    bool dat_sig_valid = true;
    bool spr_sig_valid = true;
    size_t total_draft_count = 0;
    size_t dirty_draft_count = 0;
    uint32_t selected_index = 0;
    uint32_t default_index = 0;
    uint32_t active_loaded_index = 0;
    uint32_t detecting_index = 0;

    [[nodiscard]] constexpr bool isClientLockedActive(uint32_t index) const noexcept {
        return index != 0u && index == active_loaded_index;
    }
    [[nodiscard]] constexpr bool isDetectingClient(uint32_t index) const noexcept {
        return index != 0u && index == detecting_index;
    }
};

[[nodiscard]] inline const Domain::ClientTemplate* findMatchingClientTemplate(
    const Domain::ClientVersion& cv,
    std::span<const Domain::ClientTemplate> templates) {
    if (cv.getVersion() == 0u || templates.empty()) return nullptr;

    const Domain::ClientTemplate* best = nullptr;
    int best_score = -1;
    for (const auto& tpl : templates) {
        if (tpl.version != cv.getVersion()) continue;
        int score = 1;
        if (tpl.data_source == cv.getDataSource()) score += 4;
        if (cv.getDatSignature() != 0u && tpl.dat_signature == cv.getDatSignature()) score += 8;
        if (cv.getSprSignature() != 0u && tpl.spr_signature == cv.getSprSignature()) score += 8;
        if (tpl.otb_id == cv.getOtbVersion() && tpl.otb_major == cv.getOtbMajor()) score += 2;
        if (score > best_score) {
            best_score = score;
            best = &tpl;
        }
    }
    return best;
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
