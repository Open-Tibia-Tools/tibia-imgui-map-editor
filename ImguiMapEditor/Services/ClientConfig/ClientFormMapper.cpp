#include "Services/ClientConfig/ClientFormMapper.h"

#include <algorithm>
#include <charconv>
#include <format>
#include <string>
#include <system_error>
#include <vector>

#include "Domain/ClientVersion.h"
#include "Services/ClientConfig/ClientDraftStore.h"
#include "Services/ClientConfig/ClientReadinessEvaluator.h"
#include "Services/StoragePaths.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"

namespace MapEditor::Services::ClientConfig {

namespace {

void markDirty(ClientConfigDraft& draft, const char* prop) {
    draft.is_dirty = true;
    draft.property_states[prop] = Domain::PropertyVisualState::Pending;
}

void clearInvalidSignatures(ClientConfigDraft& draft) {
    draft.dat_sig_valid = true;
    draft.spr_sig_valid = true;
    draft.pending_invalid_dat_sig.reset();
    draft.pending_invalid_spr_sig.reset();
}

} // namespace

bool ClientFormMapper::parseHexSignature(std::string_view raw, uint32_t& out_val) {
    raw = Utils::trimAsciiWhitespace(raw);
    if (raw.empty()) {
        out_val = 0u;
        return true;
    }
    if (raw.starts_with("0x") || raw.starts_with("0X")) {
        raw.remove_prefix(2u);
    }
    if (raw.empty() || raw.size() > 8u) {
        return false;
    }
    uint32_t parsed = 0u;
    const auto [ptr, ec] = std::from_chars(raw.data(), raw.data() + raw.size(), parsed, 16);
    if (ec != std::errc{} || ptr != raw.data() + raw.size()) {
        return false;
    }
    out_val = parsed;
    return true;
}

void ClientFormMapper::copyResolvedPathsToForm(const ClientConfigDraft& draft,
                                               std::string_view skip_field) {
    const auto& cv = draft.client;
    const auto& r = draft.readiness;
    auto should_sync = [&](std::string_view key) { return skip_field.empty() || skip_field != key; };

    if (should_sync("clientPath")) {
        form_state_.client_path = formatNativePath(cv.getClientPath());
    }
    if (should_sync("dataDir")) {
        form_state_.data_dir = !r.resolved_data_dir_path.empty()
            ? r.resolved_data_dir_path
            : cv.getDataDirectory();
    }
    if (should_sync("metadataFile")) {
        form_state_.metadata_file = !r.resolved_metadata_path.empty()
            ? r.resolved_metadata_path
            : cv.getMetadataFile();
    }
    if (should_sync("spritesFile")) {
        form_state_.sprites_file = !r.resolved_sprites_path.empty()
            ? r.resolved_sprites_path
            : cv.getSpritesFile();
    }
    if (should_sync("itemsDb")) {
        const bool no_db = (cv.getDataSource() == Domain::ItemDataSource::DAT ||
                            cv.getDataSource() == Domain::ItemDataSource::Protobuf);
        form_state_.items_db = no_db
            ? std::string{}
            : (!r.resolved_items_db_path.empty()
                   ? r.resolved_items_db_path
                   : formatNativePath(cv.getCustomItemsDbPath()));
    }
    if (should_sync("itemsXml")) {
        form_state_.items_xml = !r.resolved_items_xml_path.empty()
            ? r.resolved_items_xml_path
            : formatNativePath(cv.getCustomItemsXmlPath());
    }
}

void ClientFormMapper::syncFromDraft(const ClientConfigDraft* draft, uint32_t default_index) {
    form_state_ = ClientConfigFormState{};
    if (!draft) return;

    const auto& cv = draft->client;
    form_state_.name = cv.getName();
    form_state_.description = cv.getDescription();
    form_state_.version = cv.getVersion();
    form_state_.data_source = cv.getDataSource();
    form_state_.dat_format = cv.getDatFormat();
    copyResolvedPathsToForm(*draft, {});

    form_state_.dat_signature =
        (!draft->dat_sig_valid && draft->pending_invalid_dat_sig.has_value())
            ? *draft->pending_invalid_dat_sig
            : std::format("{:08X}", cv.getDatSignature());
    form_state_.spr_signature =
        (!draft->spr_sig_valid && draft->pending_invalid_spr_sig.has_value())
            ? *draft->pending_invalid_spr_sig
            : std::format("{:08X}", cv.getSprSignature());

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
    form_state_.is_default = (default_index != 0u && default_index == cv.getIndex());
}

ClientFormMapper::EditOutcome ClientFormMapper::applyTextField(ClientConfigDraft& draft,
                                                               ClientConfigTextField field,
                                                               std::string_view value,
                                                               bool finalize,
                                                               bool locked_active,
                                                               uint32_t default_index) {
    EditOutcome outcome;
    switch (field) {
    case ClientConfigTextField::Name:
        if (locked_active) return outcome;
        form_state_.name.assign(value);
        draft.client.setName(form_state_.name);
        draft.user_edited_name = !ClientReadinessEvaluator::isPlaceholderClientName(value);
        markDirty(draft, "name");
        outcome.needs_list_refresh = true;
        break;
    case ClientConfigTextField::Description:
        form_state_.description.assign(value);
        draft.client.setDescription(form_state_.description);
        draft.user_edited_desc = !value.empty();
        markDirty(draft, "desc");
        break;
    case ClientConfigTextField::ClientPath: {
        const std::string_view cleaned = Utils::stripSurroundingQuotes(value);
        form_state_.client_path.assign(cleaned);
        const auto raw_path = Utils::toUtf8Path(cleaned);
        setClientPath(draft, finalize ? normalizeNativePath(raw_path) : raw_path, finalize);
        outcome.needs_list_refresh = true;
        break;
    }
    case ClientConfigTextField::DataDirectory: {
        const std::string_view cleaned = Utils::stripSurroundingQuotes(value);
        form_state_.data_dir.assign(cleaned);
        setDataDirectory(draft, cleaned, finalize);
        outcome.needs_list_refresh = true;
        break;
    }
    case ClientConfigTextField::MetadataFile: {
        const std::string_view cleaned = Utils::stripSurroundingQuotes(value);
        form_state_.metadata_file.assign(cleaned);
        setMetadataFile(draft, cleaned, AssetSourceOrigin::UserOverride, finalize);
        outcome.needs_list_refresh = true;
        break;
    }
    case ClientConfigTextField::SpritesFile: {
        const std::string_view cleaned = Utils::stripSurroundingQuotes(value);
        form_state_.sprites_file.assign(cleaned);
        setSpritesFile(draft, cleaned, AssetSourceOrigin::UserOverride, finalize);
        outcome.needs_list_refresh = true;
        break;
    }
    case ClientConfigTextField::ItemsDbPath: {
        const std::string_view cleaned = Utils::stripSurroundingQuotes(value);
        form_state_.items_db.assign(cleaned);
        if (finalize && cleaned.empty()) {
            resetItemsDbOverride(draft, default_index);
        } else {
            setItemsDbPath(draft, Utils::toUtf8Path(cleaned),
                           AssetSourceOrigin::UserOverride, finalize);
        }
        outcome.needs_list_refresh = true;
        break;
    }
    case ClientConfigTextField::ItemsXmlPath: {
        const std::string_view cleaned = Utils::stripSurroundingQuotes(value);
        form_state_.items_xml.assign(cleaned);
        if (finalize && cleaned.empty()) {
            resetItemsXmlOverride(draft, default_index);
        } else {
            setItemsXmlPath(draft, Utils::toUtf8Path(cleaned),
                            AssetSourceOrigin::UserOverride, finalize);
        }
        break;
    }
    case ClientConfigTextField::DatSignature:
        form_state_.dat_signature.assign(value);
        setDatSignatureHex(draft, value);
        break;
    case ClientConfigTextField::SprSignature:
        form_state_.spr_signature.assign(value);
        setSprSignatureHex(draft, value);
        break;
    }
    return outcome;
}

ClientFormMapper::EditOutcome ClientFormMapper::applyIntField(ClientConfigDraft& draft,
                                                              ClientConfigIntField field,
                                                              int value,
                                                              uint32_t default_index) {
    EditOutcome outcome;
    const uint32_t clamped = static_cast<uint32_t>(std::max(0, value));
    switch (field) {
    case ClientConfigIntField::CustomVersion:
        if (clamped == 0u) return outcome;
        draft.client.setVersion(clamped);
        if (draft.client.getDataSource() != Domain::ItemDataSource::Protobuf) {
            draft.client.setDatFormat(Domain::datFormatForVersion(clamped));
        }
        markDirty(draft, "version");
        ClientReadinessEvaluator::refreshDraftReadiness(
            draft, storage_paths_.getBundledDataDir());
        syncFromDraft(&draft, default_index);
        outcome.needs_list_refresh = true;
        break;
    case ClientConfigIntField::OtbVersion:
        form_state_.otb_id = static_cast<int>(clamped);
        draft.client.setOtbVersion(clamped);
        markDirty(draft, "otbId");
        break;
    case ClientConfigIntField::OtbMajor:
        form_state_.otb_major = static_cast<int>(clamped);
        draft.client.setOtbMajor(clamped);
        markDirty(draft, "otbMajor");
        break;
    }
    return outcome;
}

void ClientFormMapper::applyBoolField(ClientConfigDraft& draft,
                                      ClientConfigBoolField field,
                                      bool value) {
    switch (field) {
    case ClientConfigBoolField::Transparent:
        form_state_.transparent = value;
        draft.client.setTransparent(value);
        markDirty(draft, "transparency");
        break;
    case ClientConfigBoolField::Extended:
        form_state_.extended = value;
        draft.client.setExtended(value);
        markDirty(draft, "extended");
        break;
    case ClientConfigBoolField::FrameDurations:
        form_state_.frame_durations = value;
        draft.client.setFrameDurations(value);
        markDirty(draft, "frameDurations");
        break;
    case ClientConfigBoolField::FrameGroups:
        form_state_.frame_groups = value;
        draft.client.setFrameGroups(value);
        markDirty(draft, "frameGroups");
        break;
    case ClientConfigBoolField::IsDefault:
        break;
    }
}

void ClientFormMapper::applyDataSource(ClientConfigDraft& draft,
                                       Domain::ItemDataSource data_source,
                                       uint32_t default_index) {
    draft.client.setDataSource(data_source);
    if (data_source == Domain::ItemDataSource::Protobuf &&
        draft.client.getDatFormat() == Domain::DatFormat::Unknown) {
        draft.client.setDatFormat(Domain::DatFormat::Format1057);
    }
    markDirty(draft, "dataSource");
    ClientReadinessEvaluator::refreshDraftReadiness(
        draft, storage_paths_.getBundledDataDir());
    syncFromDraft(&draft, default_index);
}

void ClientFormMapper::applyDatFormat(ClientConfigDraft& draft, Domain::DatFormat dat_format) {
    form_state_.dat_format = dat_format;
    draft.client.setDatFormat(dat_format);
    markDirty(draft, "datFormat");
}

void ClientFormMapper::applyOtbmFlag(ClientConfigDraft& draft,
                                     size_t otbm_raw_index,
                                     bool enabled) {
    if (otbm_raw_index >= form_state_.otbm_flags.size()) return;
    form_state_.otbm_flags[otbm_raw_index] = enabled;

    std::vector<uint32_t> supported;
    for (size_t i = 0; i < form_state_.otbm_flags.size(); ++i) {
        if (form_state_.otbm_flags[i]) {
            supported.push_back(static_cast<uint32_t>(i));
        }
    }
    draft.client.setMapVersionsSupported(supported);
    markDirty(draft, "otbmVersions");
}

void ClientFormMapper::applyClientFolder(ClientConfigDraft& draft,
                                         const std::filesystem::path& folder) {
    if (draft.items_db_origin == AssetSourceOrigin::ClientFolder) {
        draft.client.setCustomItemsDbPath({});
        draft.items_db_origin = AssetSourceOrigin::None;
        form_state_.items_db.clear();
    }
    setClientPath(draft, normalizeNativePath(folder), true);
}

void ClientFormMapper::applyTemplateToDraft(ClientConfigDraft& draft,
                                            const Domain::ClientTemplate& tpl,
                                            const ClientDraftStore& store,
                                            const TemplateApplyOptions& opts) {
    auto& cv = draft.client;
    const bool was_proto = (cv.getDataSource() == Domain::ItemDataSource::Protobuf);
    const bool now_proto = (tpl.data_source == Domain::ItemDataSource::Protobuf);
    const bool source_family_changed = (was_proto != now_proto);

    if (opts.allow_autofill_identity) {
        const bool can_fill_name =
            (ClientReadinessEvaluator::isPlaceholderClientName(cv.getName()) ||
             (draft.is_new && !draft.user_edited_name)) &&
            !opts.locked_active;
        if (can_fill_name) {
            cv.setName(store.makeUniqueName(
                ClientReadinessEvaluator::formatDefaultNameFromTemplate(tpl), cv.getIndex()));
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
                        ? tpl.dat_format
                        : Domain::datFormatForVersion(tpl.version));
    cv.setOtbVersion(tpl.otb_id);
    cv.setOtbMajor(tpl.otb_major);
    cv.setMapVersionsSupported(tpl.otbm_versions);
    cv.setDatSignature(tpl.dat_signature);
    cv.setSprSignature(tpl.spr_signature);
    clearInvalidSignatures(draft);
    cv.setTransparent(tpl.transparency);
    cv.setExtended(tpl.extended);
    cv.setFrameDurations(tpl.frame_durations);
    cv.setFrameGroups(tpl.frame_groups);
    std::string tpl_data_dir = tpl.data_directory;
    if (tpl_data_dir.empty()) {
        tpl_data_dir = (tpl.data_source == Domain::ItemDataSource::Protobuf)
            ? "1525-CrystalServer"
            : std::to_string(tpl.version);
    }
    cv.setDataDirectory(tpl_data_dir);
    draft.data_dir_origin = AssetSourceOrigin::BundledData;

    if (opts.apply_default_files) {
        if (now_proto) {
            if (cv.getMetadataFile().empty() || source_family_changed) {
                cv.setMetadataFile(tpl.metadata_file.empty()
                                       ? "assets/catalog-content.json"
                                       : tpl.metadata_file);
                draft.metadata_origin = AssetSourceOrigin::ClientFolder;
            }
            if (cv.getSpritesFile().empty() || source_family_changed) {
                cv.setSpritesFile(tpl.sprites_file.empty()
                                      ? "assets/catalog-content.json"
                                      : tpl.sprites_file);
                draft.sprites_origin = AssetSourceOrigin::ClientFolder;
            }
            cv.setCustomItemsDbPath({});
            draft.items_db_origin = AssetSourceOrigin::None;
        } else {
            if ((cv.getMetadataFile().empty() || source_family_changed) &&
                !tpl.metadata_file.empty()) {
                cv.setMetadataFile(tpl.metadata_file);
                draft.metadata_origin = AssetSourceOrigin::ClientFolder;
            }
            if ((cv.getSpritesFile().empty() || source_family_changed) &&
                !tpl.sprites_file.empty()) {
                cv.setSpritesFile(tpl.sprites_file);
                draft.sprites_origin = AssetSourceOrigin::ClientFolder;
            }
        }
    }
    markDirty(draft, "version");
}

void ClientFormMapper::applyDetailedDetectionToDraft(
    ClientConfigDraft& draft,
    const DetailedAssetDetection& detailed,
    const ClientDraftStore& store,
    std::span<const Domain::ClientTemplate> templates,
    bool fill_empty_template_fields,
    bool locked_active) {
    draft.last_detection = detailed;
    if (!detailed.fatal_error.empty()) {
        ClientReadinessEvaluator::refreshDraftReadiness(
            draft, storage_paths_.getBundledDataDir());
        return;
    }

    auto& cv = draft.client;
    auto& st = draft.property_states;
    auto mark = [&](const char* key, bool detected) {
        st[key] = detected ? Domain::PropertyVisualState::Pending
                           : Domain::PropertyVisualState::Undetected;
    };

    const Domain::ClientTemplate* matched_tpl = fill_empty_template_fields
        ? ClientReadinessEvaluator::findBestTemplateForDetection(
              detailed, cv.getClientPath(), templates)
        : nullptr;
    if (matched_tpl != nullptr) {
        applyTemplateToDraft(draft, *matched_tpl, store,
                             {.allow_autofill_identity = true,
                              .apply_default_files = false,
                              .locked_active = locked_active});
        st["dataSource"] = Domain::PropertyVisualState::Pending;
    } else if (fill_empty_template_fields &&
               (ClientReadinessEvaluator::isPlaceholderClientName(cv.getName()) ||
                (draft.is_new && !draft.user_edited_name)) &&
               !locked_active) {
        if (const std::string leaf =
                ClientReadinessEvaluator::folderLeafName(cv.getClientPath());
            !leaf.empty()) {
            cv.setName(store.makeUniqueName(leaf, cv.getIndex()));
            st["name"] = Domain::PropertyVisualState::Pending;
        }
    }

    if (detailed.base.metadata_file_name) {
        cv.setMetadataFile(*detailed.base.metadata_file_name);
        draft.metadata_origin = AssetSourceOrigin::ClientFolder;
    }
    mark("metadataFile", detailed.base.metadata_file_name.has_value());

    if (detailed.base.sprites_file_name) {
        cv.setSpritesFile(*detailed.base.sprites_file_name);
        draft.sprites_origin = AssetSourceOrigin::ClientFolder;
    }
    mark("spritesFile", detailed.base.sprites_file_name.has_value());

    if (detailed.base.dat_signature) {
        cv.setDatSignature(*detailed.base.dat_signature);
        draft.dat_sig_valid = true;
        draft.pending_invalid_dat_sig.reset();
    }
    mark("datSignature", detailed.base.dat_signature.has_value());

    if (detailed.base.spr_signature) {
        cv.setSprSignature(*detailed.base.spr_signature);
        draft.spr_sig_valid = true;
        draft.pending_invalid_spr_sig.reset();
    }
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
        const bool was_proto = (cv.getDataSource() == Domain::ItemDataSource::Protobuf);
        const std::string cur_dir = cv.getDataDirectory();
        const bool cur_dir_exists =
            !cur_dir.empty() &&
            !storage_paths_.resolveVersionDataDir(Utils::toUtf8Path(cur_dir)).empty();
        cv.setDataSource(Domain::ItemDataSource::Protobuf);
        if (cv.getDatFormat() == Domain::DatFormat::Unknown) {
            cv.setDatFormat(Domain::DatFormat::Format1057);
        }
        cv.setCustomItemsDbPath({});
        draft.items_db_origin = AssetSourceOrigin::None;
        st["dataSource"] = Domain::PropertyVisualState::Pending;

        // Re-pointing an existing profile to a Protobuf folder heals stale
        // "", "1330", "1525", missing, or legacy-client dataDirectory (and
        // OTB/OTBM fields if switching from legacy OTB/DAT) unless the user
        // set an explicit external override.
        const Domain::ClientTemplate* proto_tpl =
            matched_tpl ? matched_tpl
                        : ClientReadinessEvaluator::findBestTemplateForDetection(
                              detailed, cv.getClientPath(), templates);
        if (!was_proto && proto_tpl != nullptr) {
            if (cv.getVersion() < 1330u) cv.setVersion(proto_tpl->version);
            cv.setOtbVersion(proto_tpl->otb_id);
            cv.setOtbMajor(proto_tpl->otb_major);
            cv.setMapVersionsSupported(proto_tpl->otbm_versions);
        }
        const bool stale_proto_dir =
            !was_proto ||
            cur_dir.empty() ||
            Utils::equalsIgnoreCaseAscii(cur_dir, "1330") ||
            Utils::equalsIgnoreCaseAscii(cur_dir, "1525") ||
            !cur_dir_exists;
        if (draft.data_dir_origin != AssetSourceOrigin::UserOverride && stale_proto_dir) {
            std::string healed;
            if (proto_tpl && !proto_tpl->data_directory.empty() &&
                !storage_paths_.resolveVersionDataDir(Utils::toUtf8Path(proto_tpl->data_directory)).empty()) {
                healed = proto_tpl->data_directory;
            } else if (detailed.matched_data_directory &&
                       !detailed.matched_data_directory->empty()) {
                healed = *detailed.matched_data_directory;
            } else if (!storage_paths_.resolveVersionDataDir("1525-CrystalServer").empty()) {
                healed = "1525-CrystalServer";
            } else if (!storage_paths_.resolveVersionDataDir("1330").empty()) {
                healed = "1330";
            }
            if (!healed.empty() && healed != cur_dir) {
                cv.setDataDirectory(healed);
                draft.data_dir_origin = AssetSourceOrigin::BundledData;
                st["dataDir"] = Domain::PropertyVisualState::Pending;
            }
        }
    } else if (detailed.matched_source &&
               (fill_empty_template_fields ||
                cv.getDataSource() == Domain::ItemDataSource::Protobuf)) {
        cv.setDataSource(*detailed.matched_source);
        st["dataSource"] = Domain::PropertyVisualState::Pending;
    } else if (detailed.detected_source == Domain::ItemDataSource::DAT &&
               cv.getDataSource() == Domain::ItemDataSource::Protobuf) {
        cv.setDataSource(Domain::ItemDataSource::OTB);
        st["dataSource"] = Domain::PropertyVisualState::Pending;
    }

    if (detailed.matched_version && (cv.getVersion() == 0u || fill_empty_template_fields)) {
        cv.setVersion(*detailed.matched_version);
    }
    if (detailed.matched_otb_id && (cv.getOtbVersion() == 0u || fill_empty_template_fields)) {
        cv.setOtbVersion(*detailed.matched_otb_id);
    }
    if (detailed.matched_otb_major && (cv.getOtbMajor() == 0u || fill_empty_template_fields)) {
        cv.setOtbMajor(*detailed.matched_otb_major);
    }
    if (detailed.matched_data_directory &&
        (cv.getDataDirectory().empty() || fill_empty_template_fields)) {
        cv.setDataDirectory(*detailed.matched_data_directory);
        draft.data_dir_origin = AssetSourceOrigin::BundledData;
    }
    if (cv.getMapVersionsSupported().empty()) {
        if (const auto* tpl = findMatchingClientTemplate(cv, templates)) {
            cv.setMapVersionsSupported(tpl->otbm_versions);
        }
    }

    if (cv.getDataSource() != Domain::ItemDataSource::Protobuf &&
        cv.getDataSource() != Domain::ItemDataSource::DAT &&
        draft.items_db_origin != AssetSourceOrigin::UserOverride) {
        if (detailed.items_db_origin == AssetSourceOrigin::ClientFolder && detailed.items_db_path) {
            cv.setCustomItemsDbPath(normalizeNativePath(Utils::toUtf8Path(*detailed.items_db_path)));
            draft.items_db_origin = AssetSourceOrigin::ClientFolder;
            st["itemsDb"] = Domain::PropertyVisualState::Pending;
        } else {
            cv.setCustomItemsDbPath({});
            draft.items_db_origin = (detailed.items_db_origin == AssetSourceOrigin::BundledData)
                ? AssetSourceOrigin::BundledData
                : AssetSourceOrigin::None;
        }
    }

    // Never auto-override items.xml; refreshDraftReadiness resolves Bundled from Data Directory.
    if (draft.items_xml_origin != AssetSourceOrigin::UserOverride) {
        draft.items_xml_origin = AssetSourceOrigin::None;
    }

    draft.is_dirty = true;
    ClientReadinessEvaluator::refreshDraftReadiness(
        draft, storage_paths_.getBundledDataDir());
}

void ClientFormMapper::setClientPath(ClientConfigDraft& draft,
                                     const std::filesystem::path& path,
                                     bool sync_form) {
    draft.client.setClientPath(path);
    markDirty(draft, "clientPath");
    ClientReadinessEvaluator::refreshDraftReadiness(
        draft, storage_paths_.getBundledDataDir());
    copyResolvedPathsToForm(draft, sync_form ? std::string_view{} : std::string_view{"clientPath"});
}

void ClientFormMapper::setDataDirectory(ClientConfigDraft& draft,
                                        std::string_view dir,
                                        bool sync_form) {
    const auto data_root = storage_paths_.getBundledDataDir();
    auto [stored, origin] = ClientReadinessEvaluator::normalizeDataDirectory(
        dir, data_root);
    draft.client.setDataDirectory(stored);
    draft.data_dir_origin = origin;
    markDirty(draft, "dataDir");
    ClientReadinessEvaluator::refreshDraftReadiness(draft, data_root);
    copyResolvedPathsToForm(draft, sync_form ? std::string_view{} : std::string_view{"dataDir"});
}

void ClientFormMapper::setMetadataFile(ClientConfigDraft& draft,
                                       std::string_view file,
                                       AssetSourceOrigin origin,
                                       bool sync_form) {
    auto [stored, resolved_origin] = ClientReadinessEvaluator::resolveAssetFileStorage(
        file, draft.client.getClientPath(), origin);
    draft.client.setMetadataFile(stored);
    draft.metadata_origin = resolved_origin;
    markDirty(draft, "metadataFile");
    ClientReadinessEvaluator::refreshDraftReadiness(
        draft, storage_paths_.getBundledDataDir());
    if (sync_form) copyResolvedPathsToForm(draft, {});
}

void ClientFormMapper::setSpritesFile(ClientConfigDraft& draft,
                                      std::string_view file,
                                      AssetSourceOrigin origin,
                                      bool sync_form) {
    auto [stored, resolved_origin] = ClientReadinessEvaluator::resolveAssetFileStorage(
        file, draft.client.getClientPath(), origin);
    draft.client.setSpritesFile(stored);
    draft.sprites_origin = resolved_origin;
    markDirty(draft, "spritesFile");
    ClientReadinessEvaluator::refreshDraftReadiness(
        draft, storage_paths_.getBundledDataDir());
    if (sync_form) copyResolvedPathsToForm(draft, {});
}

void ClientFormMapper::setItemsDbPath(ClientConfigDraft& draft,
                                      const std::filesystem::path& path,
                                      AssetSourceOrigin origin,
                                      bool sync_form) {
    const auto data_root = storage_paths_.getBundledDataDir();
    auto [stored, resolved_origin] = ClientReadinessEvaluator::normalizeItemsDbPath(
        draft.client, path, origin, data_root);
    draft.client.setCustomItemsDbPath(stored);
    draft.items_db_origin = resolved_origin;
    markDirty(draft, "itemsDb");
    ClientReadinessEvaluator::refreshDraftReadiness(draft, data_root);
    if (sync_form) copyResolvedPathsToForm(draft, {});
}

void ClientFormMapper::setItemsXmlPath(ClientConfigDraft& draft,
                                       const std::filesystem::path& path,
                                       AssetSourceOrigin origin,
                                       bool sync_form) {
    const auto data_root = storage_paths_.getBundledDataDir();
    auto [stored, resolved_origin] = ClientReadinessEvaluator::normalizeItemsXmlPath(
        draft.client, path, origin, data_root);
    draft.client.setCustomItemsXmlPath(stored);
    draft.items_xml_origin = resolved_origin;
    markDirty(draft, "itemsXml");
    ClientReadinessEvaluator::refreshDraftReadiness(draft, data_root);
    if (sync_form) copyResolvedPathsToForm(draft, {});
}

void ClientFormMapper::resetItemsDbOverride(ClientConfigDraft& draft, uint32_t default_index) {
    const auto local_db = ClientReadinessEvaluator::findClientFolderItemsDb(
        draft.client.getClientPath(), draft.client.getDataSource());
    draft.client.setCustomItemsDbPath(local_db);
    draft.items_db_origin = local_db.empty()
        ? AssetSourceOrigin::None
        : AssetSourceOrigin::ClientFolder;
    markDirty(draft, "itemsDb");
    ClientReadinessEvaluator::refreshDraftReadiness(
        draft, storage_paths_.getBundledDataDir());
    syncFromDraft(&draft, default_index);
}

void ClientFormMapper::resetItemsXmlOverride(ClientConfigDraft& draft, uint32_t default_index) {
    draft.client.setCustomItemsXmlPath({});
    draft.items_xml_origin = AssetSourceOrigin::None;
    markDirty(draft, "itemsXml");
    ClientReadinessEvaluator::refreshDraftReadiness(
        draft, storage_paths_.getBundledDataDir());
    syncFromDraft(&draft, default_index);
}

void ClientFormMapper::setDatSignatureHex(ClientConfigDraft& draft, std::string_view hex) {
    uint32_t val = 0u;
    if (parseHexSignature(hex, val)) {
        draft.dat_sig_valid = true;
        draft.pending_invalid_dat_sig.reset();
        draft.client.setDatSignature(val);
        markDirty(draft, "datSignature");
    } else {
        draft.dat_sig_valid = false;
        draft.pending_invalid_dat_sig = std::string(hex);
        draft.is_dirty = true;
        draft.property_states["datSignature"] = Domain::PropertyVisualState::Undetected;
    }
}

void ClientFormMapper::setSprSignatureHex(ClientConfigDraft& draft, std::string_view hex) {
    uint32_t val = 0u;
    if (parseHexSignature(hex, val)) {
        draft.spr_sig_valid = true;
        draft.pending_invalid_spr_sig.reset();
        draft.client.setSprSignature(val);
        markDirty(draft, "sprSignature");
    } else {
        draft.spr_sig_valid = false;
        draft.pending_invalid_spr_sig = std::string(hex);
        draft.is_dirty = true;
        draft.property_states["sprSignature"] = Domain::PropertyVisualState::Undetected;
    }
}

} // namespace MapEditor::Services::ClientConfig
