#pragma once

#include "Core/IFileDialogService.h"
#include <cstdint>
#include <string>

namespace MapEditor {
namespace Services::ClientConfig {
class IClientConfigEditorModel;
struct ClientConfigDraft;
} // namespace Services::ClientConfig

namespace UI {

class ClientAssetPathsSection {
public:
    void setFileDialogService(Core::IFileDialogService* service) noexcept {
        file_dialog_service_ = service;
    }

    void cancelPendingFileDialogs() noexcept {
        file_dialog_owner_.cancelPending();
    }

    void render(Services::ClientConfig::IClientConfigEditorModel& model,
                const Services::ClientConfig::ClientConfigDraft& draft);

private:
    struct PathScratchBuffers {
        std::string client_path;
        std::string metadata_file;
        std::string sprites_file;
        std::string items_db;
        std::string items_xml;
        std::string data_dir;
    };

    void renderClientFolderRow(Services::ClientConfig::IClientConfigEditorModel& model,
                               const Services::ClientConfig::ClientConfigDraft& draft,
                               uint32_t target_client_index);
    void renderCoreAssetRows(Services::ClientConfig::IClientConfigEditorModel& model,
                             const Services::ClientConfig::ClientConfigDraft& draft,
                             uint32_t target_client_index);
    void renderItemsAndDataRows(Services::ClientConfig::IClientConfigEditorModel& model,
                                const Services::ClientConfig::ClientConfigDraft& draft,
                                uint32_t target_client_index);

    PathScratchBuffers scratch_;
    Core::IFileDialogService* file_dialog_service_ = nullptr;
    Core::ScopedFileDialogOwner file_dialog_owner_;
    uint32_t last_selected_client_index_ = 0;
};

} // namespace UI
} // namespace MapEditor
