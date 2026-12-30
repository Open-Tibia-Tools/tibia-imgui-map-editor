#pragma once
#include "Application/EditorSession.h"
#include "Core/Feedback/IFeedbackSink.h"
#include "Core/Feedback/IOperationRunner.h"
#include "Core/IFileDialogService.h"
#include "Domain/MapFormatProfile.h"
#include "IO/Otbm/OtbmIdConverter.h"
#include "Services/StoragePaths.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace MapEditor {

namespace Domain {
    class ChunkedMap;
    class ClientVersion;
}

namespace IO {
    class ZoneCodecRegistry;
}

namespace Services {
    class ClientDataService;
}

namespace AppLogic {

// Forward declaration
class MapTabManager;

/**
 * Handles map ID conversion operations (Server ID <-> Client ID).
 * Uses binary-level OTBM conversion - reads file, swaps IDs, writes back.
 */
class MapConversionHandler {
public:
    MapConversionHandler(
        MapTabManager& tab_manager,
        Services::ClientDataService* client_data,
        Core::UserFeedback::IOperationRunner& operation_runner);
    
    void convertToServerId();
    void convertToClientId();
    void saveConvertedCopy(const Domain::MapFormatProfile& target_profile,
                           uint32_t items_major,
                           uint32_t items_minor,
                           bool remap_fluid_subtypes,
                           const IO::ZoneCodecRegistry* zone_codecs,
                           const Domain::ClientVersion* loaded_cv);
    void saveConvertedCopy(
        EditorSession::SessionID target_session_id,
        const Domain::MapFormatProfile& target_profile,
        uint32_t items_major,
        uint32_t items_minor,
        bool remap_fluid_subtypes,
        const IO::ZoneCodecRegistry* zone_codecs,
        const Domain::ClientVersion* loaded_cv,
        std::function<void(bool accepted)> on_dialog_resolved = nullptr);
    
    void setClientData(Services::ClientDataService* client_data) {
        client_data_ = client_data;
        if (!client_data_) {
            file_dialog_owner_.cancelPending();
            feedback_owner_.cancelPending();
        }
    }

    void setFileDialogService(Core::IFileDialogService* service) noexcept {
        file_dialog_service_ = service;
    }

    void setFeedbackSink(Core::UserFeedback::IFeedbackSink* sink) noexcept {
        feedback_sink_ = sink;
    }

    void setStoragePaths(Services::StoragePaths storage_paths) noexcept {
        storage_paths_ = storage_paths;
    }

    using SaveSessionAsyncCallback =
        std::function<void(EditorSession::SessionID, std::function<void(bool)>)>;
    void setSaveSessionAsyncCallback(SaveSessionAsyncCallback cb) {
        save_session_async_ = std::move(cb);
    }

    void cancelPendingDialogs() noexcept {
        file_dialog_owner_.cancelPending();
        feedback_owner_.cancelPending();
    }

private:
    void executeConversion(
        IO::ConversionDirection direction,
        const std::string& suffix,
        const std::string& label);
    void promptAndRunConversion(
        IO::ConversionDirection direction,
        const std::string& suffix,
        const std::string& label,
        const std::filesystem::path& input_path);
    
    MapTabManager& tab_manager_;
    Services::ClientDataService* client_data_;
    Core::UserFeedback::IOperationRunner& operation_runner_;
    Services::StoragePaths storage_paths_;
    Core::UserFeedback::IFeedbackSink* feedback_sink_ = nullptr;
    Core::IFileDialogService* file_dialog_service_ = nullptr;
    SaveSessionAsyncCallback save_session_async_;
    Core::ScopedFileDialogOwner file_dialog_owner_;
    Core::UserFeedback::ScopedFeedbackOwner feedback_owner_;
};

} // namespace AppLogic
} // namespace MapEditor
