#include "Presentation/Dialogs/ClientConfigurationController.h"

#include <format>
#include <utility>

#include "Core/Feedback/IFeedbackSink.h"
#include "Services/ClientConfig/ClientReadinessEvaluator.h"
#include "Services/StoragePaths.h"

namespace MapEditor {
namespace Presentation {

using Services::ClientConfig::ClientConfigBoolField;
using Services::ClientConfig::ClientConfigDraft;
using Services::ClientConfig::ClientConfigEditorStatus;
using Services::ClientConfig::ClientConfigIntField;
using Services::ClientConfig::ClientConfigTextField;
using Services::ClientConfig::ClientReadinessEvaluator;
using Services::ClientConfig::ClientSortColumn;

ClientConfigurationController::~ClientConfigurationController() {
    detector_.shutdown();
}

// === Public lifecycle contract ===

void ClientConfigurationController::init(Services::ClientVersionRegistry* registry,
                                         ChangeCallback on_change,
                                         ReloadCallback on_reload_client) {
    registry_ = registry;
    storage_paths_ = registry ? registry->getStoragePaths() : Services::StoragePaths{};
    draft_store_.setStoragePaths(storage_paths_);
    form_mapper_.setStoragePaths(storage_paths_);
    on_change_ = std::move(on_change);
    on_reload_client_ = std::move(on_reload_client);
}

void ClientConfigurationController::open(uint32_t active_client_index,
                                         const Domain::ClientVersion* loaded_snapshot) {
    is_open_ = true;
    validation_error_.clear();
    validation_error_context_ = Services::ClientConfig::ClientConfigErrorContext::Save;
    cancelAllAsyncJobs();

    active_loaded_index_ = active_client_index;
    loaded_snapshot_ = (loaded_snapshot != nullptr)
        ? std::optional<Domain::ClientVersion>(*loaded_snapshot)
        : std::nullopt;

    draft_store_.cloneFromRegistry(registry_);

    reload_required_ = false;
    if (active_loaded_index_ != 0u && loaded_snapshot_.has_value()) {
        if (const auto* d = draft_store_.getDraft(active_loaded_index_)) {
            reload_required_ = ClientReadinessEvaluator::hasRuntimeRelevantChanges(
                d->client, *loaded_snapshot_);
        }
    }

    if (active_loaded_index_ != 0u && draft_store_.contains(active_loaded_index_)) {
        selected_client_index_ = active_loaded_index_;
    } else if (draft_store_.defaultIndex() != 0u &&
               draft_store_.contains(draft_store_.defaultIndex())) {
        selected_client_index_ = draft_store_.defaultIndex();
    } else {
        selected_client_index_ = draft_store_.firstIndex();
    }

    syncFormFromSelected();
}

void ClientConfigurationController::close() {
    is_open_ = false;
    cancelAllAsyncJobs();
}

void ClientConfigurationController::clearLoadedClientContext() noexcept {
    active_loaded_index_ = 0;
    loaded_snapshot_.reset();
    reload_required_ = false;
}

void ClientConfigurationController::processAsync() {
    if (auto completed = detector_.process()) {
        if (completed->request_id == active_detection_request_id_) {
            const uint32_t target_idx = completed->target_client_index;
            if (auto* draft = draft_store_.findDraftMutable(target_idx)) {
                form_mapper_.applyDetailedDetectionToDraft(
                    *draft,
                    completed->result,
                    draft_store_,
                    templates(),
                    draft->client.getVersion() == 0u,
                    isClientLockedActive(target_idx));
                if (target_idx == selected_client_index_) {
                    syncFormFromSelected();
                }
                draft_store_.rebuildFilteredVersions();
            }
            detecting_client_index_ = 0;
            active_detection_request_id_ = 0;
        }
    }
}

void ClientConfigurationController::requestReloadActiveClient() {
    if (!on_reload_client_) return;
    const uint32_t target =
        (active_loaded_index_ != 0u) ? active_loaded_index_ : selected_client_index_;
    if (target == 0u) return;
    on_reload_client_(target);
}

// === Read-Only Queries & Status ===

ClientConfigEditorStatus ClientConfigurationController::status() const {
    const auto* selected = draft_store_.getDraft(selected_client_index_);
    return ClientConfigEditorStatus{
        .is_open = is_open_,
        .reload_required = reload_required_,
        .has_dirty = draft_store_.hasDirty(),
        .dat_sig_valid = selected ? selected->dat_sig_valid : true,
        .spr_sig_valid = selected ? selected->spr_sig_valid : true,
        .total_draft_count = draft_store_.size(),
        .dirty_draft_count = draft_store_.dirtyDraftCount(),
        .selected_index = selected_client_index_,
        .default_index = draft_store_.defaultIndex(),
        .active_loaded_index = active_loaded_index_,
        .detecting_index = detector_.isBusy() ? detecting_client_index_ : 0u,
    };
}

const std::vector<Domain::ClientTemplate>& ClientConfigurationController::templates() const {
    static const std::vector<Domain::ClientTemplate> kEmpty;
    return registry_ ? registry_->getTemplates() : kEmpty;
}

// === Value-Passing Field Commands ===

void ClientConfigurationController::setTextField(ClientConfigTextField field,
                                                 std::string_view value,
                                                 bool finalize) {
    auto* draft = selectedDraftMutable();
    if (!draft) return;
    const auto outcome = form_mapper_.applyTextField(
        *draft,
        field,
        value,
        finalize,
        isClientLockedActive(selected_client_index_),
        draft_store_.defaultIndex());
    if (outcome.needs_list_refresh) {
        draft_store_.rebuildFilteredVersions();
    }
}

void ClientConfigurationController::setIntField(ClientConfigIntField field, int value) {
    auto* draft = selectedDraftMutable();
    if (!draft) return;
    const auto outcome = form_mapper_.applyIntField(*draft, field, value, draft_store_.defaultIndex());
    if (outcome.needs_list_refresh) {
        draft_store_.rebuildFilteredVersions();
    }
}

void ClientConfigurationController::setBoolField(ClientConfigBoolField field, bool value) {
    if (field == ClientConfigBoolField::IsDefault) {
        setDefaultClient(value ? selected_client_index_ : 0u);
        return;
    }
    if (auto* draft = selectedDraftMutable()) {
        form_mapper_.applyBoolField(*draft, field, value);
    }
}

void ClientConfigurationController::setDataSource(Domain::ItemDataSource data_source) {
    auto* draft = selectedDraftMutable();
    if (!draft) return;
    form_mapper_.applyDataSource(*draft, data_source, draft_store_.defaultIndex());
    draft_store_.rebuildFilteredVersions();
}

void ClientConfigurationController::setDatFormat(Domain::DatFormat dat_format) {
    if (auto* draft = selectedDraftMutable()) {
        form_mapper_.applyDatFormat(*draft, dat_format);
    }
}

void ClientConfigurationController::setOtbmFlag(size_t otbm_raw_index, bool enabled) {
    if (auto* draft = selectedDraftMutable()) {
        form_mapper_.applyOtbmFlag(*draft, otbm_raw_index, enabled);
    }
}

// === Template & Folder Detection Actions ===

void ClientConfigurationController::applyTemplate(const Domain::ClientTemplate& tpl,
                                                  bool autofill_identity) {
    auto* draft = selectedDraftMutable();
    if (!draft) return;
    form_mapper_.applyTemplateToDraft(
        *draft,
        tpl,
        draft_store_,
        {.allow_autofill_identity = autofill_identity,
         .apply_default_files = true,
         .locked_active = isClientLockedActive(selected_client_index_)});
    ClientReadinessEvaluator::refreshDraftReadiness(
        *draft, storage_paths_.getBundledDataDir());
    syncFormFromSelected();
    draft_store_.rebuildFilteredVersions();
}

void ClientConfigurationController::applyClientFolderAndDetect(
    const std::filesystem::path& folder) {
    auto* draft = selectedDraftMutable();
    if (!draft) return;
    form_mapper_.applyClientFolder(*draft, folder);
    draft_store_.rebuildFilteredVersions();
    if (!draft->client.getClientPath().empty()) {
        triggerAsyncDetection(selected_client_index_);
    }
}

// === Selection, Sorting & Draft CRUD ===

void ClientConfigurationController::selectClient(uint32_t index) {
    if (index == selected_client_index_) return;
    if (index != 0u && !draft_store_.contains(index)) return;
    selected_client_index_ = index;
    syncFormFromSelected();
}

void ClientConfigurationController::setDefaultClient(uint32_t index) {
    if (!draft_store_.setDefaultClient(index)) return;
    form_mapper_.syncDefaultFlag(selected_client_index_ != 0u &&
                                 draft_store_.defaultIndex() == selected_client_index_);
}

void ClientConfigurationController::setSortSpec(ClientSortColumn column, bool ascending) {
    draft_store_.setSortSpec(column, ascending);
}

uint32_t ClientConfigurationController::addClient() {
    const uint32_t new_index = draft_store_.addDraft();
    selectClient(new_index);
    return new_index;
}

uint32_t ClientConfigurationController::duplicateClient(uint32_t from_index) {
    const uint32_t new_index = draft_store_.duplicateDraft(from_index);
    if (new_index != 0u) {
        selectClient(new_index);
    }
    return new_index;
}

bool ClientConfigurationController::deleteClient(uint32_t index) {
    if (index == 0u || isClientLockedActive(index)) return false;
    if (!draft_store_.deleteDraft(index)) return false;

    if (detecting_client_index_ == index) {
        cancelAllAsyncJobs();
    }
    if (selected_client_index_ == index) {
        const auto& filtered = draft_store_.filteredVersions();
        selected_client_index_ = filtered.empty() ? 0u : filtered.front();
        syncFormFromSelected();
    }
    return true;
}

// === Persistence, Import & Export ===

bool ClientConfigurationController::saveAll() {
    validation_error_.clear();
    validation_error_context_ = Services::ClientConfig::ClientConfigErrorContext::Save;
    if (!registry_) {
        validation_error_ = "Client registry is unavailable.";
        return false;
    }
    if (!draft_store_.commitToRegistry(*registry_, validation_error_)) {
        return false;
    }

    if (active_loaded_index_ != 0u && loaded_snapshot_.has_value()) {
        if (const auto* d = draft_store_.getDraft(active_loaded_index_)) {
            reload_required_ = ClientReadinessEvaluator::hasRuntimeRelevantChanges(
                d->client, *loaded_snapshot_);
        }
    }

    syncFormFromSelected();
    if (on_change_) on_change_();
    return true;
}

void ClientConfigurationController::discardChanges() {
    cancelAllAsyncJobs();
    validation_error_.clear();
    validation_error_context_ = Services::ClientConfig::ClientConfigErrorContext::Save;
    draft_store_.cloneFromRegistry(registry_);

    if (selected_client_index_ != 0u && !draft_store_.contains(selected_client_index_)) {
        selected_client_index_ = 0u;
    }
    if (selected_client_index_ == 0u) {
        if (draft_store_.defaultIndex() != 0u &&
            draft_store_.contains(draft_store_.defaultIndex())) {
            selected_client_index_ = draft_store_.defaultIndex();
        } else {
            selected_client_index_ = draft_store_.firstIndex();
        }
    }
    syncFormFromSelected();
}

bool ClientConfigurationController::exportActiveProfile(const std::filesystem::path& path,
                                                        bool strip_local_paths,
                                                        std::string* out_error) {
    validation_error_context_ = Services::ClientConfig::ClientConfigErrorContext::Export;
    std::string err;
    if (!draft_store_.exportProfile(selected_client_index_, path, strip_local_paths, &err)) {
        validation_error_ = err;
        if (out_error) *out_error = validation_error_;
        return false;
    }
    validation_error_.clear();
    return true;
}

bool ClientConfigurationController::importProfile(const std::filesystem::path& path,
                                                  std::string* out_error) {
    validation_error_context_ = Services::ClientConfig::ClientConfigErrorContext::Import;
    std::string err;
    const auto new_index = draft_store_.importProfile(path, err);
    if (!new_index.has_value()) {
        validation_error_ = err;
        if (out_error) *out_error = validation_error_;
        return false;
    }
    validation_error_.clear();
    selectClient(*new_index);
    return true;
}

// === Core::UserFeedback::IDirtyDraftGuard ===

std::optional<Core::UserFeedback::DirtyDraftInfo>
ClientConfigurationController::inspectDirtyDraft(
    std::optional<uint64_t> /*session_id_filter*/) const {
    if (!is_open_ || !draft_store_.hasDirty()) {
        return std::nullopt;
    }
    const size_t dirty_count = draft_store_.dirtyDraftCount();
    return Core::UserFeedback::DirtyDraftInfo{
        .display_name = "Client Configuration",
        .detail_line = dirty_count > 0u
            ? std::format("{} unsaved client profile change(s).", dirty_count)
            : std::string("Unsaved client configuration changes."),
        .save_label = "Save",
    };
}

void ClientConfigurationController::saveDirtyDraft(
    std::optional<uint64_t> /*session_id_filter*/,
    std::function<void(bool saved)> on_done) {
    const bool ok = saveAll();
    if (ok) {
        close();
    } else if (feedback_sink_) {
        const std::string err = validation_error_.empty()
            ? std::string("Failed to save Client Configuration due to validation errors.")
            : validation_error_;
        feedback_sink_->postAlert({
            .severity = Core::UserFeedback::Severity::Error,
            .priority = Core::UserFeedback::ModalPriority::Front,
            .title = "Client Configuration Validation Error",
            .summary = err,
            .source = "ClientConfig",
        });
    }
    if (on_done) {
        on_done(ok);
    }
}

void ClientConfigurationController::discardDirtyDraft(
    std::optional<uint64_t> /*session_id_filter*/) {
    discardChanges();
    close();
}

// === Private Helpers ===

ClientConfigDraft* ClientConfigurationController::selectedDraftMutable() {
    return draft_store_.findDraftMutable(selected_client_index_);
}

void ClientConfigurationController::syncFormFromSelected() {
    form_mapper_.syncFromDraft(draft_store_.getDraft(selected_client_index_),
                               draft_store_.defaultIndex());
}

void ClientConfigurationController::cancelAllAsyncJobs() {
    detector_.cancel();
    active_detection_request_id_ = 0;
    detecting_client_index_ = 0;
}

void ClientConfigurationController::triggerAsyncDetection(uint32_t client_index) {
    const auto* draft = draft_store_.getDraft(client_index);
    if (!draft) return;

    Services::AsyncDetectionRequest req{
        draft->client.getClientPath(),
        draft->client.getMetadataFile(),
        draft->client.getSpritesFile(),
        draft_store_.buildHintSnapshot(templates()),
        storage_paths_.getBundledDataDir(),
        client_index};
    detecting_client_index_ = client_index;
    active_detection_request_id_ = detector_.submit(std::move(req));
}

} // namespace Presentation
} // namespace MapEditor
