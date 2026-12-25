#pragma once

#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "Presentation/Dialogs/ClientConfigurationDraft.h"
#include "Services/AsyncClientDetector.h"
#include "Services/ClientAssetDetector.h"
#include "Services/ClientConfig/IClientConfigEditorModel.h"
#include "Services/ClientVersionRegistry.h"
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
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
    [[nodiscard]] bool isOpen() const override { return is_open_; }
    void processAsync();
    [[nodiscard]] bool isReloadRequired() const override { return reload_required_; }
    void requestReloadActiveClient() override;

    // === Registry & Template Read-Only Access ===
    [[nodiscard]] const Services::ClientVersionRegistry* registry() const { return registry_; }
    [[nodiscard]] const std::vector<Domain::ClientTemplate>& templates() const override;
    [[nodiscard]] const Domain::ClientTemplate* findMatchingTemplate(
        const Domain::ClientVersion& cv) const override;

    // === Isolated Draft Access ===
    [[nodiscard]] const std::map<uint32_t, Services::ClientConfig::ClientConfigDraft>& drafts() const {
        return drafts_;
    }
    [[nodiscard]] Services::ClientConfig::ClientConfigDraft* getDraft(uint32_t index);
    [[nodiscard]] const Services::ClientConfig::ClientConfigDraft* getDraft(uint32_t index) const override;
    [[nodiscard]] Services::ClientConfig::ClientConfigDraft* getSelectedDraft();
    [[nodiscard]] const Services::ClientConfig::ClientConfigDraft* getSelectedDraft() const override;
    [[nodiscard]] size_t totalDraftCount() const override { return drafts_.size(); }
    [[nodiscard]] size_t dirtyDraftCount() const override;

    // === Selection & Active Protection ===
    [[nodiscard]] uint32_t selectedIndex() const override { return selected_client_index_; }
    [[nodiscard]] uint32_t activeLoadedIndex() const { return active_loaded_index_; }
    [[nodiscard]] bool isClientLockedActive(uint32_t index) const override {
        return index != 0u && index == active_loaded_index_;
    }
    [[nodiscard]] uint32_t defaultClientIndex() const override { return draft_default_index_; }
    void selectClient(uint32_t index) override;
    void setDefaultClient(uint32_t index) override;

    // === Draft CRUD (zero live registry mutation until saveAll) ===
    uint32_t addClient() override;
    uint32_t duplicateClient(uint32_t from_index) override;
    bool deleteClient(uint32_t index) override;
    [[nodiscard]] std::string makeUniqueName(const std::string& base_name,
                                             uint32_t exclude_index = 0) const;
    [[nodiscard]] bool isNameDuplicate(const std::string& name,
                                       uint32_t exclude_index = 0) const override;

    // === Persistence, Import & Export (100% TOML) ===
    [[nodiscard]] bool validateBeforeSave();
    [[nodiscard]] bool saveAll() override;
    void discardChanges() override;
    [[nodiscard]] bool hasDirty() const override;
    [[nodiscard]] const std::string& validationError() const override { return validation_error_; }
    void clearValidationError() { validation_error_.clear(); }

    [[nodiscard]] bool exportActiveProfile(const std::filesystem::path& path,
                                           bool strip_local_paths,
                                           std::string* out_error = nullptr) const override;
    [[nodiscard]] bool importProfile(const std::filesystem::path& path,
                                     std::string* out_error = nullptr) override;

    // === Sorting ===
    [[nodiscard]] const std::vector<uint32_t>& filteredVersions() const override {
        return filtered_versions_;
    }
    void setSortSpec(Services::ClientConfig::ClientSortColumn column, bool ascending) override;
    void populateVersionData();

    // === Async Detection ===
    void triggerAsyncDetection(uint32_t client_index);
    [[nodiscard]] bool isDetectingClient(uint32_t index) const override;

    // === Property Visual States ===
    void setPropertyState(uint32_t index, const char* name, Domain::PropertyVisualState state);
    [[nodiscard]] const std::unordered_map<std::string, Domain::PropertyVisualState>&
    getStates(uint32_t index) const override;

    // === Selected Draft Field Mutators & Sync ===
    void syncBuffersFromSelected() override;
    void applyTemplateToSelected(const Domain::ClientTemplate& tpl) override;
    bool applyMatchedTemplateDefaults() override;
    void setSelectedCustomVersion(uint32_t version) override;
    void setSelectedDataSource(Domain::ItemDataSource ds) override;
    void setSelectedDatFormat(Domain::DatFormat fmt) override;
    void setSelectedName(const std::string& name) override;
    void setSelectedDescription(const std::string& desc) override;
    void applyClientFolderAndDetect(const std::filesystem::path& folder) override;
    void setSelectedClientPath(const std::filesystem::path& path,
                               bool trigger_detect,
                               bool sync_buffer = true) override;
    void setSelectedDataDirectory(const std::string& dir, bool sync_buffer = true) override;
    void setSelectedMetadataFile(const std::string& file,
                                 Services::AssetSourceOrigin origin,
                                 bool sync_buffer = true) override;
    void setSelectedSpritesFile(const std::string& file,
                                Services::AssetSourceOrigin origin,
                                bool sync_buffer = true) override;
    void setSelectedItemsDbPath(const std::filesystem::path& path,
                                Services::AssetSourceOrigin origin,
                                bool sync_buffer = true) override;
    void setSelectedItemsXmlPath(const std::filesystem::path& path,
                                 Services::AssetSourceOrigin origin,
                                 bool sync_buffer = true) override;
    void resetSelectedItemsDbOverride() override;
    void resetSelectedItemsXmlOverride() override;
    void setSelectedOtbVersion(uint32_t otb_id) override;
    void setSelectedOtbMajor(uint32_t otb_major) override;
    void setSelectedOtbmFlag(size_t otbm_raw_index, bool enabled) override;
    void setSelectedDatSignatureHex(const std::string& hex) override;
    void setSelectedSprSignatureHex(const std::string& hex) override;
    void setSelectedTransparent(bool enabled) override;
    void setSelectedExtended(bool enabled) override;
    void setSelectedFrameDurations(bool enabled) override;
    void setSelectedFrameGroups(bool enabled) override;

    void refreshDraftReadiness(Services::ClientConfig::ClientConfigDraft& draft) const;

    [[nodiscard]] EditableBuffers getEditableBuffers() override;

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
    void copyResolvedPathsToBuffers(const Services::ClientConfig::ClientConfigDraft& draft,
                                    const char* skip_field = nullptr);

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

    // Selected draft UI edit buffers
    char name_buf_[128] = {};
    char desc_buf_[256] = {};
    char data_dir_buf_[512] = {};
    char client_path_buf_[512] = {};
    char metadata_buf_[512] = {};
    char sprites_buf_[512] = {};
    char items_db_buf_[512] = {};
    char items_xml_buf_[512] = {};
    char dat_sig_buf_[16] = {};
    char spr_sig_buf_[16] = {};
    int otb_id_int_ = 0;
    int otb_major_int_ = 0;
    std::array<bool, 5> otbm_flags_{};
    bool transparent_bool_ = false;
    bool extended_bool_ = false;
    bool frame_durations_bool_ = false;
    bool frame_groups_bool_ = false;
    bool is_default_bool_ = false;
    bool dat_sig_valid_ = true;
    bool spr_sig_valid_ = true;
};

} // namespace Presentation
} // namespace MapEditor
