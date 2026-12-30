#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "Core/Feedback/IDirtyDraftGuard.h"
#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "Services/AsyncClientDetector.h"
#include "Services/ClientConfig/ClientDraftStore.h"
#include "Services/ClientConfig/ClientFormMapper.h"
#include "Services/ClientConfig/IClientConfigEditorModel.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/StoragePaths.h"

namespace MapEditor {
namespace Core::UserFeedback {
class IFeedbackSink;
} // namespace Core::UserFeedback
namespace Presentation {

/**
 * Lean orchestrator implementing IClientConfigEditorModel for the Client
 * Configuration dialog. Delegates draft storage/validation/persistence to
 * ClientDraftStore, form synchronization/edits to ClientFormMapper, readiness
 * evaluation to ClientReadinessEvaluator, and folder scanning to
 * AsyncClientDetector.
 */
class ClientConfigurationController final
    : public Services::ClientConfig::IClientConfigEditorModel,
      public Core::UserFeedback::IDirtyDraftGuard {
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
    void clearLoadedClientContext() noexcept;
    void setFeedbackSink(Core::UserFeedback::IFeedbackSink* feedback) noexcept {
        feedback_sink_ = feedback;
    }
    void processAsync();
    void requestReloadActiveClient() override;

    // === IClientConfigEditorModel Read-Only Queries & Status ===
    [[nodiscard]] Services::ClientConfig::ClientConfigEditorStatus status() const override;
    [[nodiscard]] const std::string& validationError() const override { return validation_error_; }
    [[nodiscard]] Services::ClientConfig::ClientConfigErrorContext
    validationErrorContext() const noexcept override {
        return validation_error_context_;
    }
    [[nodiscard]] const std::vector<Domain::ClientTemplate>& templates() const override;
    [[nodiscard]] const std::vector<uint32_t>& filteredVersions() const override {
        return draft_store_.filteredVersions();
    }
    [[nodiscard]] const Services::ClientConfig::ClientConfigDraft* getDraft(
        uint32_t index) const override {
        return draft_store_.getDraft(index);
    }

    // === Sealed Form State & Value-Passing Field Commands ===
    [[nodiscard]] const Services::ClientConfig::ClientConfigFormState& formState() const override {
        return form_mapper_.formState();
    }
    void setTextField(Services::ClientConfig::ClientConfigTextField field,
                      std::string_view value,
                      bool finalize = true) override;
    void setIntField(Services::ClientConfig::ClientConfigIntField field, int value) override;
    void setBoolField(Services::ClientConfig::ClientConfigBoolField field, bool value) override;
    void setDataSource(Domain::ItemDataSource data_source) override;
    void setDatFormat(Domain::DatFormat dat_format) override;
    void setOtbmFlag(size_t otbm_raw_index, bool enabled) override;

    // === Template & Folder Detection Actions ===
    void applyTemplate(const Domain::ClientTemplate& tpl,
                       bool autofill_identity = true) override;
    void applyClientFolderAndDetect(const std::filesystem::path& folder) override;

    // === Selection, Sorting & Draft CRUD (zero live registry mutation until saveAll) ===
    void selectClient(uint32_t index) override;
    void setDefaultClient(uint32_t index) override;
    void setSortSpec(Services::ClientConfig::ClientSortColumn column, bool ascending) override;
    uint32_t addClient() override;
    uint32_t duplicateClient(uint32_t from_index) override;
    bool deleteClient(uint32_t index) override;

    // === Persistence, Import & Export (100% TOML) ===
    [[nodiscard]] bool saveAll() override;
    void discardChanges() override;
    [[nodiscard]] bool exportActiveProfile(const std::filesystem::path& path,
                                           bool strip_local_paths,
                                           std::string* out_error = nullptr) override;
    [[nodiscard]] bool importProfile(const std::filesystem::path& path,
                                     std::string* out_error = nullptr) override;

    // === Core::UserFeedback::IDirtyDraftGuard ===
    [[nodiscard]] Core::UserFeedback::DraftGuardScope guardScope() const noexcept override {
        return Core::UserFeedback::DraftGuardScope::AppWide;
    }
    [[nodiscard]] std::optional<Core::UserFeedback::DirtyDraftInfo>
    inspectDirtyDraft(std::optional<uint64_t> session_id_filter) const override;
    void saveDirtyDraft(std::optional<uint64_t> session_id_filter,
                        std::function<void(bool saved)> on_done) override;
    void discardDirtyDraft(std::optional<uint64_t> session_id_filter) override;

private:
    [[nodiscard]] Services::ClientConfig::ClientConfigDraft* selectedDraftMutable();
    [[nodiscard]] bool isClientLockedActive(uint32_t index) const noexcept {
        return index != 0u && index == active_loaded_index_;
    }
    void syncFormFromSelected();
    void cancelAllAsyncJobs();
    void triggerAsyncDetection(uint32_t client_index);

    Services::ClientVersionRegistry* registry_ = nullptr;
    Core::UserFeedback::IFeedbackSink* feedback_sink_ = nullptr;
    Services::StoragePaths storage_paths_;
    ChangeCallback on_change_;
    ReloadCallback on_reload_client_;
    bool is_open_ = false;
    bool reload_required_ = false;

    uint32_t selected_client_index_ = 0;
    uint32_t active_loaded_index_ = 0;
    std::optional<Domain::ClientVersion> loaded_snapshot_;
    std::string validation_error_;
    Services::ClientConfig::ClientConfigErrorContext validation_error_context_ =
        Services::ClientConfig::ClientConfigErrorContext::Save;

    // Cohesive value-owned collaborators
    Services::ClientConfig::ClientDraftStore draft_store_;
    Services::ClientConfig::ClientFormMapper form_mapper_;
    Services::AsyncClientDetector detector_;
    uint64_t active_detection_request_id_ = 0;
    uint32_t detecting_client_index_ = 0;
};

} // namespace Presentation
} // namespace MapEditor
