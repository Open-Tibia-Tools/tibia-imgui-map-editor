#pragma once

#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "Presentation/Dialogs/ClientConfigurationDraft.h"
#include "Services/AsyncClientDetector.h"
#include "Services/ClientAssetDetector.h"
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

class ClientConfigurationController {
public:
    using ChangeCallback = std::function<void()>;
    using ReloadCallback = std::function<void(uint32_t)>;

    ClientConfigurationController() = default;
    ~ClientConfigurationController();

    ClientConfigurationController(const ClientConfigurationController&) = delete;
    ClientConfigurationController& operator=(const ClientConfigurationController&) = delete;

    // === Public contract with Application / DialogContainer ===
    void init(Services::ClientVersionRegistry* registry,
              ChangeCallback on_change,
              ReloadCallback on_reload_client = nullptr);
    void open(uint32_t active_client_index = 0,
              const Domain::ClientVersion* loaded_snapshot = nullptr);
    void close();
    [[nodiscard]] bool isOpen() const { return is_open_; }
    void processAsync();
    [[nodiscard]] bool isReloadRequired() const { return reload_required_; }
    void requestReloadActiveClient();

    // === Registry & Template Read-Only Access ===
    [[nodiscard]] const Services::ClientVersionRegistry* registry() const { return registry_; }
    [[nodiscard]] const std::vector<Domain::ClientTemplate>& templates() const;
    [[nodiscard]] const Domain::ClientTemplate* findMatchingTemplate(
        const Domain::ClientVersion& cv) const;

    // === Isolated Draft Access ===
    [[nodiscard]] const std::map<uint32_t, ClientConfigDraft>& drafts() const { return drafts_; }
    [[nodiscard]] ClientConfigDraft* getDraft(uint32_t index);
    [[nodiscard]] const ClientConfigDraft* getDraft(uint32_t index) const;
    [[nodiscard]] ClientConfigDraft* getSelectedDraft();
    [[nodiscard]] const ClientConfigDraft* getSelectedDraft() const;
    [[nodiscard]] size_t totalDraftCount() const { return drafts_.size(); }
    [[nodiscard]] size_t dirtyDraftCount() const;

    // === Selection & Active Protection ===
    [[nodiscard]] uint32_t selectedIndex() const { return selected_client_index_; }
    [[nodiscard]] uint32_t activeLoadedIndex() const { return active_loaded_index_; }
    [[nodiscard]] bool isClientLockedActive(uint32_t index) const {
        return index != 0u && index == active_loaded_index_;
    }
    [[nodiscard]] uint32_t defaultClientIndex() const { return draft_default_index_; }
    void selectClient(uint32_t index);
    void setDefaultClient(uint32_t index);

    // === Draft CRUD (zero live registry mutation until saveAll) ===
    uint32_t addClient();
    uint32_t duplicateClient(uint32_t from_index);
    bool deleteClient(uint32_t index);
    [[nodiscard]] std::string makeUniqueName(const std::string& base_name,
                                             uint32_t exclude_index = 0) const;
    [[nodiscard]] bool isNameDuplicate(const std::string& name,
                                       uint32_t exclude_index = 0) const;

    // === Persistence, Import & Export (100% TOML) ===
    [[nodiscard]] bool validateBeforeSave();
    [[nodiscard]] bool saveAll();
    void discardChanges();
    [[nodiscard]] bool hasDirty() const;
    [[nodiscard]] const std::string& validationError() const { return validation_error_; }
    void clearValidationError() { validation_error_.clear(); }

    [[nodiscard]] bool exportActiveProfile(const std::filesystem::path& path,
                                           bool strip_local_paths,
                                           std::string* out_error = nullptr) const;
    [[nodiscard]] bool importProfile(const std::filesystem::path& path,
                                     std::string* out_error = nullptr);

    // === Sorting ===
    [[nodiscard]] const std::vector<uint32_t>& filteredVersions() const { return filtered_versions_; }
    void setSortSpec(ClientSortColumn column, bool ascending);
    void populateVersionData();

    // === Async Detection ===
    void triggerAsyncDetection(uint32_t client_index);
    [[nodiscard]] bool isDetectingClient(uint32_t index) const;

    // === Property Visual States ===
    void setPropertyState(uint32_t index, const char* name, Domain::PropertyVisualState state);
    [[nodiscard]] const std::unordered_map<std::string, Domain::PropertyVisualState>&
    getStates(uint32_t index) const;

    // === Selected Draft Field Mutators & Sync ===
    void syncBuffersFromSelected();
    void applyTemplateToSelected(const Domain::ClientTemplate& tpl);
    bool applyMatchedTemplateDefaults();
    void setSelectedCustomVersion(uint32_t version);
    void setSelectedDataSource(Domain::ItemDataSource ds);
    void setSelectedDatFormat(Domain::DatFormat fmt);
    void setSelectedName(const std::string& name);
    void setSelectedDescription(const std::string& desc);
    void applyClientFolderAndDetect(const std::filesystem::path& folder);
    void setSelectedClientPath(const std::filesystem::path& path,
                               bool trigger_detect,
                               bool sync_buffer = true);
    void setSelectedDataDirectory(const std::string& dir, bool sync_buffer = true);
    void setSelectedMetadataFile(const std::string& file,
                                 Services::AssetSourceOrigin origin,
                                 bool sync_buffer = true);
    void setSelectedSpritesFile(const std::string& file,
                                Services::AssetSourceOrigin origin,
                                bool sync_buffer = true);
    void setSelectedItemsDbPath(const std::filesystem::path& path,
                                Services::AssetSourceOrigin origin,
                                bool sync_buffer = true);
    void setSelectedItemsXmlPath(const std::filesystem::path& path,
                                 Services::AssetSourceOrigin origin,
                                 bool sync_buffer = true);
    void resetSelectedItemsDbOverride();
    void resetSelectedItemsXmlOverride();
    void setSelectedOtbVersion(uint32_t otb_id);
    void setSelectedOtbMajor(uint32_t otb_major);
    void setSelectedOtbmFlag(size_t otbm_raw_index, bool enabled);
    void setSelectedDatSignatureHex(const std::string& hex);
    void setSelectedSprSignatureHex(const std::string& hex);
    void setSelectedTransparent(bool enabled);
    void setSelectedExtended(bool enabled);
    void setSelectedFrameDurations(bool enabled);
    void setSelectedFrameGroups(bool enabled);

    void refreshDraftReadiness(ClientConfigDraft& draft) const;

    struct EditableBuffers {
        char* name; size_t nameSize;
        char* desc; size_t descSize;
        char* dataDir; size_t dataDirSize;
        char* clientPath; size_t clientPathSize;
        char* metadata; size_t metadataSize;
        char* sprites; size_t spritesSize;
        char* itemsDb; size_t itemsDbSize;
        char* itemsXml; size_t itemsXmlSize;
        char* datSig; size_t datSigSize;
        char* sprSig; size_t sprSigSize;
        int* otbId;
        int* otbMajor;
        bool* otbmFlags;
        bool* transparent;
        bool* extended;
        bool* frameDurations;
        bool* frameGroups;
        bool* isDefault;
        bool datSigValid;
        bool sprSigValid;
    };
    EditableBuffers getEditableBuffers();

private:
    void cloneDraftsFromRegistry();
    void cancelAllAsyncJobs();
    [[nodiscard]] std::vector<Services::ClientVersionHint> buildHintSnapshot() const;
    [[nodiscard]] const Domain::ClientTemplate* findBestTemplateForDetection(
        const Services::DetailedAssetDetection& detailed,
        const std::filesystem::path& client_path) const;
    void applyTemplateFieldsToDraft(ClientConfigDraft& draft,
                                    const Domain::ClientTemplate& tpl,
                                    bool allow_autofill_identity,
                                    bool apply_default_files);
    void applyDetailedDetectionToDraft(ClientConfigDraft& draft,
                                       const Services::DetailedAssetDetection& detailed,
                                       bool fill_empty_template_fields);
    void initDraftOrigins(ClientConfigDraft& draft) const;
    void copyResolvedPathsToBuffers(const ClientConfigDraft& draft,
                                    const char* skip_field = nullptr);

    Services::ClientVersionRegistry* registry_ = nullptr;
    ChangeCallback on_change_;
    ReloadCallback on_reload_client_;
    bool is_open_ = false;
    bool reload_required_ = false;

    std::map<uint32_t, ClientConfigDraft> drafts_;
    std::unordered_set<uint32_t> original_indices_;
    uint32_t selected_client_index_ = 0;
    uint32_t active_loaded_index_ = 0;
    std::optional<Domain::ClientVersion> loaded_snapshot_;
    uint32_t draft_default_index_ = 0;
    uint32_t original_default_index_ = 0;
    uint32_t next_draft_index_ = 0;

    ClientSortColumn sort_column_ = ClientSortColumn::Name;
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
