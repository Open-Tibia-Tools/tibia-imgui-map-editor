#include "Presentation/Dialogs/ClientConfigurationController.h"
#include "Services/ClientVersionPersistence.h"
#include "Services/StoragePaths.h"
#include <cctype>
#include <format>
#include <spdlog/spdlog.h>
#include <string_view>

namespace MapEditor {
namespace Presentation {

using Services::ClientConfig::ClientConfigDraft;
using Services::ClientConfig::normalizeNativePath;

namespace {

std::string trimCopy(std::string_view sv) {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front())) != 0) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back())) != 0) {
        sv.remove_suffix(1);
    }
    return std::string(sv);
}

} // namespace

ClientConfigurationController::~ClientConfigurationController() {
    detector_.shutdown();
}

// === Public lifecycle contract ===

void ClientConfigurationController::init(Services::ClientVersionRegistry* registry,
                                         ChangeCallback on_change,
                                         ReloadCallback on_reload_client) {
    registry_ = registry;
    on_change_ = std::move(on_change);
    on_reload_client_ = std::move(on_reload_client);
}

void ClientConfigurationController::open(uint32_t active_client_index,
                                         const Domain::ClientVersion* loaded_snapshot) {
    is_open_ = true;
    validation_error_.clear();

    cancelAllAsyncJobs();

    active_loaded_index_ = active_client_index;
    loaded_snapshot_ = (loaded_snapshot != nullptr)
        ? std::optional<Domain::ClientVersion>(*loaded_snapshot)
        : std::nullopt;

    cloneDraftsFromRegistry();

    reload_required_ = false;
    if (active_loaded_index_ != 0u && loaded_snapshot_.has_value()) {
        if (const auto* d = getDraft(active_loaded_index_)) {
            reload_required_ = hasRuntimeRelevantChanges(d->client, *loaded_snapshot_);
        }
    }

    if (active_loaded_index_ != 0u && drafts_.contains(active_loaded_index_)) {
        selected_client_index_ = active_loaded_index_;
    } else if (draft_default_index_ != 0u && drafts_.contains(draft_default_index_)) {
        selected_client_index_ = draft_default_index_;
    } else {
        selected_client_index_ = drafts_.empty() ? 0u : drafts_.begin()->first;
    }

    populateVersionData();
    syncBuffersFromSelected();
}

void ClientConfigurationController::close() {
    is_open_ = false;
    cancelAllAsyncJobs();
}

void ClientConfigurationController::requestReloadActiveClient() {
    if (!on_reload_client_) return;
    const uint32_t target = (active_loaded_index_ != 0u) ? active_loaded_index_ : selected_client_index_;
    if (target == 0u) return;
    on_reload_client_(target);
}

void ClientConfigurationController::cloneDraftsFromRegistry() {
    drafts_.clear();
    original_indices_.clear();
    draft_default_index_ = 0;
    original_default_index_ = 0;
    next_draft_index_ = 0;

    if (!registry_) return;

    draft_default_index_ = registry_->getDefaultVersion();
    original_default_index_ = draft_default_index_;

    for (const auto& [idx, cv] : registry_->getVersionsMap()) {
        ClientConfigDraft draft;
        draft.client = cv;
        draft.client.setIndex(idx);
        draft.client.setDefault(draft_default_index_ != 0u && idx == draft_default_index_);
        draft.client.clearDirty();
        draft.is_dirty = false;
        draft.is_new = false;
        initDraftOrigins(draft);
        refreshDraftReadiness(draft);
        drafts_.emplace(idx, std::move(draft));
        original_indices_.insert(idx);
        if (idx > next_draft_index_) {
            next_draft_index_ = idx;
        }
    }
}

// === Registry & Draft Access ===

const std::vector<Domain::ClientTemplate>& ClientConfigurationController::templates() const {
    static const std::vector<Domain::ClientTemplate> kEmpty;
    return registry_ ? registry_->getTemplates() : kEmpty;
}

const Domain::ClientTemplate* ClientConfigurationController::findMatchingTemplate(
    const Domain::ClientVersion& cv) const {
    const auto& tpls = templates();
    if (cv.getVersion() == 0u || tpls.empty()) return nullptr;

    const Domain::ClientTemplate* best = nullptr;
    int best_score = -1;
    for (const auto& tpl : tpls) {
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

ClientConfigDraft* ClientConfigurationController::getDraft(uint32_t index) {
    auto it = drafts_.find(index);
    return it != drafts_.end() ? &it->second : nullptr;
}
const ClientConfigDraft* ClientConfigurationController::getDraft(uint32_t index) const {
    auto it = drafts_.find(index);
    return it != drafts_.end() ? &it->second : nullptr;
}
ClientConfigDraft* ClientConfigurationController::getSelectedDraft() {
    return getDraft(selected_client_index_);
}
const ClientConfigDraft* ClientConfigurationController::getSelectedDraft() const {
    return getDraft(selected_client_index_);
}

size_t ClientConfigurationController::dirtyDraftCount() const {
    size_t count = 0;
    for (const auto& [idx, draft] : drafts_) { (void)idx; if (draft.is_dirty || draft.is_new) ++count; }
    for (uint32_t orig_idx : original_indices_) if (!drafts_.contains(orig_idx)) ++count;
    return count;
}

// === Selection & CRUD ===

void ClientConfigurationController::selectClient(uint32_t index) {
    if (index == selected_client_index_) return;
    if (index != 0u && !drafts_.contains(index)) return;
    selected_client_index_ = index;
    syncBuffersFromSelected();
}

void ClientConfigurationController::setDefaultClient(uint32_t index) {
    if (index != 0u && !drafts_.contains(index)) return;
    if (draft_default_index_ == index) return;

    draft_default_index_ = index;
    for (auto& [idx, draft] : drafts_) {
        const bool should_be_def = (index != 0u && idx == index);
        if (draft.client.isDefault() != should_be_def) {
            draft.client.setDefault(should_be_def);
            draft.is_dirty = true;
            draft.property_states["default"] = Domain::PropertyVisualState::Pending;
        }
    }
    is_default_bool_ = (selected_client_index_ != 0u &&
                        draft_default_index_ == selected_client_index_);
}

std::string ClientConfigurationController::makeUniqueName(const std::string& base_name,
                                                          uint32_t exclude_index) const {
    std::string candidate = trimCopy(base_name);
    if (candidate.empty()) candidate = "Tibia Client";
    if (!isNameDuplicate(candidate, exclude_index)) return candidate;

    for (int n = 2; n < 1000; ++n) {
        std::string next = std::format("{} ({})", candidate, n);
        if (!isNameDuplicate(next, exclude_index)) return next;
    }
    return candidate;
}

bool ClientConfigurationController::isNameDuplicate(const std::string& name,
                                                    uint32_t exclude_index) const {
    const std::string trimmed = trimCopy(name);
    if (trimmed.empty()) return false;
    for (const auto& [idx, draft] : drafts_) {
        if (idx == exclude_index) continue;
        if (trimCopy(draft.client.getName()) == trimmed) return true;
    }
    return false;
}

uint32_t ClientConfigurationController::addClient() {
    const uint32_t new_index = ++next_draft_index_;
    Domain::ClientVersion cv(new_index, 0u, makeUniqueName("New Client"), 0u);
    cv.setDataSource(Domain::ItemDataSource::OTB);
    cv.setDefault(false);

    ClientConfigDraft draft;
    draft.client = std::move(cv);
    draft.is_dirty = true;
    draft.is_new = true;
    initDraftOrigins(draft);
    refreshDraftReadiness(draft);

    drafts_.emplace(new_index, std::move(draft));
    populateVersionData();
    selectClient(new_index);
    return new_index;
}

uint32_t ClientConfigurationController::duplicateClient(uint32_t from_index) {
    const auto* src = getDraft(from_index);
    if (!src) return 0;

    const uint32_t new_index = ++next_draft_index_;
    ClientConfigDraft copy;
    copy.client = src->client;
    copy.client.setIndex(new_index);
    copy.client.setName(makeUniqueName(src->client.getName() + " (Copy)"));
    copy.client.setDefault(false);
    copy.is_dirty = true;
    copy.is_new = true;
    copy.metadata_origin = src->metadata_origin;
    copy.sprites_origin = src->sprites_origin;
    copy.items_db_origin = src->items_db_origin;
    copy.items_xml_origin = src->items_xml_origin;
    copy.data_dir_origin = src->data_dir_origin;
    refreshDraftReadiness(copy);

    drafts_.emplace(new_index, std::move(copy));
    populateVersionData();
    selectClient(new_index);
    return new_index;
}

bool ClientConfigurationController::deleteClient(uint32_t index) {
    if (index == 0u || isClientLockedActive(index)) return false;
    if (!drafts_.contains(index)) return false;

    drafts_.erase(index);
    if (draft_default_index_ == index) {
        draft_default_index_ = 0;
    }

    populateVersionData();
    if (selected_client_index_ == index) {
        selected_client_index_ = filtered_versions_.empty() ? 0u : filtered_versions_.front();
        syncBuffersFromSelected();
    }
    return true;
}

// === Persistence, Import & Export (100% TOML) ===

bool ClientConfigurationController::hasDirty() const {
    if (draft_default_index_ != original_default_index_) return true;
    if (drafts_.size() != original_indices_.size()) return true;
    for (uint32_t orig_idx : original_indices_) {
        if (!drafts_.contains(orig_idx)) return true;
    }
    for (const auto& [idx, draft] : drafts_) {
        (void)idx;
        if (draft.is_dirty || draft.is_new) return true;
    }
    return false;
}

bool ClientConfigurationController::validateBeforeSave() {
    validation_error_.clear();

    if (selected_client_index_ != 0u && (!dat_sig_valid_ || !spr_sig_valid_)) {
        validation_error_ = "DAT and SPR signatures must be valid hexadecimal values (up to 8 hex digits).";
        return false;
    }

    std::unordered_set<std::string> seen_names;
    for (const auto& [idx, draft] : drafts_) {
        const std::string trimmed_name = trimCopy(draft.client.getName());
        if (trimmed_name.empty()) {
            validation_error_ = std::format("Client #{} must have a non-empty name.", idx);
            return false;
        }
        if (!seen_names.insert(trimmed_name).second) {
            validation_error_ = std::format("Duplicate client name: '{}'. Each client must have a unique name.",
                                            trimmed_name);
            return false;
        }
        if (draft.client.getVersion() == 0u) {
            validation_error_ = std::format("Client '{}' must have a valid client version (> 0).",
                                            trimmed_name);
            return false;
        }
    }
    return true;
}

bool ClientConfigurationController::saveAll() {
    if (!registry_) {
        validation_error_ = "Client registry is unavailable.";
        return false;
    }
    if (!validateBeforeSave()) return false;

    auto save_path = registry_->getClientsFilePath();
    if (save_path.empty()) {
        save_path = Services::StoragePaths::getClientsSavedTomlPath();
        registry_->setClientsFilePath(save_path);
    }

    std::map<uint32_t, Domain::ClientVersion> committed;
    for (const auto& [idx, draft] : drafts_) {
        Domain::ClientVersion cv = draft.client;
        cv.setIndex(idx);
        cv.setName(trimCopy(cv.getName()));
        if (!cv.getClientPath().empty()) {
            cv.setClientPath(normalizeNativePath(cv.getClientPath()));
        }
        if (!cv.getCustomItemsDbPath().empty()) {
            const auto& db = cv.getCustomItemsDbPath();
            if (db.is_relative() && !cv.getClientPath().empty()) {
                cv.setCustomItemsDbPath(normalizeNativePath(cv.getClientPath() / db));
            } else {
                cv.setCustomItemsDbPath(normalizeNativePath(db));
            }
        }
        if (!cv.getCustomItemsXmlPath().empty()) {
            cv.setCustomItemsXmlPath(normalizeNativePath(cv.getCustomItemsXmlPath()));
        }
        cv.setDefault(draft_default_index_ != 0u && idx == draft_default_index_);
        committed.emplace(idx, std::move(cv));
    }

    std::string io_err;
    if (!Services::ClientVersionPersistence::saveToToml(
            save_path, committed, draft_default_index_, &io_err)) {
        validation_error_ = io_err.empty()
            ? std::format("Failed to write client configuration to {}.",
                          Utils::fromUtf8Path(save_path))
            : io_err;
        spdlog::error("ClientConfigurationController::saveAll failed: {}", validation_error_);
        return false;
    }

    // Commit drafts into live registry ONLY after atomic TOML write succeeded
    std::vector<uint32_t> to_remove;
    for (const auto& [idx, _] : registry_->getVersionsMap()) {
        if (!committed.contains(idx)) to_remove.push_back(idx);
    }
    for (uint32_t idx : to_remove) registry_->removeClient(idx);

    registry_->setNextIndex(next_draft_index_);
    for (auto& [idx, cv] : committed) {
        cv.clearDirty();
        cv.backup();
        if (registry_->getVersion(idx)) registry_->updateClient(idx, cv);
        else registry_->addClient(cv);
    }
    registry_->setDefaultVersion(draft_default_index_);

    original_indices_.clear();
    original_default_index_ = draft_default_index_;
    for (auto& [idx, draft] : drafts_) {
        if (const auto it = committed.find(idx); it != committed.end()) {
            draft.client = it->second;
        }
        draft.client.clearDirty();
        draft.is_dirty = false;
        draft.is_new = false;
        for (auto& [k, st] : draft.property_states) {
            (void)k;
            if (st == Domain::PropertyVisualState::Pending) st = Domain::PropertyVisualState::Saved;
        }
        initDraftOrigins(draft);
        refreshDraftReadiness(draft);
        original_indices_.insert(idx);
    }

    if (active_loaded_index_ != 0u && loaded_snapshot_.has_value()) {
        if (const auto it = committed.find(active_loaded_index_); it != committed.end()) {
            reload_required_ = hasRuntimeRelevantChanges(it->second, *loaded_snapshot_);
        }
    }

    syncBuffersFromSelected();
    populateVersionData();
    if (on_change_) on_change_();
    return true;
}

void ClientConfigurationController::discardChanges() {
    cancelAllAsyncJobs();
    validation_error_.clear();

    cloneDraftsFromRegistry();

    if (selected_client_index_ != 0u && !drafts_.contains(selected_client_index_)) selected_client_index_ = 0;
    if (selected_client_index_ == 0u) {
        if (draft_default_index_ != 0u && drafts_.contains(draft_default_index_)) {
            selected_client_index_ = draft_default_index_;
        } else if (!drafts_.empty()) {
            selected_client_index_ = drafts_.begin()->first;
        }
    }

    populateVersionData();
    syncBuffersFromSelected();
}

bool ClientConfigurationController::exportActiveProfile(const std::filesystem::path& path,
                                                        bool strip_local_paths,
                                                        std::string* out_error) const {
    const auto* draft = getSelectedDraft();
    if (!draft) {
        if (out_error) *out_error = "No client profile selected.";
        return false;
    }
    return Services::ClientVersionPersistence::exportProfileToToml(
        path, draft->client, strip_local_paths, out_error);
}

bool ClientConfigurationController::importProfile(const std::filesystem::path& path,
                                                  std::string* out_error) {
    std::string err;
    auto imported = Services::ClientVersionPersistence::importProfileFromToml(path, &err);
    if (!imported.has_value()) {
        validation_error_ = err.empty() ? "Failed to import TOML client profile." : err;
        if (out_error) *out_error = validation_error_;
        return false;
    }

    const uint32_t new_index = ++next_draft_index_;
    imported->setIndex(new_index);
    imported->setName(makeUniqueName(imported->getName()));
    imported->setDefault(false);

    ClientConfigDraft draft;
    draft.client = std::move(*imported);
    draft.is_dirty = true;
    draft.is_new = true;
    initDraftOrigins(draft);
    refreshDraftReadiness(draft);

    drafts_.emplace(new_index, std::move(draft));
    populateVersionData();
    selectClient(new_index);
    return true;
}

} // namespace Presentation
} // namespace MapEditor
