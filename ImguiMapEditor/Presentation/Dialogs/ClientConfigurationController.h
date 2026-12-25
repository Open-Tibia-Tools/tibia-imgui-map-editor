#pragma once

#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "Presentation/Dialogs/ClientConfigurationDraft.h"
#include "Services/AsyncClientDetector.h"
#include "Services/ClientAssetDetector.h"
#include "Services/ClientConfig/IClientConfigEditorModel.h"
#include "Services/ClientVersionRegistry.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace MapEditor {
namespace Presentation {

class ClientConfigurationController final
    : public Services::ClientConfig::IClientConfigEditorModel {
public:
    using ChangeCallback = std::function<void()>;
    using ReloadCallback = std::function<void(uint32_t)>;

    ClientConfigurationController() = default;
    ~ClientConfigurationController() override;

    ClientConfigurationController(const ClientConfigurationController&) = delete;
    ClientConfigurationController& operator=(const ClientConfigurationController&) = delete;

    // === Public contract with Application / DialogContainer ===
    void init(Services::ClientVersionRegistry* registry,
              ChangeCallback on_change,
              ReloadCallback on_reload_client = nullptr);
    void open(uint32_t active_client_index = 0,
              const Domain::ClientVersion* loaded_snapshot = nullptr);
    void close() override;
    void processAsync();
    void requestReloadActiveClient() override;

    // === IClientConfigEditorModel Read-Only Queries & Status ===
    [[nodiscard]] Services::ClientConfig::ClientConfigEditorStatus status() const override;
    [[nodiscard]] const std::string& validationError() const override { return validation_error_; }
    [[nodiscard]] const std::vector<Domain::ClientTemplate>& templates() const override;
    [[nodiscard]] const std::vector<uint32_t>& filteredVersions() const override {
        return filtered_versions_;
    }
    [[nodiscard]] const Services::ClientConfig::ClientConfigDraft* getDraft(
        uint32_t index) const override;

    // === Convenience Query Helpers (Controller / Tests) ===
    [[nodiscard]] bool isOpen() const { return is_open_; }
    [[nodiscard]] bool isReloadRequired() const { return reload_required_; }
    [[nodiscard]] const Services::ClientVersionRegistry* registry() const { return registry_; }
    [[nodiscard]] const std::map<uint32_t, Services::ClientConfig::ClientConfigDraft>& drafts() const {
        return drafts_;
    }
    [[nodiscard]] Services::ClientConfig::ClientConfigDraft* getDraft(uint32_t index);
    [[nodiscard]] Services::ClientConfig::ClientConfigDraft* getSelectedDraft();
    [[nodiscard]] const Services::ClientConfig::ClientConfigDraft* getSelectedDraft() const {
        return getDraft(selected_client_index_);
    }
    [[nodiscard]] size_t totalDraftCount() const { return drafts_.size(); }
    [[nodiscard]] size_t dirtyDraftCount() const;
    [[nodiscard]] uint32_t selectedIndex() const { return selected_client_index_; }
    [[nodiscard]] uint32_t activeLoadedIndex() const { return active_loaded_index_; }
    [[nodiscard]] bool isClientLockedActive(uint32_t index) const {
        return index != 0u && index == active_loaded_index_;
    }
    [[nodiscard]] uint32_t defaultClientIndex() const { return draft_default_index_; }
    [[nodiscard]] bool hasDirty() const;
    [[nodiscard]] bool isDetectingClient(uint32_t index) const;

    // === Value-Typed Form State & Field Commit ===
    [[nodiscard]] const Services::ClientConfig::ClientConfigFormState& formState() const override {
        return form_state_;
    }
    [[nodiscard]] Services::ClientConfig::ClientConfigFormState& mutableFormState() override {
        return form_state_;
    }
    void commitFormField(Services::ClientConfig::ClientConfigFormField field,
                         bool finalize = true) override;

    // === Template & Folder Detection Actions ===
    void applyTemplate(const Domain::ClientTemplate& tpl,
                       bool autofill_identity = true) override;
    void applyClientFolderAndDetect(const std::filesystem::path& folder) override;

    // === Selection, Sorting & Draft CRUD (zero live registry mutation until saveAll) ===
    void selectClient(uint32_t index) override;
    void setDefaultClient(uint32_t index) override;
    void setSortSpec(Services::ClientConfig::ClientSortColumn column, bool ascending) override;
    void populateVersionData();
    uint32_t addClient() override;
    uint32_t duplicateClient(uint32_t from_index) override;
    bool deleteClient(uint32_t index) override;
    [[nodiscard]] std::string makeUniqueName(std::string_view base_name,
                                             uint32_t exclude_index = 0) const;

    // === Persistence, Import & Export (100% TOML) ===
    [[nodiscard]] bool validateBeforeSave();
    [[nodiscard]] bool saveAll() override;
    void discardChanges() override;
    void clearValidationError() { validation_error_.clear(); }
    [[nodiscard]] bool exportActiveProfile(const std::filesystem::path& path,
                                           bool strip_local_paths,
                                           std::string* out_error = nullptr) const override;
    [[nodiscard]] bool importProfile(const std::filesystem::path& path,
                                     std::string* out_error = nullptr) override;

    // === Async Detection & Property Visual States ===
    void triggerAsyncDetection(uint32_t client_index);
    void setPropertyState(uint32_t index, const char* name, Domain::PropertyVisualState state);
    [[nodiscard]] const std::unordered_map<std::string, Domain::PropertyVisualState>&
    getStates(uint32_t index) const;

    // === Concrete Field Mutators & Form Sync ===
    void syncFormFromSelected();
    void setSelectedName(const std::string& name);
    void setSelectedDataSource(Domain::ItemDataSource ds);
    void setSelectedClientPath(const std::filesystem::path& path,
                               bool trigger_detect,
                               bool sync_form = true);
    void setSelectedItemsDbPath(const std::filesystem::path& path,
                                Services::AssetSourceOrigin origin,
                                bool sync_form = true);
    void setSelectedItemsXmlPath(const std::filesystem::path& path,
                                 Services::AssetSourceOrigin origin,
                                 bool sync_form = true);
    void resetSelectedItemsDbOverride();
    void resetSelectedItemsXmlOverride();
    void setSelectedOtbmFlag(size_t otbm_raw_index, bool enabled);
    void refreshDraftReadiness(Services::ClientConfig::ClientConfigDraft& draft) const;

private:
    void cloneDraftsFromRegistry();
    void cancelAllAsyncJobs();
    [[nodiscard]] std::vector<Services::ClientVersionHint> buildHintSnapshot() const;
    [[nodiscard]] const Domain::ClientTemplate* findBestTemplateForDetection(
        const Services::DetailedAssetDetection& detailed,
        const std::filesystem::path& client_path) const;
    void applyTemplateFieldsToDraft(Services::ClientConfig::ClientConfigDraft& draft,
                                    const Domain::ClientTemplate& tpl,
                                    bool allow_autofill_identity,
                                    bool apply_default_files);
    void applyDetailedDetectionToDraft(Services::ClientConfig::ClientConfigDraft& draft,
                                       const Services::DetailedAssetDetection& detailed,
                                       bool fill_empty_template_fields);
    void initDraftOrigins(Services::ClientConfig::ClientConfigDraft& draft) const;
    void copyResolvedPathsToForm(const Services::ClientConfig::ClientConfigDraft& draft,
                                 const char* skip_field = nullptr);
    void setSelectedCustomVersion(uint32_t version);
    void setSelectedDatFormat(Domain::DatFormat fmt);
    void setSelectedDescription(const std::string& desc);
    void setSelectedDataDirectory(const std::string& dir, bool sync_form = true);
    void setSelectedMetadataFile(const std::string& file,
                                 Services::AssetSourceOrigin origin,
                                 bool sync_form = true);
    void setSelectedSpritesFile(const std::string& file,
                                Services::AssetSourceOrigin origin,
                                bool sync_form = true);
    void setSelectedOtbVersion(uint32_t otb_id);
    void setSelectedOtbMajor(uint32_t otb_major);
    void applyOtbmFlagsFromForm();
    void setSelectedDatSignatureHex(const std::string& hex);
    void setSelectedSprSignatureHex(const std::string& hex);
    void setSelectedTransparent(bool enabled);
    void setSelectedExtended(bool enabled);
    void setSelectedFrameDurations(bool enabled);
    void setSelectedFrameGroups(bool enabled);

    Services::ClientVersionRegistry* registry_ = nullptr;
    ChangeCallback on_change_;
    ReloadCallback on_reload_client_;
    bool is_open_ = false;
    bool reload_required_ = false;

    std::map<uint32_t, Services::ClientConfig::ClientConfigDraft> drafts_;
    std::unordered_set<uint32_t> original_indices_;
    uint32_t selected_client_index_ = 0;
    uint32_t active_loaded_index_ = 0;
    std::optional<Domain::ClientVersion> loaded_snapshot_;
    uint32_t draft_default_index_ = 0;
    uint32_t original_default_index_ = 0;
    uint32_t next_draft_index_ = 0;

    Services::ClientConfig::ClientSortColumn sort_column_ =
        Services::ClientConfig::ClientSortColumn::Name;
    bool sort_ascending_ = true;
    std::vector<uint32_t> filtered_versions_;
    std::string validation_error_;

    // Async worker
    Services::AsyncClientDetector detector_;
    uint64_t active_detection_request_id_ = 0;
    uint32_t detecting_client_index_ = 0;

    // Selected draft value-typed UI form state (zero raw pointers)
    Services::ClientConfig::ClientConfigFormState form_state_;
};

} // namespace Presentation
} // namespace MapEditor
