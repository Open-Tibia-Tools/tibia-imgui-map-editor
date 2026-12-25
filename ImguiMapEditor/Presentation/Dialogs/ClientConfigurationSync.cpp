#include "Presentation/Dialogs/ClientConfigurationController.h"
#include "Services/StoragePaths.h"
#include <algorithm>
#include <cstring>
#include <format>

namespace MapEditor {
namespace Presentation {

using Services::ClientConfig::ClientConfigDraft;
using Services::ClientConfig::ClientConfigFormField;
using Services::ClientConfig::ClientConfigFormState;
using Services::ClientConfig::ClientSortColumn;
using Services::ClientConfig::formatNativePath;
using Services::ClientConfig::normalizeNativePath;

namespace {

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

// === Form State Sync & Field Commit ===

void ClientConfigurationController::copyResolvedPathsToForm(
    const ClientConfigDraft& draft, const char* skip_field) {
    const auto& cv = draft.client;
    const auto& r = draft.readiness;
    auto sync = [&](const char* key) { return skip_field == nullptr || std::strcmp(skip_field, key) != 0; };

    if (sync("clientPath")) form_state_.client_path = formatNativePath(cv.getClientPath());
    if (sync("dataDir")) {
        form_state_.data_dir = !r.resolved_data_dir_path.empty() ? r.resolved_data_dir_path : cv.getDataDirectory();
    }
    if (sync("metadataFile")) {
        form_state_.metadata_file = !r.resolved_metadata_path.empty() ? r.resolved_metadata_path : cv.getMetadataFile();
    }
    if (sync("spritesFile")) {
        form_state_.sprites_file = !r.resolved_sprites_path.empty() ? r.resolved_sprites_path : cv.getSpritesFile();
    }
    if (sync("itemsDb")) {
        const bool no_db = (cv.getDataSource() == Domain::ItemDataSource::DAT ||
                            cv.getDataSource() == Domain::ItemDataSource::Protobuf);
        form_state_.items_db = no_db
            ? std::string{}
            : (!r.resolved_items_db_path.empty() ? r.resolved_items_db_path
                                                 : formatNativePath(cv.getCustomItemsDbPath()));
    }
    if (sync("itemsXml")) {
        form_state_.items_xml = !r.resolved_items_xml_path.empty()
            ? r.resolved_items_xml_path
            : formatNativePath(cv.getCustomItemsXmlPath());
    }
}

void ClientConfigurationController::syncFormFromSelected() {
    form_state_ = ClientConfigFormState{};

    const auto* draft = getSelectedDraft();
    if (!draft) return;

    const auto& cv = draft->client;
    form_state_.name = cv.getName();
    form_state_.description = cv.getDescription();
    form_state_.version = cv.getVersion();
    form_state_.data_source = cv.getDataSource();
    form_state_.dat_format = cv.getDatFormat();
    copyResolvedPathsToForm(*draft, nullptr);
    form_state_.dat_signature = std::format("{:08X}", cv.getDatSignature());
    form_state_.spr_signature = std::format("{:08X}", cv.getSprSignature());

    form_state_.otb_id = static_cast<int>(cv.getOtbVersion());
    form_state_.otb_major = static_cast<int>(cv.getOtbMajor());
    for (uint32_t raw : cv.getMapVersionsSupported()) {
        if (raw <= Domain::kOtbmVersionMax && raw < form_state_.otbm_flags.size()) {
            form_state_.otbm_flags[raw] = true;
        }
    }

    form_state_.transparent = cv.isTransparent();
    form_state_.extended = cv.supportsExtendedSprites();
    form_state_.frame_durations = cv.supportsFrameDurations();
    form_state_.frame_groups = cv.supportsFrameGroups();
    form_state_.is_default = (draft_default_index_ != 0u &&
                              draft_default_index_ == selected_client_index_);
}

void ClientConfigurationController::commitFormField(ClientConfigFormField field, bool finalize) {
    switch (field) {
    case ClientConfigFormField::Name:
        setSelectedName(form_state_.name);
        break;
    case ClientConfigFormField::Description:
        setSelectedDescription(form_state_.description);
        break;
    case ClientConfigFormField::CustomVersion:
        setSelectedCustomVersion(form_state_.version);
        break;
    case ClientConfigFormField::DataSource:
        setSelectedDataSource(form_state_.data_source);
        break;
    case ClientConfigFormField::DatFormat:
        setSelectedDatFormat(form_state_.dat_format);
        break;
    case ClientConfigFormField::ClientPath: {
        const auto raw_path = Utils::toUtf8Path(form_state_.client_path);
        setSelectedClientPath(finalize ? normalizeNativePath(raw_path) : raw_path, false, finalize);
        break;
    }
    case ClientConfigFormField::DataDirectory:
        setSelectedDataDirectory(form_state_.data_dir, finalize);
        break;
    case ClientConfigFormField::MetadataFile:
        setSelectedMetadataFile(form_state_.metadata_file, Services::AssetSourceOrigin::UserOverride, finalize);
        break;
    case ClientConfigFormField::SpritesFile:
        setSelectedSpritesFile(form_state_.sprites_file, Services::AssetSourceOrigin::UserOverride, finalize);
        break;
    case ClientConfigFormField::ItemsDbPath:
        if (finalize && form_state_.items_db.empty()) {
            resetSelectedItemsDbOverride();
        } else {
            setSelectedItemsDbPath(Utils::toUtf8Path(form_state_.items_db),
                                   Services::AssetSourceOrigin::UserOverride, finalize);
        }
        break;
    case ClientConfigFormField::ItemsXmlPath:
        if (finalize && form_state_.items_xml.empty()) {
            resetSelectedItemsXmlOverride();
        } else {
            setSelectedItemsXmlPath(Utils::toUtf8Path(form_state_.items_xml),
                                    Services::AssetSourceOrigin::UserOverride, finalize);
        }
        break;
    case ClientConfigFormField::OtbVersion:
        form_state_.otb_id = std::max(0, form_state_.otb_id);
        setSelectedOtbVersion(static_cast<uint32_t>(form_state_.otb_id));
        break;
    case ClientConfigFormField::OtbMajor:
        form_state_.otb_major = std::max(0, form_state_.otb_major);
        setSelectedOtbMajor(static_cast<uint32_t>(form_state_.otb_major));
        break;
    case ClientConfigFormField::OtbmFlags:
        applyOtbmFlagsFromForm();
        break;
    case ClientConfigFormField::DatSignature:
        setSelectedDatSignatureHex(form_state_.dat_signature);
        break;
    case ClientConfigFormField::SprSignature:
        setSelectedSprSignatureHex(form_state_.spr_signature);
        break;
    case ClientConfigFormField::Transparent:
        setSelectedTransparent(form_state_.transparent);
        break;
    case ClientConfigFormField::Extended:
        setSelectedExtended(form_state_.extended);
        break;
    case ClientConfigFormField::FrameDurations:
        setSelectedFrameDurations(form_state_.frame_durations);
        break;
    case ClientConfigFormField::FrameGroups:
        setSelectedFrameGroups(form_state_.frame_groups);
        break;
    case ClientConfigFormField::IsDefault:
        setDefaultClient(form_state_.is_default ? selected_client_index_ : 0u);
        break;
    }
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

void ClientConfigurationController::applyTemplate(const Domain::ClientTemplate& tpl,
                                                  bool autofill_identity) {
    auto* draft = getSelectedDraft();
    if (!draft) return;
    applyTemplateFieldsToDraft(*draft, tpl, autofill_identity, true);
    refreshDraftReadiness(*draft);
    syncFormFromSelected();
    populateVersionData();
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
    syncFormFromSelected();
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
    syncFormFromSelected();
    populateVersionData();
}

void ClientConfigurationController::setSelectedDatFormat(Domain::DatFormat fmt) {
    if (auto* d = getSelectedDraft()) { d->client.setDatFormat(fmt); markDirty(*d, "datFormat"); }
}

void ClientConfigurationController::setSelectedName(const std::string& name) {
    auto* d = getSelectedDraft();
    if (!d || isClientLockedActive(selected_client_index_)) return;
    d->client.setName(name);
    if (&form_state_.name != &name) form_state_.name = name;
    d->user_edited_name = !isPlaceholderClientName(name);
    markDirty(*d, "name");
    populateVersionData();
}

void ClientConfigurationController::setSelectedDescription(const std::string& desc) {
    if (auto* d = getSelectedDraft()) {
        d->client.setDescription(desc);
        if (&form_state_.description != &desc) form_state_.description = desc;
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
        form_state_.items_db.clear();
    }
    setSelectedClientPath(normalizeNativePath(folder), true);
}

void ClientConfigurationController::setSelectedClientPath(const std::filesystem::path& path,
                                                          bool trigger_detect,
                                                          bool sync_form) {
    auto* d = getSelectedDraft();
    if (!d) return;
    d->client.setClientPath(path);
    markDirty(*d, "clientPath");
    refreshDraftReadiness(*d);
    copyResolvedPathsToForm(*d, sync_form ? nullptr : "clientPath");
    populateVersionData();
    if (trigger_detect && !path.empty()) triggerAsyncDetection(selected_client_index_);
}

void ClientConfigurationController::setSelectedDataDirectory(const std::string& dir, bool sync_form) {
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
    copyResolvedPathsToForm(*d, sync_form ? nullptr : "dataDir");
    populateVersionData();
}

void ClientConfigurationController::setSelectedMetadataFile(
    const std::string& file, Services::AssetSourceOrigin origin, bool sync_form) {
    auto* d = getSelectedDraft();
    if (!d) return;
    auto [stored, resolved_origin] = resolveAssetFileStorage(file, d->client.getClientPath(), origin);
    d->client.setMetadataFile(stored);
    d->metadata_origin = resolved_origin;
    markDirty(*d, "metadataFile");
    refreshDraftReadiness(*d);
    if (sync_form) copyResolvedPathsToForm(*d, nullptr);
    populateVersionData();
}

void ClientConfigurationController::setSelectedSpritesFile(
    const std::string& file, Services::AssetSourceOrigin origin, bool sync_form) {
    auto* d = getSelectedDraft();
    if (!d) return;
    auto [stored, resolved_origin] = resolveAssetFileStorage(file, d->client.getClientPath(), origin);
    d->client.setSpritesFile(stored);
    d->sprites_origin = resolved_origin;
    markDirty(*d, "spritesFile");
    refreshDraftReadiness(*d);
    if (sync_form) copyResolvedPathsToForm(*d, nullptr);
    populateVersionData();
}

void ClientConfigurationController::setSelectedItemsDbPath(
    const std::filesystem::path& path, Services::AssetSourceOrigin origin, bool sync_form) {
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
    if (sync_form) copyResolvedPathsToForm(*d, nullptr);
    populateVersionData();
}

void ClientConfigurationController::setSelectedItemsXmlPath(
    const std::filesystem::path& path, Services::AssetSourceOrigin origin, bool sync_form) {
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
    if (sync_form) copyResolvedPathsToForm(*d, nullptr);
}

void ClientConfigurationController::resetSelectedItemsDbOverride() {
    auto* d = getSelectedDraft();
    if (!d) return;
    const auto local_db = findClientFolderItemsDb(d->client.getClientPath(), d->client.getDataSource());
    d->client.setCustomItemsDbPath(local_db);
    d->items_db_origin = local_db.empty() ? Services::AssetSourceOrigin::None : Services::AssetSourceOrigin::ClientFolder;
    markDirty(*d, "itemsDb");
    refreshDraftReadiness(*d);
    syncFormFromSelected();
    populateVersionData();
}

void ClientConfigurationController::resetSelectedItemsXmlOverride() {
    auto* d = getSelectedDraft();
    if (!d) return;
    d->client.setCustomItemsXmlPath({});
    d->items_xml_origin = Services::AssetSourceOrigin::None;
    markDirty(*d, "itemsXml");
    refreshDraftReadiness(*d);
    syncFormFromSelected();
}

void ClientConfigurationController::setSelectedOtbVersion(uint32_t otb_id) {
    if (auto* d = getSelectedDraft()) {
        form_state_.otb_id = static_cast<int>(otb_id);
        d->client.setOtbVersion(otb_id);
        markDirty(*d, "otbId");
    }
}

void ClientConfigurationController::setSelectedOtbMajor(uint32_t otb_major) {
    if (auto* d = getSelectedDraft()) {
        form_state_.otb_major = static_cast<int>(otb_major);
        d->client.setOtbMajor(otb_major);
        markDirty(*d, "otbMajor");
    }
}

void ClientConfigurationController::applyOtbmFlagsFromForm() {
    auto* d = getSelectedDraft();
    if (!d) return;
    std::vector<uint32_t> supported;
    for (size_t i = 0; i < form_state_.otbm_flags.size(); ++i) {
        if (form_state_.otbm_flags[i]) supported.push_back(static_cast<uint32_t>(i));
    }
    d->client.setMapVersionsSupported(supported);
    markDirty(*d, "otbmVersions");
}

void ClientConfigurationController::setSelectedOtbmFlag(size_t otbm_raw_index, bool enabled) {
    if (otbm_raw_index >= form_state_.otbm_flags.size()) return;
    form_state_.otbm_flags[otbm_raw_index] = enabled;
    applyOtbmFlagsFromForm();
}

void ClientConfigurationController::setSelectedDatSignatureHex(const std::string& hex) {
    auto* d = getSelectedDraft();
    if (!d) return;
    uint32_t val = 0;
    form_state_.dat_sig_valid = parseHexSignature(hex, val);
    if (form_state_.dat_sig_valid) { d->client.setDatSignature(val); markDirty(*d, "datSignature"); }
    else d->property_states["datSignature"] = Domain::PropertyVisualState::Undetected;
}

void ClientConfigurationController::setSelectedSprSignatureHex(const std::string& hex) {
    auto* d = getSelectedDraft();
    if (!d) return;
    uint32_t val = 0;
    form_state_.spr_sig_valid = parseHexSignature(hex, val);
    if (form_state_.spr_sig_valid) { d->client.setSprSignature(val); markDirty(*d, "sprSignature"); }
    else d->property_states["sprSignature"] = Domain::PropertyVisualState::Undetected;
}

void ClientConfigurationController::setSelectedTransparent(bool enabled) {
    if (auto* d = getSelectedDraft()) { form_state_.transparent = enabled; d->client.setTransparent(enabled); markDirty(*d, "transparency"); }
}
void ClientConfigurationController::setSelectedExtended(bool enabled) {
    if (auto* d = getSelectedDraft()) { form_state_.extended = enabled; d->client.setExtended(enabled); markDirty(*d, "extended"); }
}
void ClientConfigurationController::setSelectedFrameDurations(bool enabled) {
    if (auto* d = getSelectedDraft()) { form_state_.frame_durations = enabled; d->client.setFrameDurations(enabled); markDirty(*d, "frameDurations"); }
}
void ClientConfigurationController::setSelectedFrameGroups(bool enabled) {
    if (auto* d = getSelectedDraft()) { form_state_.frame_groups = enabled; d->client.setFrameGroups(enabled); markDirty(*d, "frameGroups"); }
}

} // namespace Presentation
} // namespace MapEditor
