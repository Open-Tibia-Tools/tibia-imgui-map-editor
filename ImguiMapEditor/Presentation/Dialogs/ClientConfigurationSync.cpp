#include "Presentation/Dialogs/ClientConfigurationController.h"
#include "Services/StoragePaths.h"
#include <algorithm>
#include <cstring>
#include <format>
#include <string_view>
#include <system_error>

namespace MapEditor {
namespace Presentation {

using Services::ClientConfig::ClientConfigDraft;
using Services::ClientConfig::ClientSortColumn;
using Services::ClientConfig::formatNativePath;
using Services::ClientConfig::normalizeNativePath;

namespace {

void copyStr(char* dst, size_t sz, const std::string& src) {
    if (sz == 0) return;
    const size_t n = std::min(sz - 1, src.size());
    if (n > 0) std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

void markDirty(ClientConfigDraft& draft, const char* prop) {
    draft.is_dirty = true;
    draft.property_states[prop] = Domain::PropertyVisualState::Pending;
}

} // namespace

// === Sorting & Property Visual States ===

void ClientConfigurationController::setSortSpec(ClientSortColumn column, bool ascending) {
    sort_column_ = column;
    sort_ascending_ = ascending;
    populateVersionData();
}

void ClientConfigurationController::populateVersionData() {
    filtered_versions_.clear();
    filtered_versions_.reserve(drafts_.size());
    for (const auto& [idx, draft] : drafts_) {
        (void)draft;
        filtered_versions_.push_back(idx);
    }

    auto cmp = [this](uint32_t a_idx, uint32_t b_idx) {
        const auto& a = drafts_.at(a_idx);
        const auto& b = drafts_.at(b_idx);
        int res = 0;
        switch (sort_column_) {
        case ClientSortColumn::Name: res = Utils::compareIgnoreCaseAscii(a.client.getName(), b.client.getName()); break;
        case ClientSortColumn::Version: res = (a.client.getVersion() < b.client.getVersion()) ? -1 : (a.client.getVersion() > b.client.getVersion() ? 1 : 0); break;
        case ClientSortColumn::Type: res = static_cast<int>(a.client.getDataSource()) - static_cast<int>(b.client.getDataSource()); break;
        case ClientSortColumn::Default: res = (draft_default_index_ == b_idx ? 1 : 0) - (draft_default_index_ == a_idx ? 1 : 0); break;
        }
        if (res == 0) return a_idx < b_idx;
        return sort_ascending_ ? (res < 0) : (res > 0);
    };
    std::sort(filtered_versions_.begin(), filtered_versions_.end(), cmp);
}

void ClientConfigurationController::setPropertyState(uint32_t index, const char* name,
                                                     Domain::PropertyVisualState state) {
    if (auto* draft = getDraft(index)) draft->property_states[name] = state;
}

const std::unordered_map<std::string, Domain::PropertyVisualState>&
ClientConfigurationController::getStates(uint32_t index) const {
    static const std::unordered_map<std::string, Domain::PropertyVisualState> kEmpty;
    const auto* draft = getDraft(index);
    return draft ? draft->property_states : kEmpty;
}

// === Buffer Sync & Selected Draft Mutators ===

void ClientConfigurationController::copyResolvedPathsToBuffers(
    const ClientConfigDraft& draft, const char* skip_field) {
    const auto& cv = draft.client;
    const auto& r = draft.readiness;
    auto sync = [&](const char* key) { return skip_field == nullptr || std::strcmp(skip_field, key) != 0; };

    if (sync("clientPath")) copyStr(client_path_buf_, sizeof(client_path_buf_), formatNativePath(cv.getClientPath()));
    if (sync("dataDir")) copyStr(data_dir_buf_, sizeof(data_dir_buf_), !r.resolved_data_dir_path.empty() ? r.resolved_data_dir_path : cv.getDataDirectory());
    if (sync("metadataFile")) copyStr(metadata_buf_, sizeof(metadata_buf_), !r.resolved_metadata_path.empty() ? r.resolved_metadata_path : cv.getMetadataFile());
    if (sync("spritesFile")) copyStr(sprites_buf_, sizeof(sprites_buf_), !r.resolved_sprites_path.empty() ? r.resolved_sprites_path : cv.getSpritesFile());
    if (sync("itemsDb")) {
        const bool no_db = (cv.getDataSource() == Domain::ItemDataSource::DAT || cv.getDataSource() == Domain::ItemDataSource::Protobuf);
        copyStr(items_db_buf_, sizeof(items_db_buf_), no_db ? std::string{} : (!r.resolved_items_db_path.empty() ? r.resolved_items_db_path : formatNativePath(cv.getCustomItemsDbPath())));
    }
    if (sync("itemsXml")) copyStr(items_xml_buf_, sizeof(items_xml_buf_), !r.resolved_items_xml_path.empty() ? r.resolved_items_xml_path : formatNativePath(cv.getCustomItemsXmlPath()));
}

void ClientConfigurationController::syncBuffersFromSelected() {
    name_buf_[0] = desc_buf_[0] = data_dir_buf_[0] = client_path_buf_[0] = '\0';
    metadata_buf_[0] = sprites_buf_[0] = items_db_buf_[0] = items_xml_buf_[0] = '\0';
    dat_sig_buf_[0] = spr_sig_buf_[0] = '\0';
    otb_id_int_ = otb_major_int_ = 0;
    otbm_flags_.fill(false);
    transparent_bool_ = extended_bool_ = frame_durations_bool_ = frame_groups_bool_ = false;
    is_default_bool_ = false;
    dat_sig_valid_ = spr_sig_valid_ = true;

    const auto* draft = getSelectedDraft();
    if (!draft) return;

    const auto& cv = draft->client;
    copyStr(name_buf_, sizeof(name_buf_), cv.getName());
    copyStr(desc_buf_, sizeof(desc_buf_), cv.getDescription());
    copyResolvedPathsToBuffers(*draft, nullptr);
    const auto dat_res = std::format_to_n(
        dat_sig_buf_, sizeof(dat_sig_buf_) - 1, "{:08X}", cv.getDatSignature());
    *dat_res.out = '\0';
    const auto spr_res = std::format_to_n(
        spr_sig_buf_, sizeof(spr_sig_buf_) - 1, "{:08X}", cv.getSprSignature());
    *spr_res.out = '\0';

    otb_id_int_ = static_cast<int>(cv.getOtbVersion());
    otb_major_int_ = static_cast<int>(cv.getOtbMajor());
    for (uint32_t raw : cv.getMapVersionsSupported()) {
        if (raw <= Domain::kOtbmVersionMax && raw < otbm_flags_.size()) otbm_flags_[raw] = true;
    }

    transparent_bool_ = cv.isTransparent();
    extended_bool_ = cv.supportsExtendedSprites();
    frame_durations_bool_ = cv.supportsFrameDurations();
    frame_groups_bool_ = cv.supportsFrameGroups();
    is_default_bool_ = (draft_default_index_ != 0u &&
                        draft_default_index_ == selected_client_index_);
}

void ClientConfigurationController::applyTemplateFieldsToDraft(
    ClientConfigDraft& draft, const Domain::ClientTemplate& tpl,
    bool allow_autofill_identity, bool apply_default_files) {
    auto& cv = draft.client;
    const bool was_proto = (cv.getDataSource() == Domain::ItemDataSource::Protobuf);
    const bool now_proto = (tpl.data_source == Domain::ItemDataSource::Protobuf);
    const bool source_family_changed = (was_proto != now_proto);

    if (allow_autofill_identity) {
        if ((isPlaceholderClientName(cv.getName()) || (draft.is_new && !draft.user_edited_name)) &&
            !isClientLockedActive(cv.getIndex())) {
            cv.setName(makeUniqueName(formatDefaultNameFromTemplate(tpl), cv.getIndex()));
            draft.property_states["name"] = Domain::PropertyVisualState::Pending;
        }
        if ((cv.getDescription().empty() || (draft.is_new && !draft.user_edited_desc)) &&
            !tpl.description.empty()) {
            cv.setDescription(tpl.description);
            draft.property_states["desc"] = Domain::PropertyVisualState::Pending;
        }
    }

    cv.setVersion(tpl.version);
    cv.setDataSource(tpl.data_source);
    cv.setDatFormat(tpl.dat_format != Domain::DatFormat::Unknown
                        ? tpl.dat_format : Domain::datFormatForVersion(tpl.version));
    cv.setOtbVersion(tpl.otb_id);
    cv.setOtbMajor(tpl.otb_major);
    cv.setMapVersionsSupported(tpl.otbm_versions);
    cv.setDatSignature(tpl.dat_signature);
    cv.setSprSignature(tpl.spr_signature);
    cv.setTransparent(tpl.transparency);
    cv.setExtended(tpl.extended);
    cv.setFrameDurations(tpl.frame_durations);
    cv.setFrameGroups(tpl.frame_groups);
    cv.setDataDirectory(tpl.data_directory.empty() ? std::to_string(tpl.version) : tpl.data_directory);
    draft.data_dir_origin = Services::AssetSourceOrigin::BundledData;

    if (apply_default_files) {
        if (now_proto) {
            if (cv.getMetadataFile().empty() || source_family_changed) {
                cv.setMetadataFile(tpl.metadata_file.empty() ? "assets/catalog-content.json" : tpl.metadata_file);
                draft.metadata_origin = Services::AssetSourceOrigin::ClientFolder;
            }
            if (cv.getSpritesFile().empty() || source_family_changed) {
                cv.setSpritesFile(tpl.sprites_file.empty() ? "assets/catalog-content.json" : tpl.sprites_file);
                draft.sprites_origin = Services::AssetSourceOrigin::ClientFolder;
            }
            cv.setCustomItemsDbPath({});
            draft.items_db_origin = Services::AssetSourceOrigin::None;
        } else {
            if ((cv.getMetadataFile().empty() || source_family_changed) && !tpl.metadata_file.empty()) {
                cv.setMetadataFile(tpl.metadata_file);
                draft.metadata_origin = Services::AssetSourceOrigin::ClientFolder;
            }
            if ((cv.getSpritesFile().empty() || source_family_changed) && !tpl.sprites_file.empty()) {
                cv.setSpritesFile(tpl.sprites_file);
                draft.sprites_origin = Services::AssetSourceOrigin::ClientFolder;
            }
        }
    }
    draft.is_dirty = true;
    draft.property_states["version"] = Domain::PropertyVisualState::Pending;
}

void ClientConfigurationController::applyTemplateToSelected(const Domain::ClientTemplate& tpl) {
    auto* draft = getSelectedDraft();
    if (!draft) return;
    applyTemplateFieldsToDraft(*draft, tpl, true, true);
    refreshDraftReadiness(*draft);
    syncBuffersFromSelected();
    populateVersionData();
}

bool ClientConfigurationController::applyMatchedTemplateDefaults() {
    auto* draft = getSelectedDraft();
    if (!draft) return false;
    const auto* tpl = findMatchingTemplate(draft->client);
    if (!tpl) return false;
    applyTemplateFieldsToDraft(*draft, *tpl, false, true);
    refreshDraftReadiness(*draft);
    syncBuffersFromSelected();
    populateVersionData();
    return true;
}

void ClientConfigurationController::setSelectedCustomVersion(uint32_t version) {
    auto* draft = getSelectedDraft();
    if (!draft || version == 0u) return;
    draft->client.setVersion(version);
    if (draft->client.getDataSource() != Domain::ItemDataSource::Protobuf) {
        draft->client.setDatFormat(Domain::datFormatForVersion(version));
    }
    markDirty(*draft, "version");
    refreshDraftReadiness(*draft);
    syncBuffersFromSelected();
    populateVersionData();
}

void ClientConfigurationController::setSelectedDataSource(Domain::ItemDataSource ds) {
    auto* draft = getSelectedDraft();
    if (!draft) return;
    draft->client.setDataSource(ds);
    if (ds == Domain::ItemDataSource::Protobuf && draft->client.getDatFormat() == Domain::DatFormat::Unknown) {
        draft->client.setDatFormat(Domain::DatFormat::Format1057);
    }
    markDirty(*draft, "dataSource");
    refreshDraftReadiness(*draft);
    syncBuffersFromSelected();
    populateVersionData();
}

void ClientConfigurationController::setSelectedDatFormat(Domain::DatFormat fmt) {
    if (auto* d = getSelectedDraft()) { d->client.setDatFormat(fmt); markDirty(*d, "datFormat"); }
}

void ClientConfigurationController::setSelectedName(const std::string& name) {
    auto* d = getSelectedDraft();
    if (!d || isClientLockedActive(selected_client_index_)) return;
    d->client.setName(name);
    d->user_edited_name = !isPlaceholderClientName(name);
    markDirty(*d, "name");
    populateVersionData();
}

void ClientConfigurationController::setSelectedDescription(const std::string& desc) {
    if (auto* d = getSelectedDraft()) {
        d->client.setDescription(desc);
        d->user_edited_desc = !desc.empty();
        markDirty(*d, "desc");
    }
}

void ClientConfigurationController::applyClientFolderAndDetect(const std::filesystem::path& folder) {
    auto* d = getSelectedDraft();
    if (!d) return;
    if (d->items_db_origin == Services::AssetSourceOrigin::ClientFolder) {
        d->client.setCustomItemsDbPath({});
        d->items_db_origin = Services::AssetSourceOrigin::None;
        items_db_buf_[0] = '\0';
    }
    setSelectedClientPath(normalizeNativePath(folder), true);
}

void ClientConfigurationController::setSelectedClientPath(const std::filesystem::path& path,
                                                          bool trigger_detect,
                                                          bool sync_buffer) {
    auto* d = getSelectedDraft();
    if (!d) return;
    d->client.setClientPath(path);
    markDirty(*d, "clientPath");
    refreshDraftReadiness(*d);
    copyResolvedPathsToBuffers(*d, sync_buffer ? nullptr : "clientPath");
    populateVersionData();
    if (trigger_detect && !path.empty()) triggerAsyncDetection(selected_client_index_);
}
void ClientConfigurationController::setSelectedDataDirectory(const std::string& dir, bool sync_buffer) {
    auto* d = getSelectedDraft();
    if (!d) return;
    if (dir.empty()) {
        d->client.setDataDirectory({});
        d->data_dir_origin = Services::AssetSourceOrigin::None;
    } else {
        const auto p = normalizeNativePath(Utils::toUtf8Path(dir));
        if (auto rel = tryRelativeToBaseDir(p, Services::StoragePaths::getBundledDataDir()); rel.has_value()) {
            d->client.setDataDirectory(*rel);
            d->data_dir_origin = Services::AssetSourceOrigin::BundledData;
        } else if (!p.is_absolute()) {
            d->client.setDataDirectory(Utils::toGenericUtf8Path(p));
            d->data_dir_origin = Services::AssetSourceOrigin::BundledData;
        } else {
            d->client.setDataDirectory(Utils::fromUtf8Path(p));
            d->data_dir_origin = Utils::toUtf8Path(d->client.getDataDirectory()).is_absolute()
                ? Services::AssetSourceOrigin::UserOverride : Services::AssetSourceOrigin::BundledData;
        }
    }
    markDirty(*d, "dataDir");
    refreshDraftReadiness(*d);
    copyResolvedPathsToBuffers(*d, sync_buffer ? nullptr : "dataDir");
    populateVersionData();
}
void ClientConfigurationController::setSelectedMetadataFile(
    const std::string& file, Services::AssetSourceOrigin origin, bool sync_buffer) {
    auto* d = getSelectedDraft();
    if (!d) return;
    auto [stored, resolved_origin] = resolveAssetFileStorage(file, d->client.getClientPath(), origin);
    d->client.setMetadataFile(stored);
    d->metadata_origin = resolved_origin;
    markDirty(*d, "metadataFile");
    refreshDraftReadiness(*d);
    if (sync_buffer) copyResolvedPathsToBuffers(*d, nullptr);
    populateVersionData();
}
void ClientConfigurationController::setSelectedSpritesFile(
    const std::string& file, Services::AssetSourceOrigin origin, bool sync_buffer) {
    auto* d = getSelectedDraft();
    if (!d) return;
    auto [stored, resolved_origin] = resolveAssetFileStorage(file, d->client.getClientPath(), origin);
    d->client.setSpritesFile(stored);
    d->sprites_origin = resolved_origin;
    markDirty(*d, "spritesFile");
    refreshDraftReadiness(*d);
    if (sync_buffer) copyResolvedPathsToBuffers(*d, nullptr);
    populateVersionData();
}
void ClientConfigurationController::setSelectedItemsDbPath(
    const std::filesystem::path& path, Services::AssetSourceOrigin origin, bool sync_buffer) {
    auto* d = getSelectedDraft();
    if (!d) return;
    if (path.empty()) {
        d->client.setCustomItemsDbPath({});
        d->items_db_origin = Services::AssetSourceOrigin::None;
    } else {
        const auto norm = normalizeNativePath(path);
        const auto bundled = resolveBundledItemsDbPath(d->client, Services::StoragePaths::getBundledDataDir());
        if (!bundled.empty() && pathsEquivalent(norm, bundled)) {
            d->client.setCustomItemsDbPath({});
            d->items_db_origin = Services::AssetSourceOrigin::None;
        } else if (isAutoClientItemsDb(norm, d->client.getClientPath())) {
            const auto full = (norm.is_relative() && !d->client.getClientPath().empty())
                ? normalizeNativePath(d->client.getClientPath() / norm) : norm;
            d->client.setCustomItemsDbPath(full);
            d->items_db_origin = Services::AssetSourceOrigin::ClientFolder;
        } else {
            d->client.setCustomItemsDbPath(norm);
            d->items_db_origin = origin;
        }
    }
    markDirty(*d, "itemsDb");
    refreshDraftReadiness(*d);
    if (sync_buffer) copyResolvedPathsToBuffers(*d, nullptr);
    populateVersionData();
}
void ClientConfigurationController::setSelectedItemsXmlPath(
    const std::filesystem::path& path, Services::AssetSourceOrigin origin, bool sync_buffer) {
    auto* d = getSelectedDraft();
    if (!d) return;
    if (path.empty()) {
        d->client.setCustomItemsXmlPath({});
        d->items_xml_origin = Services::AssetSourceOrigin::None;
    } else {
        const auto norm = normalizeNativePath(path);
        const auto bundled = resolveBundledItemsXmlPath(d->client, Services::StoragePaths::getBundledDataDir());
        if (!bundled.empty() && pathsEquivalent(norm, bundled)) {
            d->client.setCustomItemsXmlPath({});
            d->items_xml_origin = Services::AssetSourceOrigin::None;
        } else {
            d->client.setCustomItemsXmlPath(norm);
            d->items_xml_origin = origin;
        }
    }
    markDirty(*d, "itemsXml");
    refreshDraftReadiness(*d);
    if (sync_buffer) copyResolvedPathsToBuffers(*d, nullptr);
}
void ClientConfigurationController::resetSelectedItemsDbOverride() {
    auto* d = getSelectedDraft();
    if (!d) return;
    const auto local_db = findClientFolderItemsDb(d->client.getClientPath(), d->client.getDataSource());
    d->client.setCustomItemsDbPath(local_db);
    d->items_db_origin = local_db.empty() ? Services::AssetSourceOrigin::None : Services::AssetSourceOrigin::ClientFolder;
    markDirty(*d, "itemsDb");
    refreshDraftReadiness(*d);
    syncBuffersFromSelected();
    populateVersionData();
}
void ClientConfigurationController::resetSelectedItemsXmlOverride() {
    auto* d = getSelectedDraft();
    if (!d) return;
    d->client.setCustomItemsXmlPath({});
    d->items_xml_origin = Services::AssetSourceOrigin::None;
    markDirty(*d, "itemsXml");
    refreshDraftReadiness(*d);
    syncBuffersFromSelected();
}

void ClientConfigurationController::setSelectedOtbVersion(uint32_t otb_id) {
    if (auto* d = getSelectedDraft()) { otb_id_int_ = static_cast<int>(otb_id); d->client.setOtbVersion(otb_id); markDirty(*d, "otbId"); }
}
void ClientConfigurationController::setSelectedOtbMajor(uint32_t otb_major) {
    if (auto* d = getSelectedDraft()) { otb_major_int_ = static_cast<int>(otb_major); d->client.setOtbMajor(otb_major); markDirty(*d, "otbMajor"); }
}

void ClientConfigurationController::setSelectedOtbmFlag(size_t otbm_raw_index, bool enabled) {
    auto* d = getSelectedDraft();
    if (!d || otbm_raw_index >= otbm_flags_.size()) return;
    otbm_flags_[otbm_raw_index] = enabled;
    std::vector<uint32_t> supported;
    for (size_t i = 0; i < otbm_flags_.size(); ++i) if (otbm_flags_[i]) supported.push_back(static_cast<uint32_t>(i));
    d->client.setMapVersionsSupported(supported);
    markDirty(*d, "otbmVersions");
}

void ClientConfigurationController::setSelectedDatSignatureHex(const std::string& hex) {
    auto* d = getSelectedDraft();
    if (!d) return;
    uint32_t val = 0;
    dat_sig_valid_ = parseHexSignature(hex, val);
    if (dat_sig_valid_) { d->client.setDatSignature(val); markDirty(*d, "datSignature"); }
    else d->property_states["datSignature"] = Domain::PropertyVisualState::Undetected;
}
void ClientConfigurationController::setSelectedSprSignatureHex(const std::string& hex) {
    auto* d = getSelectedDraft();
    if (!d) return;
    uint32_t val = 0;
    spr_sig_valid_ = parseHexSignature(hex, val);
    if (spr_sig_valid_) { d->client.setSprSignature(val); markDirty(*d, "sprSignature"); }
    else d->property_states["sprSignature"] = Domain::PropertyVisualState::Undetected;
}
void ClientConfigurationController::setSelectedTransparent(bool enabled) {
    if (auto* d = getSelectedDraft()) { transparent_bool_ = enabled; d->client.setTransparent(enabled); markDirty(*d, "transparency"); }
}
void ClientConfigurationController::setSelectedExtended(bool enabled) {
    if (auto* d = getSelectedDraft()) { extended_bool_ = enabled; d->client.setExtended(enabled); markDirty(*d, "extended"); }
}
void ClientConfigurationController::setSelectedFrameDurations(bool enabled) {
    if (auto* d = getSelectedDraft()) { frame_durations_bool_ = enabled; d->client.setFrameDurations(enabled); markDirty(*d, "frameDurations"); }
}
void ClientConfigurationController::setSelectedFrameGroups(bool enabled) {
    if (auto* d = getSelectedDraft()) { frame_groups_bool_ = enabled; d->client.setFrameGroups(enabled); markDirty(*d, "frameGroups"); }
}

ClientConfigurationController::EditableBuffers ClientConfigurationController::getEditableBuffers() {
    return {
        name_buf_, sizeof(name_buf_), desc_buf_, sizeof(desc_buf_),
        data_dir_buf_, sizeof(data_dir_buf_), client_path_buf_, sizeof(client_path_buf_),
        metadata_buf_, sizeof(metadata_buf_), sprites_buf_, sizeof(sprites_buf_),
        items_db_buf_, sizeof(items_db_buf_), items_xml_buf_, sizeof(items_xml_buf_),
        dat_sig_buf_, sizeof(dat_sig_buf_), spr_sig_buf_, sizeof(spr_sig_buf_),
        &otb_id_int_, &otb_major_int_, otbm_flags_.data(),
        &transparent_bool_, &extended_bool_, &frame_durations_bool_, &frame_groups_bool_,
        &is_default_bool_, dat_sig_valid_, spr_sig_valid_,
    };
}

} // namespace Presentation
} // namespace MapEditor
