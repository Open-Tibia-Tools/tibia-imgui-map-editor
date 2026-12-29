#include "Services/ClientConfig/ClientDraftStore.h"

#include <algorithm>
#include <format>
#include <spdlog/spdlog.h>
#include <utility>

#include "Domain/ClientVersion.h"
#include "Services/ClientConfig/ClientReadinessEvaluator.h"
#include "Services/ClientVersionPersistence.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/StoragePaths.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"

namespace MapEditor::Services::ClientConfig {

void ClientDraftStore::cloneFromRegistry(const ClientVersionRegistry* registry) {
    drafts_.clear();
    original_indices_.clear();
    draft_default_index_ = 0;
    original_default_index_ = 0;
    next_draft_index_ = 0;

    if (!registry) {
        rebuildFilteredVersions();
        return;
    }

    storage_paths_ = registry->getStoragePaths();
    const auto data_root = storage_paths_.getBundledDataDir();
    draft_default_index_ = registry->getDefaultVersion();
    original_default_index_ = draft_default_index_;

    for (const auto& [idx, cv] : registry->getVersionsMap()) {
        ClientConfigDraft draft;
        draft.client = cv;
        draft.client.setIndex(idx);
        draft.client.setDefault(draft_default_index_ != 0u && idx == draft_default_index_);
        draft.is_dirty = false;
        draft.is_new = false;
        ClientReadinessEvaluator::initDraftOrigins(draft, data_root);
        ClientReadinessEvaluator::refreshDraftReadiness(draft, data_root);
        drafts_.emplace(idx, std::move(draft));
        original_indices_.insert(idx);
        if (idx > next_draft_index_) {
            next_draft_index_ = idx;
        }
    }

    rebuildFilteredVersions();
}

const ClientConfigDraft* ClientDraftStore::getDraft(uint32_t index) const {
    const auto it = drafts_.find(index);
    return it != drafts_.end() ? &it->second : nullptr;
}

ClientConfigDraft* ClientDraftStore::findDraftMutable(uint32_t index) {
    const auto it = drafts_.find(index);
    return it != drafts_.end() ? &it->second : nullptr;
}

void ClientDraftStore::setSortSpec(ClientSortColumn column, bool ascending) {
    sort_column_ = column;
    sort_ascending_ = ascending;
    rebuildFilteredVersions();
}

void ClientDraftStore::rebuildFilteredVersions() {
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
        case ClientSortColumn::Name:
            res = Utils::compareIgnoreCaseAscii(a.client.getName(), b.client.getName());
            break;
        case ClientSortColumn::Version:
            res = (a.client.getVersion() < b.client.getVersion())
                ? -1
                : (a.client.getVersion() > b.client.getVersion() ? 1 : 0);
            break;
        case ClientSortColumn::Type:
            res = static_cast<int>(a.client.getDataSource()) -
                  static_cast<int>(b.client.getDataSource());
            break;
        case ClientSortColumn::Default:
            res = (draft_default_index_ == b_idx ? 1 : 0) -
                  (draft_default_index_ == a_idx ? 1 : 0);
            break;
        }
        if (res == 0) return a_idx < b_idx;
        return sort_ascending_ ? (res < 0) : (res > 0);
    };
    std::sort(filtered_versions_.begin(), filtered_versions_.end(), cmp);
}

bool ClientDraftStore::isNameDuplicate(std::string_view name, uint32_t exclude_index) const {
    const std::string_view trimmed = Utils::trimAsciiWhitespace(name);
    if (trimmed.empty()) return false;
    for (const auto& [idx, draft] : drafts_) {
        if (idx == exclude_index) continue;
        if (Utils::trimAsciiWhitespace(draft.client.getName()) == trimmed) {
            return true;
        }
    }
    return false;
}

std::string ClientDraftStore::makeUniqueName(std::string_view base_name,
                                             uint32_t exclude_index) const {
    std::string candidate(Utils::trimAsciiWhitespace(base_name));
    if (candidate.empty()) candidate = "Tibia Client";
    if (!isNameDuplicate(candidate, exclude_index)) return candidate;

    for (int n = 2; n < 1000; ++n) {
        std::string next = std::format("{} ({})", candidate, n);
        if (!isNameDuplicate(next, exclude_index)) return next;
    }
    return candidate;
}

size_t ClientDraftStore::dirtyDraftCount() const {
    size_t count = 0;
    for (const auto& [idx, draft] : drafts_) {
        (void)idx;
        if (draft.is_dirty || draft.is_new || !draft.dat_sig_valid || !draft.spr_sig_valid) {
            ++count;
        }
    }
    for (uint32_t orig_idx : original_indices_) {
        if (!drafts_.contains(orig_idx)) ++count;
    }
    return count;
}

bool ClientDraftStore::hasDirty() const {
    if (draft_default_index_ != original_default_index_) return true;
    if (drafts_.size() != original_indices_.size()) return true;
    for (uint32_t orig_idx : original_indices_) {
        if (!drafts_.contains(orig_idx)) return true;
    }
    for (const auto& [idx, draft] : drafts_) {
        (void)idx;
        if (draft.is_dirty || draft.is_new || !draft.dat_sig_valid || !draft.spr_sig_valid) {
            return true;
        }
    }
    return false;
}

uint32_t ClientDraftStore::addDraft() {
    const uint32_t new_index = ++next_draft_index_;
    Domain::ClientVersion cv(new_index, 0u, makeUniqueName("New Client"), 0u);
    cv.setDataSource(Domain::ItemDataSource::OTB);
    cv.setDefault(false);

    const auto data_root = storage_paths_.getBundledDataDir();
    ClientConfigDraft draft;
    draft.client = std::move(cv);
    draft.is_dirty = true;
    draft.is_new = true;
    ClientReadinessEvaluator::initDraftOrigins(draft, data_root);
    ClientReadinessEvaluator::refreshDraftReadiness(draft, data_root);

    drafts_.emplace(new_index, std::move(draft));
    rebuildFilteredVersions();
    return new_index;
}

uint32_t ClientDraftStore::duplicateDraft(uint32_t from_index) {
    const auto* src = getDraft(from_index);
    if (!src) return 0u;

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
    ClientReadinessEvaluator::refreshDraftReadiness(copy, storage_paths_.getBundledDataDir());

    drafts_.emplace(new_index, std::move(copy));
    rebuildFilteredVersions();
    return new_index;
}

bool ClientDraftStore::deleteDraft(uint32_t index) {
    if (index == 0u || !drafts_.contains(index)) return false;

    drafts_.erase(index);
    if (draft_default_index_ == index) {
        draft_default_index_ = 0u;
    }
    rebuildFilteredVersions();
    return true;
}

bool ClientDraftStore::setDefaultClient(uint32_t index) {
    if (index != 0u && !drafts_.contains(index)) return false;
    if (draft_default_index_ == index) return false;

    draft_default_index_ = index;
    for (auto& [idx, draft] : drafts_) {
        const bool should_be_def = (index != 0u && idx == index);
        if (draft.client.isDefault() != should_be_def) {
            draft.client.setDefault(should_be_def);
            draft.is_dirty = true;
            draft.property_states["default"] = Domain::PropertyVisualState::Pending;
        }
    }
    return true;
}

std::vector<ClientVersionHint> ClientDraftStore::buildHintSnapshot(
    const std::vector<Domain::ClientTemplate>& templates) const {
    std::map<uint32_t, Domain::ClientVersion> draft_versions;
    for (const auto& [idx, draft] : drafts_) {
        draft_versions.emplace(idx, draft.client);
    }
    return ClientAssetDetector::buildHintSnapshot(draft_versions, templates);
}

bool ClientDraftStore::validateBeforeSave(std::string& out_error) const {
    out_error.clear();

    std::unordered_set<std::string> seen_names;
    for (const auto& [idx, draft] : drafts_) {
        const std::string trimmed_name(Utils::trimAsciiWhitespace(draft.client.getName()));
        if (trimmed_name.empty()) {
            out_error = std::format("Client #{} must have a non-empty name.", idx);
            return false;
        }
        if (!draft.dat_sig_valid || !draft.spr_sig_valid) {
            const char* which = (!draft.dat_sig_valid && !draft.spr_sig_valid)
                ? "DAT and SPR signatures"
                : (!draft.dat_sig_valid ? "DAT signature" : "SPR signature");
            out_error = std::format(
                "Client '{}' has an invalid {}. Signatures must be valid hexadecimal values (up to 8 hex digits).",
                trimmed_name, which);
            return false;
        }
        if (!seen_names.insert(trimmed_name).second) {
            out_error = std::format(
                "Duplicate client name: '{}'. Each client must have a unique name.",
                trimmed_name);
            return false;
        }
        if (draft.client.getVersion() == 0u) {
            out_error = std::format(
                "Client '{}' must have a valid client version (> 0).",
                trimmed_name);
            return false;
        }
    }
    return true;
}

bool ClientDraftStore::commitToRegistry(ClientVersionRegistry& registry, std::string& out_error) {
    if (!validateBeforeSave(out_error)) return false;

    storage_paths_ = registry.getStoragePaths();
    auto save_path = registry.getClientsFilePath();
    if (save_path.empty()) {
        save_path = storage_paths_.getClientsSavedTomlPath();
        registry.setClientsFilePath(save_path);
    }

    std::map<uint32_t, Domain::ClientVersion> committed;
    for (const auto& [idx, draft] : drafts_) {
        Domain::ClientVersion cv = draft.client;
        cv.setIndex(idx);
        cv.setName(std::string(Utils::trimAsciiWhitespace(cv.getName())));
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
    if (!ClientVersionPersistence::saveToToml(save_path, committed, draft_default_index_, &io_err)) {
        out_error = io_err.empty()
            ? std::format("Failed to write client configuration to {}.",
                          Utils::fromUtf8Path(save_path))
            : io_err;
        spdlog::error("ClientDraftStore::commitToRegistry failed: {}", out_error);
        return false;
    }

    // Commit drafts into live registry ONLY after atomic TOML write succeeded
    std::vector<uint32_t> to_remove;
    for (const auto& [idx, cv] : registry.getVersionsMap()) {
        (void)cv;
        if (!committed.contains(idx)) to_remove.push_back(idx);
    }
    for (uint32_t idx : to_remove) {
        registry.removeClient(idx);
    }

    registry.setNextIndex(next_draft_index_);
    for (auto& [idx, cv] : committed) {
        if (registry.getVersion(idx)) {
            registry.updateClient(idx, cv);
        } else {
            registry.addClient(cv);
        }
    }
    registry.setDefaultVersion(draft_default_index_);

    original_indices_.clear();
    original_default_index_ = draft_default_index_;
    const auto data_root = storage_paths_.getBundledDataDir();
    for (auto& [idx, draft] : drafts_) {
        if (const auto it = committed.find(idx); it != committed.end()) {
            draft.client = it->second;
        }
        draft.is_dirty = false;
        draft.is_new = false;
        draft.dat_sig_valid = true;
        draft.spr_sig_valid = true;
        draft.pending_invalid_dat_sig.reset();
        draft.pending_invalid_spr_sig.reset();
        for (auto& [key, st] : draft.property_states) {
            (void)key;
            if (st == Domain::PropertyVisualState::Pending) {
                st = Domain::PropertyVisualState::Saved;
            }
        }
        ClientReadinessEvaluator::initDraftOrigins(draft, data_root);
        ClientReadinessEvaluator::refreshDraftReadiness(draft, data_root);
        original_indices_.insert(idx);
    }

    rebuildFilteredVersions();
    return true;
}

bool ClientDraftStore::exportProfile(uint32_t index,
                                     const std::filesystem::path& path,
                                     bool strip_local_paths,
                                     std::string* out_error) const {
    const auto* draft = getDraft(index);
    if (!draft) {
        if (out_error) *out_error = "No client profile selected.";
        return false;
    }
    return ClientVersionPersistence::exportProfileToToml(
        path, draft->client, strip_local_paths, out_error);
}

std::optional<uint32_t> ClientDraftStore::importProfile(const std::filesystem::path& path,
                                                        std::string& out_error) {
    out_error.clear();
    std::string err;
    auto imported = ClientVersionPersistence::importProfileFromToml(path, &err);
    if (!imported.has_value()) {
        out_error = err.empty() ? "Failed to import TOML client profile." : err;
        return std::nullopt;
    }

    const uint32_t new_index = ++next_draft_index_;
    imported->setIndex(new_index);
    imported->setName(makeUniqueName(imported->getName()));
    imported->setDefault(false);

    const auto data_root = storage_paths_.getBundledDataDir();
    ClientConfigDraft draft;
    draft.client = std::move(*imported);
    draft.is_dirty = true;
    draft.is_new = true;
    ClientReadinessEvaluator::initDraftOrigins(draft, data_root);
    ClientReadinessEvaluator::refreshDraftReadiness(draft, data_root);

    drafts_.emplace(new_index, std::move(draft));
    rebuildFilteredVersions();
    return new_index;
}

} // namespace MapEditor::Services::ClientConfig
