#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "Domain/ClientVersionTypes.h"
#include "Services/ClientAssetDetector.h"
#include "Services/ClientConfig/ClientConfigDraft.h"
#include "Services/StoragePaths.h"

namespace MapEditor::Services {
class ClientVersionRegistry;
} // namespace MapEditor::Services

namespace MapEditor::Services::ClientConfig {

/**
 * Owns isolated client configuration drafts, sorting/filtering state,
 * dirty tracking, cross-draft validation, and atomic persistence to TOML
 * plus live registry commit.
 */
class ClientDraftStore {
public:
    ClientDraftStore() noexcept = default;
    explicit ClientDraftStore(StoragePaths storage_paths) noexcept
        : storage_paths_(storage_paths) {}

    void setStoragePaths(StoragePaths storage_paths) noexcept {
        storage_paths_ = storage_paths;
    }

    // === Registry Snapshot & Lifecycle ===
    void cloneFromRegistry(const ClientVersionRegistry* registry);

    // === Read-Only Accessors ===
    [[nodiscard]] const ClientConfigDraft* getDraft(uint32_t index) const;
    [[nodiscard]] ClientConfigDraft* findDraftMutable(uint32_t index);
    [[nodiscard]] bool contains(uint32_t index) const { return drafts_.contains(index); }
    [[nodiscard]] bool empty() const { return drafts_.empty(); }
    [[nodiscard]] size_t size() const { return drafts_.size(); }
    [[nodiscard]] uint32_t firstIndex() const { return drafts_.empty() ? 0u : drafts_.begin()->first; }
    [[nodiscard]] uint32_t defaultIndex() const { return draft_default_index_; }
    [[nodiscard]] const std::vector<uint32_t>& filteredVersions() const {
        return filtered_versions_;
    }

    // === Sorting & Filtering ===
    void setSortSpec(ClientSortColumn column, bool ascending);
    void rebuildFilteredVersions();

    // === Name Uniqueness ===
    [[nodiscard]] bool isNameDuplicate(std::string_view name, uint32_t exclude_index = 0) const;
    [[nodiscard]] std::string makeUniqueName(std::string_view base_name,
                                             uint32_t exclude_index = 0) const;

    // === Dirty State ===
    [[nodiscard]] size_t dirtyDraftCount() const;
    [[nodiscard]] bool hasDirty() const;

    // === Draft CRUD & Default Flag ===
    uint32_t addDraft();
    uint32_t duplicateDraft(uint32_t from_index);
    bool deleteDraft(uint32_t index);
    bool setDefaultClient(uint32_t index);

    // === Detection Hints ===
    [[nodiscard]] std::vector<ClientVersionHint> buildHintSnapshot(
        const std::vector<Domain::ClientTemplate>& templates) const;

    // === Validation, Persistence & Profile I/O ===
    [[nodiscard]] bool validateBeforeSave(std::string& out_error) const;
    [[nodiscard]] bool commitToRegistry(ClientVersionRegistry& registry, std::string& out_error);
    [[nodiscard]] bool exportProfile(uint32_t index,
                                     const std::filesystem::path& path,
                                     bool strip_local_paths,
                                     std::string* out_error = nullptr) const;
    [[nodiscard]] std::optional<uint32_t> importProfile(const std::filesystem::path& path,
                                                        std::string& out_error);

private:
    StoragePaths storage_paths_;
    std::map<uint32_t, ClientConfigDraft> drafts_;
    std::unordered_set<uint32_t> original_indices_;
    uint32_t draft_default_index_ = 0;
    uint32_t original_default_index_ = 0;
    uint32_t next_draft_index_ = 0;

    ClientSortColumn sort_column_ = ClientSortColumn::Name;
    bool sort_ascending_ = true;
    std::vector<uint32_t> filtered_versions_;
};

} // namespace MapEditor::Services::ClientConfig
