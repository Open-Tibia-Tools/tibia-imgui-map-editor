#pragma once
#include "Core/IFileDialogService.h"
#include "Domain/MapFormatProfile.h"
#include "IO/Otbm/OtbmIdConverter.h"
#include <cstdint>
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

// Re-use notification types (should match MapOperationHandler)
enum class ConversionNotificationType { Info, Success, Warning, Error };
using ConversionNotifyCallback = std::function<void(ConversionNotificationType, const std::string&)>;

/**
 * Handles map ID conversion operations (Server ID <-> Client ID).
 * Uses binary-level OTBM conversion - reads file, swaps IDs, writes back.
 */
class MapConversionHandler {
public:
    MapConversionHandler(
        MapTabManager& tab_manager,
        Services::ClientDataService* client_data,
        ConversionNotifyCallback notify_callback);
    
    void convertToServerId();
    void convertToClientId();
    void saveConvertedCopy(const Domain::MapFormatProfile& target_profile,
                           uint32_t items_major,
                           uint32_t items_minor,
                           bool remap_fluid_subtypes,
                           const IO::ZoneCodecRegistry* zone_codecs,
                           const Domain::ClientVersion* loaded_cv,
                           bool* is_loading_flag);
    
    void setClientData(Services::ClientDataService* client_data) {
        client_data_ = client_data;
        if (!client_data_) {
            file_dialog_owner_.cancelPending();
        }
    }

    void setFileDialogService(Core::IFileDialogService* service) noexcept {
        file_dialog_service_ = service;
    }

private:
    void executeConversion(
        IO::ConversionDirection direction,
        const std::string& suffix,
        const std::string& label);
    
    MapTabManager& tab_manager_;
    Services::ClientDataService* client_data_;
    ConversionNotifyCallback notify_;
    Core::IFileDialogService* file_dialog_service_ = nullptr;
    Core::ScopedFileDialogOwner file_dialog_owner_;
};

} // namespace AppLogic
} // namespace MapEditor
