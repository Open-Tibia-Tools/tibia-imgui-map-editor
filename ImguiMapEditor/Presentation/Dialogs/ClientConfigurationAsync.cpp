#include "Presentation/Dialogs/ClientConfigurationController.h"
#include "Services/StoragePaths.h"
#include <algorithm>
#include <cctype>
#include <system_error>

namespace MapEditor {
namespace Presentation {

using Services::ClientConfig::ClientConfigDraft;
using Services::ClientConfig::ClientReadinessInfo;
using Services::ClientConfig::ClientReadinessStatus;
using Services::ClientConfig::formatClientVersionNumber;
using Services::ClientConfig::formatNativePath;
using Services::ClientConfig::normalizeNativePath;

namespace {

bool isRegularFile(const std::filesystem::path& p) {
    std::error_code ec;
    return !p.empty() && std::filesystem::is_regular_file(p, ec);
}

bool isDirectory(const std::filesystem::path& p) {
    std::error_code ec;
    return !p.empty() && std::filesystem::is_directory(p, ec);
}

std::string joinStrings(const std::vector<std::string>& items, std::string_view sep) {
    std::string out;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) out += sep;
        out += items[i];
    }
    return out;
}

Services::AssetSourceOrigin resolveOrigin(Services::AssetSourceOrigin draft_origin, bool found) {
    if (draft_origin != Services::AssetSourceOrigin::None) return draft_origin;
    return found ? Services::AssetSourceOrigin::ClientFolder : Services::AssetSourceOrigin::None;
}

} // namespace

void ClientConfigurationController::cancelAllAsyncJobs() {
    detector_.cancel();
    active_detection_request_id_ = 0;
    detecting_client_index_ = 0;
}

void ClientConfigurationController::initDraftOrigins(ClientConfigDraft& draft) const {
    const auto& cv = draft.client;
    draft.metadata_origin = Services::AssetSourceOrigin::None;
    draft.sprites_origin = Services::AssetSourceOrigin::None;
    draft.items_db_origin = Services::AssetSourceOrigin::None;
    draft.items_xml_origin = Services::AssetSourceOrigin::None;
    draft.data_dir_origin = Services::AssetSourceOrigin::None;

    if (!cv.getMetadataFile().empty()) {
        const std::filesystem::path p = Utils::toUtf8Path(cv.getMetadataFile());
        draft.metadata_origin = (p.is_absolute() && !tryRelativeToClientDir(p, cv.getClientPath()).has_value())
            ? Services::AssetSourceOrigin::UserOverride
            : Services::AssetSourceOrigin::ClientFolder;
    }
    if (!cv.getSpritesFile().empty()) {
        const std::filesystem::path p = Utils::toUtf8Path(cv.getSpritesFile());
        draft.sprites_origin = (p.is_absolute() && !tryRelativeToClientDir(p, cv.getClientPath()).has_value())
            ? Services::AssetSourceOrigin::UserOverride
            : Services::AssetSourceOrigin::ClientFolder;
    }
    if (!cv.getCustomItemsDbPath().empty()) {
        draft.items_db_origin = isAutoClientItemsDb(cv.getCustomItemsDbPath(), cv.getClientPath())
            ? Services::AssetSourceOrigin::ClientFolder
            : Services::AssetSourceOrigin::UserOverride;
    }
    if (!cv.getCustomItemsXmlPath().empty()) {
        draft.items_xml_origin = Services::AssetSourceOrigin::UserOverride;
    }
    if (!cv.getDataDirectory().empty()) {
        const std::filesystem::path p = Utils::toUtf8Path(cv.getDataDirectory());
        const bool is_bundled = p.is_relative() ||
            tryRelativeToBaseDir(p, Services::StoragePaths::getBundledDataDir()).has_value();
        draft.data_dir_origin = is_bundled
            ? Services::AssetSourceOrigin::BundledData
            : Services::AssetSourceOrigin::UserOverride;
    }
}

void ClientConfigurationController::refreshDraftReadiness(ClientConfigDraft& draft) const {
    ClientReadinessInfo info;
    const auto& cv = draft.client;
    const auto data_root = Services::StoragePaths::getBundledDataDir();
    const bool is_proto = (cv.getDataSource() == Domain::ItemDataSource::Protobuf);

    info.has_client_folder = !cv.getClientPath().empty() && isDirectory(cv.getClientPath());

    const auto resolved_data_dir = cv.resolveDataPath(data_root);
    info.has_data_dir = !resolved_data_dir.empty() && isDirectory(resolved_data_dir);
    if (info.has_data_dir) {
        info.resolved_data_dir_path = formatNativePath(resolved_data_dir);
    } else if (!cv.getDataDirectory().empty()) {
        const std::filesystem::path raw = Utils::toUtf8Path(cv.getDataDirectory());
        info.resolved_data_dir_path = raw.is_absolute()
            ? formatNativePath(raw)
            : (!data_root.empty() ? formatNativePath(data_root / raw) : cv.getDataDirectory());
    }
    if (!cv.getDataDirectory().empty()) {
        const std::filesystem::path raw = Utils::toUtf8Path(cv.getDataDirectory());
        const bool is_bundled = raw.is_relative() || tryRelativeToBaseDir(raw, data_root).has_value();
        info.data_dir_origin = is_bundled
            ? Services::AssetSourceOrigin::BundledData
            : Services::AssetSourceOrigin::UserOverride;
    } else {
        info.data_dir_origin = draft.data_dir_origin;
    }

    if (is_proto) {
        const auto catalog = cv.getCatalogPath();
        const auto appearances = cv.getAppearancesPath();
        info.has_sprites = isRegularFile(catalog);
        info.resolved_sprites_path = info.has_sprites
            ? formatNativePath(catalog)
            : (!cv.getSpritesFile().empty() ? formatNativePath(cv.getSprPath()) : std::string{});
        info.sprites_origin = resolveOrigin(draft.sprites_origin, info.has_sprites);

        info.has_metadata = isRegularFile(appearances);
        info.resolved_metadata_path = info.has_metadata
            ? formatNativePath(appearances)
            : (!cv.getMetadataFile().empty() ? formatNativePath(cv.getDatPath()) : std::string{});
        info.metadata_origin = resolveOrigin(draft.metadata_origin, info.has_metadata);

        info.has_items_db = true;
        info.items_db_hint = "Not used for DAT / Protobuf";
        if (!info.has_sprites) info.missing_files.push_back("catalog-content.json");
        if (!info.has_metadata) info.missing_files.push_back("appearances-*.dat");
    } else {
        const auto dat = cv.getResolvedDatPath();
        const auto spr = cv.getResolvedSprPath();
        info.has_metadata = isRegularFile(dat);
        info.resolved_metadata_path = info.has_metadata
            ? formatNativePath(dat)
            : (!cv.getMetadataFile().empty() ? formatNativePath(cv.getDatPath()) : std::string{});
        info.metadata_origin = resolveOrigin(draft.metadata_origin, info.has_metadata);

        info.has_sprites = isRegularFile(spr);
        info.resolved_sprites_path = info.has_sprites
            ? formatNativePath(spr)
            : (!cv.getSpritesFile().empty() ? formatNativePath(cv.getSprPath()) : std::string{});
        info.sprites_origin = resolveOrigin(draft.sprites_origin, info.has_sprites);

        if (!info.has_metadata) info.missing_files.push_back("Metadata (.dat)");
        if (!info.has_sprites) info.missing_files.push_back("Sprites (.spr)");

        if (cv.getDataSource() == Domain::ItemDataSource::OTB ||
            cv.getDataSource() == Domain::ItemDataSource::SRV) {
            const char* expected =
                (cv.getDataSource() == Domain::ItemDataSource::SRV) ? "items.srv" : "items.otb";
            if (!cv.getCustomItemsDbPath().empty()) {
                auto db_path = cv.getCustomItemsDbPath();
                if (db_path.is_relative() && !cv.getClientPath().empty()) db_path = cv.getClientPath() / db_path;
                info.has_items_db = isRegularFile(db_path);
                info.resolved_items_db_path = formatNativePath(db_path);
                const bool is_client_auto =
                    draft.items_db_origin == Services::AssetSourceOrigin::ClientFolder ||
                    isAutoClientItemsDb(db_path, cv.getClientPath());
                info.items_db_origin = is_client_auto
                    ? Services::AssetSourceOrigin::ClientFolder : Services::AssetSourceOrigin::UserOverride;
                if (!info.has_items_db) info.missing_files.push_back(expected);
            } else {
                auto db_path = cv.getItemMetadataPath(std::nullopt, data_root);
                if (!isRegularFile(db_path) && !data_root.empty() && isRegularFile(data_root / expected)) {
                    db_path = data_root / expected;
                }
                info.has_items_db = isRegularFile(db_path);
                if (info.has_items_db) {
                    info.resolved_items_db_path = formatNativePath(db_path);
                    info.items_db_origin = isAutoClientItemsDb(db_path, cv.getClientPath())
                        ? Services::AssetSourceOrigin::ClientFolder : Services::AssetSourceOrigin::BundledData;
                } else {
                    info.missing_files.push_back(expected);
                }
            }
            info.items_db_hint = "Bundled (from Data Directory)";
        } else {
            info.has_items_db = true;
            info.items_db_hint = "Not used for DAT / Protobuf";
        }
    }

    // items.xml is always Bundled from Data Directory unless explicitly overridden by user
    info.items_xml_hint = "Bundled (from Data Directory)";
    if (!cv.getCustomItemsXmlPath().empty()) {
        const auto xml_path = normalizeNativePath(cv.getCustomItemsXmlPath());
        info.has_items_xml = isRegularFile(xml_path);
        info.resolved_items_xml_path = Utils::fromUtf8Path(xml_path);
        info.items_xml_origin = Services::AssetSourceOrigin::UserOverride;
    } else if (const auto bundled_xml = resolveBundledItemsXmlPath(cv, data_root); !bundled_xml.empty()) {
        info.has_items_xml = true;
        info.resolved_items_xml_path = Utils::fromUtf8Path(bundled_xml);
        info.items_xml_origin = Services::AssetSourceOrigin::BundledData;
    }

    if (cv.getVersion() == 0u || (!cv.isConfigured() && cv.getClientPath().empty())) {
        info.status = ClientReadinessStatus::NeedsSetup;
        info.summary = "Select a Client Folder to auto-detect files, or pick a Client Version template below.";
    } else if (cv.validateFiles(data_root)) {
        info.status = ClientReadinessStatus::Ready;
        info.summary = "Ready - all required client files verified.";
    } else {
        info.status = ClientReadinessStatus::MissingFiles;
        if (!cv.getClientPath().empty() && !info.has_client_folder && info.missing_files.empty()) {
            info.missing_files.push_back("Client folder");
        }
        info.summary = info.missing_files.empty()
            ? "Required client files are missing."
            : "Missing: " + joinStrings(info.missing_files, ", ");
    }

    draft.readiness = std::move(info);
}

// === Async Detection & Dry-Run Coordination ===

std::vector<Services::ClientVersionHint> ClientConfigurationController::buildHintSnapshot() const {
    std::map<uint32_t, Domain::ClientVersion> draft_versions;
    for (const auto& [idx, draft] : drafts_) {
        draft_versions.emplace(idx, draft.client);
    }
    return Services::ClientAssetDetector::buildHintSnapshot(draft_versions, templates());
}

void ClientConfigurationController::triggerAsyncDetection(uint32_t client_index) {
    const auto* draft = getDraft(client_index);
    if (!draft) return;

    Services::AsyncDetectionRequest req{
        draft->client.getClientPath(), draft->client.getMetadataFile(), draft->client.getSpritesFile(),
        buildHintSnapshot(), Services::StoragePaths::getBundledDataDir(), client_index};
    detecting_client_index_ = client_index;
    active_detection_request_id_ = detector_.submit(std::move(req));
}

bool ClientConfigurationController::isDetectingClient(uint32_t index) const {
    return detector_.isBusy() && detecting_client_index_ == index;
}

void ClientConfigurationController::processAsync() {
    if (auto completed = detector_.process()) {
        if (completed->request_id == active_detection_request_id_) {
            if (auto* draft = getDraft(completed->target_client_index)) {
                applyDetailedDetectionToDraft(
                    *draft, completed->result, draft->client.getVersion() == 0u);
                if (completed->target_client_index == selected_client_index_) {
                    syncFormFromSelected();
                }
                detecting_client_index_ = 0;
                active_detection_request_id_ = 0;
                populateVersionData();
            }
        }
    }
}

const Domain::ClientTemplate* ClientConfigurationController::findBestTemplateForDetection(
    const Services::DetailedAssetDetection& detailed,
    const std::filesystem::path& client_path) const {
    const auto& tpls = templates();
    if (tpls.empty()) return nullptr;

    if (detailed.detected_source == Domain::ItemDataSource::Protobuf) {
        const std::string lower_leaf = Utils::toLowerAscii(folderLeafName(client_path));
        const Domain::ClientTemplate* latest_proto = nullptr;
        for (const auto& tpl : tpls) {
            if (tpl.data_source != Domain::ItemDataSource::Protobuf || tpl.otbm_versions.empty()) continue;
            if (!lower_leaf.empty()) {
                const std::string ver_dot = formatClientVersionNumber(tpl.version);
                const std::string ver_num = std::to_string(tpl.version);
                if (lower_leaf.find(ver_dot) != std::string::npos ||
                    lower_leaf.find(ver_num) != std::string::npos) {
                    return &tpl;
                }
            }
            if (!latest_proto || tpl.version >= latest_proto->version) latest_proto = &tpl;
        }
        return latest_proto;
    }

    if (detailed.matched_template_name.has_value()) {
        for (const auto& tpl : tpls) {
            if (tpl.name == *detailed.matched_template_name &&
                (!detailed.matched_version || tpl.version == *detailed.matched_version)) {
                return &tpl;
            }
        }
    }
    if (detailed.matched_version.has_value()) {
        const Domain::ClientTemplate* fallback = nullptr;
        for (const auto& tpl : tpls) {
            if (tpl.version != *detailed.matched_version) continue;
            if (detailed.matched_source && tpl.data_source == *detailed.matched_source) return &tpl;
            if (!fallback) fallback = &tpl;
        }
        return fallback;
    }
    return nullptr;
}

void ClientConfigurationController::applyDetailedDetectionToDraft(
    ClientConfigDraft& draft,
    const Services::DetailedAssetDetection& detailed,
    bool fill_empty_template_fields) {
    draft.last_detection = detailed;
    if (!detailed.fatal_error.empty()) {
        refreshDraftReadiness(draft);
        return;
    }

    auto& cv = draft.client;
    auto& st = draft.property_states;
    auto mark = [&](const char* key, bool detected) {
        st[key] = detected ? Domain::PropertyVisualState::Pending
                           : Domain::PropertyVisualState::Undetected;
    };

    const Domain::ClientTemplate* matched_tpl = fill_empty_template_fields
        ? findBestTemplateForDetection(detailed, cv.getClientPath()) : nullptr;
    if (matched_tpl != nullptr) {
        applyTemplateFieldsToDraft(draft, *matched_tpl, true, false);
        st["dataSource"] = Domain::PropertyVisualState::Pending;
    } else if (fill_empty_template_fields &&
               (isPlaceholderClientName(cv.getName()) || (draft.is_new && !draft.user_edited_name)) &&
               !isClientLockedActive(cv.getIndex())) {
        if (const std::string leaf = folderLeafName(cv.getClientPath()); !leaf.empty()) {
            cv.setName(makeUniqueName(leaf, cv.getIndex()));
            st["name"] = Domain::PropertyVisualState::Pending;
        }
    }

    if (detailed.base.metadata_file_name) {
        cv.setMetadataFile(*detailed.base.metadata_file_name);
        draft.metadata_origin = Services::AssetSourceOrigin::ClientFolder;
    }
    mark("metadataFile", detailed.base.metadata_file_name.has_value());

    if (detailed.base.sprites_file_name) {
        cv.setSpritesFile(*detailed.base.sprites_file_name);
        draft.sprites_origin = Services::AssetSourceOrigin::ClientFolder;
    }
    mark("spritesFile", detailed.base.sprites_file_name.has_value());

    if (detailed.base.dat_signature) cv.setDatSignature(*detailed.base.dat_signature);
    mark("datSignature", detailed.base.dat_signature.has_value());

    if (detailed.base.spr_signature) cv.setSprSignature(*detailed.base.spr_signature);
    mark("sprSignature", detailed.base.spr_signature.has_value());

    if (detailed.base.dat_format) {
        cv.setDatFormat(*detailed.base.dat_format);
        st["datFormat"] = Domain::PropertyVisualState::Pending;
    }
    if (detailed.base.transparency) cv.setTransparent(*detailed.base.transparency);
    mark("transparency", detailed.base.transparency.has_value());
    if (detailed.base.extended) cv.setExtended(*detailed.base.extended);
    mark("extended", detailed.base.extended.has_value());
    if (detailed.base.frame_durations) cv.setFrameDurations(*detailed.base.frame_durations);
    mark("frameDurations", detailed.base.frame_durations.has_value());
    if (detailed.base.frame_groups) cv.setFrameGroups(*detailed.base.frame_groups);
    mark("frameGroups", detailed.base.frame_groups.has_value());

    if (detailed.detected_source == Domain::ItemDataSource::Protobuf) {
        cv.setDataSource(Domain::ItemDataSource::Protobuf);
        if (cv.getDatFormat() == Domain::DatFormat::Unknown) {
            cv.setDatFormat(Domain::DatFormat::Format1057);
        }
        cv.setCustomItemsDbPath({});
        draft.items_db_origin = Services::AssetSourceOrigin::None;
        st["dataSource"] = Domain::PropertyVisualState::Pending;
    } else if (detailed.matched_source &&
               (fill_empty_template_fields || cv.getDataSource() == Domain::ItemDataSource::Protobuf)) {
        cv.setDataSource(*detailed.matched_source);
        st["dataSource"] = Domain::PropertyVisualState::Pending;
    } else if (detailed.detected_source == Domain::ItemDataSource::DAT &&
               cv.getDataSource() == Domain::ItemDataSource::Protobuf) {
        cv.setDataSource(Domain::ItemDataSource::OTB);
        st["dataSource"] = Domain::PropertyVisualState::Pending;
    }

    if (detailed.matched_version && (cv.getVersion() == 0u || fill_empty_template_fields)) cv.setVersion(*detailed.matched_version);
    if (detailed.matched_otb_id && (cv.getOtbVersion() == 0u || fill_empty_template_fields)) cv.setOtbVersion(*detailed.matched_otb_id);
    if (detailed.matched_otb_major && (cv.getOtbMajor() == 0u || fill_empty_template_fields)) cv.setOtbMajor(*detailed.matched_otb_major);
    if (detailed.matched_data_directory && (cv.getDataDirectory().empty() || fill_empty_template_fields)) {
        cv.setDataDirectory(*detailed.matched_data_directory);
        draft.data_dir_origin = Services::AssetSourceOrigin::BundledData;
    }
    if (cv.getMapVersionsSupported().empty()) {
        if (const auto* tpl = findMatchingTemplate(cv)) cv.setMapVersionsSupported(tpl->otbm_versions);
    }

    if (cv.getDataSource() != Domain::ItemDataSource::Protobuf &&
        cv.getDataSource() != Domain::ItemDataSource::DAT &&
        draft.items_db_origin != Services::AssetSourceOrigin::UserOverride) {
        if (detailed.items_db_origin == Services::AssetSourceOrigin::ClientFolder &&
            detailed.items_db_path) {
            cv.setCustomItemsDbPath(normalizeNativePath(Utils::toUtf8Path(*detailed.items_db_path)));
            draft.items_db_origin = Services::AssetSourceOrigin::ClientFolder;
            st["itemsDb"] = Domain::PropertyVisualState::Pending;
        } else {
            cv.setCustomItemsDbPath({});
            draft.items_db_origin = (detailed.items_db_origin == Services::AssetSourceOrigin::BundledData)
                ? Services::AssetSourceOrigin::BundledData
                : Services::AssetSourceOrigin::None;
        }
    }

    // Never auto-override items.xml; refreshDraftReadiness resolves Bundled from Data Directory.
    if (draft.items_xml_origin != Services::AssetSourceOrigin::UserOverride) {
        draft.items_xml_origin = Services::AssetSourceOrigin::None;
    }

    draft.is_dirty = true;
    refreshDraftReadiness(draft);
}

} // namespace Presentation
} // namespace MapEditor
