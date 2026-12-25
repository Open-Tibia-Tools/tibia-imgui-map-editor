#pragma once

#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "Services/ClientAssetDetector.h"
#include "Services/ClientConfig/ClientConfigDraft.h"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace MapEditor::Services::ClientConfig {

/**
 * Narrow UI-facing contract for the Client Configuration dialog views.
 * Lives in Services/ so UI/Dialogs/ClientConfiguration/* never depends on Presentation/.
 */
class IClientConfigEditorModel {
public:
    struct EditableBuffers {
        char* name = nullptr;
        size_t nameSize = 0;
        char* desc = nullptr;
        size_t descSize = 0;
        char* dataDir = nullptr;
        size_t dataDirSize = 0;
        char* clientPath = nullptr;
        size_t clientPathSize = 0;
        char* metadata = nullptr;
        size_t metadataSize = 0;
        char* sprites = nullptr;
        size_t spritesSize = 0;
        char* itemsDb = nullptr;
        size_t itemsDbSize = 0;
        char* itemsXml = nullptr;
        size_t itemsXmlSize = 0;
        char* datSig = nullptr;
        size_t datSigSize = 0;
        char* sprSig = nullptr;
        size_t sprSigSize = 0;
        int* otbId = nullptr;
        int* otbMajor = nullptr;
        bool* otbmFlags = nullptr;
        bool* transparent = nullptr;
        bool* extended = nullptr;
        bool* frameDurations = nullptr;
        bool* frameGroups = nullptr;
        bool* isDefault = nullptr;
        bool datSigValid = true;
        bool sprSigValid = true;
    };

    virtual ~IClientConfigEditorModel() = default;

    IClientConfigEditorModel(const IClientConfigEditorModel&) = delete;
    IClientConfigEditorModel& operator=(const IClientConfigEditorModel&) = delete;
    IClientConfigEditorModel(IClientConfigEditorModel&&) = delete;
    IClientConfigEditorModel& operator=(IClientConfigEditorModel&&) = delete;

    // === Dialog Lifecycle & Reload ===
    virtual void close() = 0;
    [[nodiscard]] virtual bool isOpen() const = 0;
    [[nodiscard]] virtual bool isReloadRequired() const = 0;
    virtual void requestReloadActiveClient() = 0;

    // === Templates ===
    [[nodiscard]] virtual const std::vector<Domain::ClientTemplate>& templates() const = 0;
    [[nodiscard]] virtual const Domain::ClientTemplate* findMatchingTemplate(
        const Domain::ClientVersion& cv) const = 0;

    // === Isolated Draft Access (Read-Only for UI) ===
    [[nodiscard]] virtual const ClientConfigDraft* getDraft(uint32_t index) const = 0;
    [[nodiscard]] virtual const ClientConfigDraft* getSelectedDraft() const = 0;
    [[nodiscard]] virtual size_t totalDraftCount() const = 0;
    [[nodiscard]] virtual size_t dirtyDraftCount() const = 0;

    // === Selection & Active Protection ===
    [[nodiscard]] virtual uint32_t selectedIndex() const = 0;
    [[nodiscard]] virtual bool isClientLockedActive(uint32_t index) const = 0;
    [[nodiscard]] virtual uint32_t defaultClientIndex() const = 0;
    virtual void selectClient(uint32_t index) = 0;
    virtual void setDefaultClient(uint32_t index) = 0;

    // === Draft CRUD ===
    virtual uint32_t addClient() = 0;
    virtual uint32_t duplicateClient(uint32_t from_index) = 0;
    virtual bool deleteClient(uint32_t index) = 0;
    [[nodiscard]] virtual bool isNameDuplicate(const std::string& name,
                                               uint32_t exclude_index = 0) const = 0;

    // === Persistence, Import & Export ===
    [[nodiscard]] virtual bool saveAll() = 0;
    virtual void discardChanges() = 0;
    [[nodiscard]] virtual bool hasDirty() const = 0;
    [[nodiscard]] virtual const std::string& validationError() const = 0;
    [[nodiscard]] virtual bool exportActiveProfile(const std::filesystem::path& path,
                                                   bool strip_local_paths,
                                                   std::string* out_error = nullptr) const = 0;
    [[nodiscard]] virtual bool importProfile(const std::filesystem::path& path,
                                             std::string* out_error = nullptr) = 0;

    // === Sorting & Async Detection ===
    [[nodiscard]] virtual const std::vector<uint32_t>& filteredVersions() const = 0;
    virtual void setSortSpec(ClientSortColumn column, bool ascending) = 0;
    [[nodiscard]] virtual bool isDetectingClient(uint32_t index) const = 0;

    // === Property Visual States ===
    [[nodiscard]] virtual const std::unordered_map<std::string, Domain::PropertyVisualState>&
    getStates(uint32_t index) const = 0;

    // === Selected Draft Field Mutators & Sync ===
    virtual void syncBuffersFromSelected() = 0;
    virtual void applyTemplateToSelected(const Domain::ClientTemplate& tpl) = 0;
    virtual bool applyMatchedTemplateDefaults() = 0;
    virtual void setSelectedCustomVersion(uint32_t version) = 0;
    virtual void setSelectedDataSource(Domain::ItemDataSource ds) = 0;
    virtual void setSelectedDatFormat(Domain::DatFormat fmt) = 0;
    virtual void setSelectedName(const std::string& name) = 0;
    virtual void setSelectedDescription(const std::string& desc) = 0;
    virtual void applyClientFolderAndDetect(const std::filesystem::path& folder) = 0;
    virtual void setSelectedClientPath(const std::filesystem::path& path,
                                       bool trigger_detect,
                                       bool sync_buffer = true) = 0;
    virtual void setSelectedDataDirectory(const std::string& dir, bool sync_buffer = true) = 0;
    virtual void setSelectedMetadataFile(const std::string& file,
                                         AssetSourceOrigin origin,
                                         bool sync_buffer = true) = 0;
    virtual void setSelectedSpritesFile(const std::string& file,
                                        AssetSourceOrigin origin,
                                        bool sync_buffer = true) = 0;
    virtual void setSelectedItemsDbPath(const std::filesystem::path& path,
                                        AssetSourceOrigin origin,
                                        bool sync_buffer = true) = 0;
    virtual void setSelectedItemsXmlPath(const std::filesystem::path& path,
                                         AssetSourceOrigin origin,
                                         bool sync_buffer = true) = 0;
    virtual void resetSelectedItemsDbOverride() = 0;
    virtual void resetSelectedItemsXmlOverride() = 0;
    virtual void setSelectedOtbVersion(uint32_t otb_id) = 0;
    virtual void setSelectedOtbMajor(uint32_t otb_major) = 0;
    virtual void setSelectedOtbmFlag(size_t otbm_raw_index, bool enabled) = 0;
    virtual void setSelectedDatSignatureHex(const std::string& hex) = 0;
    virtual void setSelectedSprSignatureHex(const std::string& hex) = 0;
    virtual void setSelectedTransparent(bool enabled) = 0;
    virtual void setSelectedExtended(bool enabled) = 0;
    virtual void setSelectedFrameDurations(bool enabled) = 0;
    virtual void setSelectedFrameGroups(bool enabled) = 0;

    [[nodiscard]] virtual EditableBuffers getEditableBuffers() = 0;

protected:
    IClientConfigEditorModel() = default;
};

} // namespace MapEditor::Services::ClientConfig
