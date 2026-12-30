#pragma once

#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "Services/ClientConfig/ClientConfigDraft.h"
#include "Utils/AsciiStringUtils.h"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::Services::ClientConfig {

enum class ClientConfigErrorContext : uint8_t {
    Save = 0,
    Import = 1,
    Export = 2,
};

[[nodiscard]] constexpr std::string_view clientConfigErrorTitle(
    ClientConfigErrorContext ctx) noexcept {
    switch (ctx) {
    case ClientConfigErrorContext::Import: return "Cannot Import Configuration";
    case ClientConfigErrorContext::Export: return "Cannot Export Configuration";
    case ClientConfigErrorContext::Save:
    default: return "Cannot Save Configuration";
    }
}

/**
 * Narrow, cohesive UI-facing contract for the Client Configuration dialog views.
 * Lives in Services/ so UI/Dialogs/ClientConfiguration/* never depends on Presentation/.
 */
class IClientConfigEditorModel {
public:
    virtual ~IClientConfigEditorModel() = default;

    IClientConfigEditorModel(const IClientConfigEditorModel&) = delete;
    IClientConfigEditorModel& operator=(const IClientConfigEditorModel&) = delete;
    IClientConfigEditorModel(IClientConfigEditorModel&&) = delete;
    IClientConfigEditorModel& operator=(IClientConfigEditorModel&&) = delete;

    // === Read-Only Queries & Status ===
    [[nodiscard]] virtual ClientConfigEditorStatus status() const = 0;
    [[nodiscard]] virtual const std::string& validationError() const = 0;
    [[nodiscard]] virtual ClientConfigErrorContext validationErrorContext() const noexcept {
        return ClientConfigErrorContext::Save;
    }
    [[nodiscard]] virtual const std::vector<Domain::ClientTemplate>& templates() const = 0;
    [[nodiscard]] virtual const std::vector<uint32_t>& filteredVersions() const = 0;
    [[nodiscard]] virtual const ClientConfigDraft* getDraft(uint32_t index) const = 0;

    // === Sealed Form State & Value-Passing Field Commands ===
    [[nodiscard]] virtual const ClientConfigFormState& formState() const = 0;
    virtual void setTextField(ClientConfigTextField field,
                              std::string_view value,
                              bool finalize = true) = 0;
    virtual void setIntField(ClientConfigIntField field, int value) = 0;
    virtual void setBoolField(ClientConfigBoolField field, bool value) = 0;
    virtual void setDataSource(Domain::ItemDataSource data_source) = 0;
    virtual void setDatFormat(Domain::DatFormat dat_format) = 0;
    virtual void setOtbmFlag(size_t otbm_raw_index, bool enabled) = 0;

    // === Template & Folder Detection Actions ===
    virtual void applyTemplate(const Domain::ClientTemplate& tpl,
                               bool autofill_identity = true) = 0;
    virtual void applyClientFolderAndDetect(const std::filesystem::path& folder) = 0;

    // === Selection, Sorting & Draft CRUD ===
    virtual void selectClient(uint32_t index) = 0;
    virtual void setDefaultClient(uint32_t index) = 0;
    virtual void setSortSpec(ClientSortColumn column, bool ascending) = 0;
    virtual uint32_t addClient() = 0;
    virtual uint32_t duplicateClient(uint32_t from_index) = 0;
    virtual bool deleteClient(uint32_t index) = 0;

    // === Lifecycle, Persistence & Profile I/O ===
    [[nodiscard]] virtual bool saveAll() = 0;
    virtual void discardChanges() = 0;
    virtual void close() = 0;
    virtual void requestReloadActiveClient() = 0;
    [[nodiscard]] virtual bool exportActiveProfile(const std::filesystem::path& path,
                                                   bool strip_local_paths,
                                                   std::string* out_error = nullptr) = 0;
    [[nodiscard]] virtual bool importProfile(const std::filesystem::path& path,
                                             std::string* out_error = nullptr) = 0;

    // === Non-Virtual Convenience Helpers ===
    [[nodiscard]] const ClientConfigDraft* getSelectedDraft() const {
        return getDraft(status().selected_index);
    }

    [[nodiscard]] const Domain::ClientTemplate* findMatchingTemplate(
        const Domain::ClientVersion& cv) const {
        return findMatchingClientTemplate(cv, templates());
    }

    [[nodiscard]] bool isNameDuplicate(std::string_view name,
                                       uint32_t exclude_index = 0) const {
        const std::string_view trimmed = Utils::trimAsciiWhitespace(name);
        if (trimmed.empty()) return false;
        for (uint32_t idx : filteredVersions()) {
            if (idx == exclude_index) continue;
            if (const auto* draft = getDraft(idx)) {
                if (Utils::trimAsciiWhitespace(draft->client.getName()) == trimmed) {
                    return true;
                }
            }
        }
        return false;
    }

protected:
    IClientConfigEditorModel() = default;
};

} // namespace MapEditor::Services::ClientConfig
