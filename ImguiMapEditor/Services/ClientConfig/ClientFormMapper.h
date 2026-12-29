#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string_view>

#include "Domain/ClientVersionTypes.h"
#include "Services/ClientAssetDetector.h"
#include "Services/ClientConfig/ClientConfigDraft.h"
#include "Services/StoragePaths.h"

namespace MapEditor::Services::ClientConfig {

class ClientDraftStore;

/**
 * Owns the sealed UI form state for the currently selected client draft,
 * synchronizes form state from a draft, and applies typed field edits
 * (including per-draft hex signature validation and dirty state tracking).
 */
class ClientFormMapper {
public:
    struct EditOutcome {
        bool needs_list_refresh = false;
    };

    ClientFormMapper() noexcept = default;
    explicit ClientFormMapper(StoragePaths storage_paths) noexcept
        : storage_paths_(storage_paths) {}

    void setStoragePaths(StoragePaths storage_paths) noexcept {
        storage_paths_ = storage_paths;
    }

    // === Form State Access & Synchronization ===
    [[nodiscard]] const ClientConfigFormState& formState() const { return form_state_; }
    void syncFromDraft(const ClientConfigDraft* draft, uint32_t default_index);
    void syncDefaultFlag(bool is_default) { form_state_.is_default = is_default; }
    void copyResolvedPathsToForm(const ClientConfigDraft& draft, std::string_view skip_field = {});

    // === Hex Signature Parsing ===
    [[nodiscard]] static bool parseHexSignature(std::string_view raw, uint32_t& out_val);

    // === Typed Value-Passing Draft Edits ===
    EditOutcome applyTextField(ClientConfigDraft& draft,
                               ClientConfigTextField field,
                               std::string_view value,
                               bool finalize,
                               bool locked_active,
                               uint32_t default_index);

    EditOutcome applyIntField(ClientConfigDraft& draft,
                              ClientConfigIntField field,
                              int value,
                              uint32_t default_index);

    void applyBoolField(ClientConfigDraft& draft, ClientConfigBoolField field, bool value);
    void applyDataSource(ClientConfigDraft& draft,
                         Domain::ItemDataSource data_source,
                         uint32_t default_index);
    void applyDatFormat(ClientConfigDraft& draft, Domain::DatFormat dat_format);
    void applyOtbmFlag(ClientConfigDraft& draft, size_t otbm_raw_index, bool enabled);
    void applyClientFolder(ClientConfigDraft& draft, const std::filesystem::path& folder);

    struct TemplateApplyOptions {
        bool allow_autofill_identity = false;
        bool apply_default_files = false;
        bool locked_active = false;
    };

    // === Template & Detection Application ===
    void applyTemplateToDraft(ClientConfigDraft& draft,
                              const Domain::ClientTemplate& tpl,
                              const ClientDraftStore& store,
                              const TemplateApplyOptions& opts);

    void applyDetailedDetectionToDraft(ClientConfigDraft& draft,
                                       const DetailedAssetDetection& detailed,
                                       const ClientDraftStore& store,
                                       std::span<const Domain::ClientTemplate> templates,
                                       bool fill_empty_template_fields,
                                       bool locked_active);

private:
    void setClientPath(ClientConfigDraft& draft,
                       const std::filesystem::path& path,
                       bool sync_form);
    void setDataDirectory(ClientConfigDraft& draft, std::string_view dir, bool sync_form);
    void setMetadataFile(ClientConfigDraft& draft,
                         std::string_view file,
                         AssetSourceOrigin origin,
                         bool sync_form);
    void setSpritesFile(ClientConfigDraft& draft,
                        std::string_view file,
                        AssetSourceOrigin origin,
                        bool sync_form);
    void setItemsDbPath(ClientConfigDraft& draft,
                        const std::filesystem::path& path,
                        AssetSourceOrigin origin,
                        bool sync_form);
    void setItemsXmlPath(ClientConfigDraft& draft,
                         const std::filesystem::path& path,
                         AssetSourceOrigin origin,
                         bool sync_form);
    void resetItemsDbOverride(ClientConfigDraft& draft, uint32_t default_index);
    void resetItemsXmlOverride(ClientConfigDraft& draft, uint32_t default_index);
    void setDatSignatureHex(ClientConfigDraft& draft, std::string_view hex);
    void setSprSignatureHex(ClientConfigDraft& draft, std::string_view hex);

    StoragePaths storage_paths_;
    ClientConfigFormState form_state_;
};

} // namespace MapEditor::Services::ClientConfig
