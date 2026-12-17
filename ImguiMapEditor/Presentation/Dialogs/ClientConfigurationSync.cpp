#include "ClientConfigurationController.h"
#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "Services/ClientAssetDetector.h"
#include "Services/ClientVersionPersistence.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/ConfigService.h"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <cwctype>
#include <format>
#include <sstream>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace Presentation {

namespace {

std::filesystem::path normalizeWithoutTrailingSep(std::filesystem::path p) {
    p = p.lexically_normal();
    while (p.has_parent_path() && (p.filename().empty() || p.filename() == ".")) {
        p = p.parent_path();
    }
    return p;
}

bool pathComponentEqual(const std::filesystem::path& a, const std::filesystem::path& b) {
#ifdef _WIN32
    auto sa = a.native();
    auto sb = b.native();
    if (sa.size() != sb.size()) return false;
    for (size_t i = 0; i < sa.size(); ++i) {
        if (std::towlower(sa[i]) != std::towlower(sb[i])) return false;
    }
    return true;
#else
    return a.native() == b.native();
#endif
}

} // namespace

void ClientConfigurationController::syncFromClient(const Domain::ClientVersion& cv) {
    version_int_ = static_cast<int>(cv.getVersion());
    auto cpy = [](char* dst, size_t sz, const std::string& src) {
        std::strncpy(dst, src.c_str(), sz - 1); dst[sz - 1] = '\0';
    };
    cpy(name_buf_, sizeof(name_buf_), cv.getName());
    cpy(desc_buf_, sizeof(desc_buf_), cv.getDescription());
    cpy(data_dir_buf_, sizeof(data_dir_buf_), cv.getDataDirectory());
    cpy(client_path_buf_, sizeof(client_path_buf_), cv.getClientPath().string());
    cpy(metadata_buf_, sizeof(metadata_buf_), cv.getMetadataFile());
    cpy(sprites_buf_, sizeof(sprites_buf_), cv.getSpritesFile());
    cpy(items_db_buf_, sizeof(items_db_buf_), cv.getCustomItemsDbPath().string());

    std::snprintf(dat_sig_buf_, sizeof(dat_sig_buf_), "%08X", cv.getDatSignature());
    std::snprintf(spr_sig_buf_, sizeof(spr_sig_buf_), "%08X", cv.getSprSignature());

    data_source_idx_ = static_cast<int>(cv.getDataSource());
    otb_id_int_ = static_cast<int>(cv.getOtbVersion());
    otb_major_int_ = static_cast<int>(cv.getOtbMajor());

    std::string otbm;
    for (size_t i = 0; i < cv.getMapVersionsSupported().size(); ++i) {
        if (i > 0) otbm += ", ";
        otbm += std::to_string(cv.getMapVersionsSupported()[i]);
    }
    cpy(otbm_versions_buf_, sizeof(otbm_versions_buf_), otbm);

    transparent_bool_ = cv.isTransparent();
    extended_bool_ = cv.isExtended();
    frame_durations_bool_ = cv.hasFrameDurations();
    frame_groups_bool_ = cv.hasFrameGroups();
    is_default_bool_ = cv.isDefault();
}

void ClientConfigurationController::syncToClient(Domain::ClientVersion& cv) {
    uint32_t new_version = static_cast<uint32_t>(std::max(0, version_int_));
    cv.setName(name_buf_);
    cv.setDescription(desc_buf_);
    cv.setDataDirectory(data_dir_buf_);
    cv.setClientPath(client_path_buf_);
    cv.setMetadataFile(metadata_buf_);
    cv.setSpritesFile(sprites_buf_);
    cv.setOtbMajor(static_cast<uint32_t>(std::max(0, otb_major_int_)));
    cv.setOtbVersion(static_cast<uint32_t>(std::max(0, otb_id_int_)));

    std::vector<uint32_t> otbm;
    std::istringstream iss(otbm_versions_buf_);
    std::string tok;
    while (std::getline(iss, tok, ',')) {
        try {
            uint32_t v = static_cast<uint32_t>(std::stoul(tok));
            if (v >= Domain::kOtbmVersionMin && v <= Domain::kOtbmVersionMax) otbm.push_back(v);
        } catch (...) {}
    }
    cv.setMapVersionsSupported(otbm);
    cv.setTransparent(transparent_bool_);
    cv.setExtended(extended_bool_);
    cv.setFrameDurations(frame_durations_bool_);
    cv.setFrameGroups(frame_groups_bool_);
    if (registry_) {
        if (is_default_bool_) {
            if (registry_->getDefaultVersion() != cv.getIndex()) {
                if (auto* prev = registry_->getVersion(registry_->getDefaultVersion())) {
                    prev->markDirty();
                }
                registry_->setDefaultVersion(cv.getIndex());
            }
        } else if (registry_->getDefaultVersion() == cv.getIndex()) {
            registry_->setDefaultVersion(0);
        }
    }

    uint32_t ds = 0, ss = 0;
    std::istringstream(dat_sig_buf_) >> std::hex >> ds;
    std::istringstream(spr_sig_buf_) >> std::hex >> ss;
    cv.setDatSignature(ds);
    cv.setSprSignature(ss);
    if (cv.getVersion() != new_version) cv.setVersion(new_version);
    cv.setDataSource(static_cast<Domain::ItemDataSource>(
        std::clamp(data_source_idx_, 0, static_cast<int>(Domain::ItemDataSource::Protobuf))));
    cv.setCustomItemsDbPath(items_db_buf_[0] != '\0' ? std::filesystem::path(items_db_buf_)
                                                      : std::filesystem::path());
    cv.markDirty();
}

void ClientConfigurationController::applyDetectionResult(
    const Domain::ClientAssetDetectionResult& result) {
    auto& states = property_states_[active_client_index_];
    auto apply = [&](const char* name, bool detected) {
        states[name] = detected ? Domain::PropertyVisualState::Pending
                                : Domain::PropertyVisualState::Undetected;
    };

    auto cpy = [](char* dst, size_t sz, const std::string& src) {
        std::strncpy(dst, src.c_str(), sz - 1); dst[sz - 1] = '\0';
    };

    if (result.metadata_file_name)
        cpy(metadata_buf_, sizeof(metadata_buf_), *result.metadata_file_name);
    apply("metadataFile", result.metadata_file_name.has_value());

    if (result.sprites_file_name)
        cpy(sprites_buf_, sizeof(sprites_buf_), *result.sprites_file_name);
    apply("spritesFile", result.sprites_file_name.has_value());

    if (result.dat_signature)
        std::snprintf(dat_sig_buf_, sizeof(dat_sig_buf_), "%08X", *result.dat_signature);
    apply("datSignature", result.dat_signature.has_value());

    if (result.spr_signature)
        std::snprintf(spr_sig_buf_, sizeof(spr_sig_buf_), "%08X", *result.spr_signature);
    apply("sprSignature", result.spr_signature.has_value());

    if (result.transparency) transparent_bool_ = *result.transparency;
    apply("transparency", result.transparency.has_value());
    if (result.extended) extended_bool_ = *result.extended;
    apply("extended", result.extended.has_value());
    if (result.frame_durations) frame_durations_bool_ = *result.frame_durations;
    apply("frameDurations", result.frame_durations.has_value());
    if (result.frame_groups) frame_groups_bool_ = *result.frame_groups;
    apply("frameGroups", result.frame_groups.has_value());
}

void ClientConfigurationController::applyDetailedDetectionResult(
    const Services::DetailedAssetDetection& detailed) {
    applyDetectionResult(detailed.base);

    if (detailed.detected_source) {
        if (*detailed.detected_source == Domain::ItemDataSource::Protobuf) {
            data_source_idx_ = static_cast<int>(Domain::ItemDataSource::Protobuf);
            items_db_buf_[0] = '\0';
            property_states_[active_client_index_]["dataSource"] =
                Domain::PropertyVisualState::Pending;
        } else if (*detailed.detected_source == Domain::ItemDataSource::DAT &&
                   data_source_idx_ == static_cast<int>(Domain::ItemDataSource::Protobuf)) {
            data_source_idx_ = static_cast<int>(Domain::ItemDataSource::DAT);
            property_states_[active_client_index_]["dataSource"] =
                Domain::PropertyVisualState::Pending;
        }
    }

    if (auto* cv = registry_ ? registry_->getVersion(active_client_index_) : nullptr) {
        if (detailed.base.dat_format) {
            cv->setDatFormat(*detailed.base.dat_format);
        } else if (detailed.detected_source == Domain::ItemDataSource::Protobuf &&
                   cv->getDatFormat() == Domain::DatFormat::Unknown) {
            cv->setDatFormat(Domain::DatFormat::Format1057);
        }
    }
}

// === Path dependency ===

void ClientConfigurationController::autoDetectFromClientPath(
    const std::filesystem::path& clientPath) {
    auto_filling_ = true;
    auto cpy = [](char* dst, size_t sz, const std::string& src) {
        std::strncpy(dst, src.c_str(), sz - 1); dst[sz - 1] = '\0';
    };

    if (auto* cv = registry_ ? registry_->getVersion(active_client_index_) : nullptr) {
        cpy(client_path_buf_, sizeof(client_path_buf_), clientPath.string());
        cv->setClientPath(clientPath);

        const auto detailed = Services::ClientAssetDetector::detectDetailed(
            clientPath, {}, {}, &registry_->getVersionsMap());
        applyDetailedDetectionResult(detailed);

        if (data_source_idx_ != static_cast<int>(Domain::ItemDataSource::Protobuf)) {
            items_db_buf_[0] = '\0';
            cv->setCustomItemsDbPath("");
            for (const auto& name : {"items.otb", "items.srv"}) {
                std::error_code ec;
                auto test_path = clientPath / name;
                if (std::filesystem::exists(test_path, ec)) {
                    cpy(items_db_buf_, sizeof(items_db_buf_), test_path.string());
                    cv->setCustomItemsDbPath(test_path);
                    property_states_[active_client_index_]["itemsDb"] =
                        Domain::PropertyVisualState::Pending;
                    break;
                }
            }
        }

        syncToClient(*cv);
        for (const auto& w : detailed.base.warnings) {
            spdlog::warn("Asset detection: {}", w);
        }
    }
    auto_filling_ = false;
}

bool ClientConfigurationController::isMetadataPathStale(
    const std::filesystem::path& clientPath, const std::string& metadata) {
    if (clientPath.empty() || metadata.empty()) {
        return false;
    }

    const std::filesystem::path metaPath(metadata);
    if (metaPath.is_relative()) {
        const auto normRel = metaPath.lexically_normal();
        return !normRel.empty() && *normRel.begin() == "..";
    }

    const auto normClient = normalizeWithoutTrailingSep(clientPath);
    const auto normMeta = normalizeWithoutTrailingSep(metaPath);
    if (normClient.empty() || normMeta.empty()) {
        return false;
    }

    auto itClient = normClient.begin();
    auto itMeta = normMeta.begin();
    while (itClient != normClient.end() && itMeta != normMeta.end()) {
        if (!pathComponentEqual(*itClient, *itMeta)) {
            return true;
        }
        ++itClient;
        ++itMeta;
    }
    return itClient != normClient.end() || itMeta == normMeta.end();
}

void ClientConfigurationController::invalidateClientPath() {
    client_path_buf_[0] = '\0';
    if (auto* cv = registry_->getVersion(active_client_index_)) {
        cv->setClientPath("");
        cv->markDirty();
    }
    property_states_[active_client_index_]["clientPath"] = Domain::PropertyVisualState::Pending;
}

// === Render context ===

ClientConfigurationController::Buffers ClientConfigurationController::getBuffers() const {
    return {name_buf_, desc_buf_, data_dir_buf_, client_path_buf_, metadata_buf_,
            sprites_buf_, items_db_buf_, dat_sig_buf_, spr_sig_buf_, otbm_versions_buf_,
            data_source_idx_, otb_id_int_, otb_major_int_,
            transparent_bool_, extended_bool_, frame_durations_bool_,
            frame_groups_bool_, is_default_bool_, version_int_};
}

ClientConfigurationController::EditableBuffers ClientConfigurationController::getEditableBuffers() {
    return {name_buf_, sizeof(name_buf_), desc_buf_, sizeof(desc_buf_),
            data_dir_buf_, sizeof(data_dir_buf_), client_path_buf_, sizeof(client_path_buf_),
            metadata_buf_, sizeof(metadata_buf_), sprites_buf_, sizeof(sprites_buf_),
            items_db_buf_, sizeof(items_db_buf_), dat_sig_buf_, sizeof(dat_sig_buf_),
            spr_sig_buf_, sizeof(spr_sig_buf_), otbm_versions_buf_, sizeof(otbm_versions_buf_),
            &data_source_idx_, &otb_id_int_, &otb_major_int_,
            &transparent_bool_, &extended_bool_, &frame_durations_bool_,
            &frame_groups_bool_, &is_default_bool_, &version_int_};
}

} // namespace Presentation
} // namespace MapEditor
