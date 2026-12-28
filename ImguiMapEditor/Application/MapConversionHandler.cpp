#include "MapConversionHandler.h"
#include "MapTabManager.h"
#include "Domain/ChunkedMap.h"
#include "Domain/FormatRules.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Services/ClientDataService.h"
#include "IO/Otbm/OtbmIdConverter.h"
#include "Utils/PathUtf8.h"
#include <format>
#include <nfd.hpp>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace AppLogic {

MapConversionHandler::MapConversionHandler(
    MapTabManager& tab_manager,
    Services::ClientDataService* client_data,
    ConversionNotifyCallback notify_callback)
    : tab_manager_(tab_manager)
    , client_data_(client_data)
    , notify_(std::move(notify_callback))
{
}

void MapConversionHandler::convertToServerId() {
    executeConversion(
        IO::ConversionDirection::ClientToServer,
        "_server",
        "Server ID");
}

void MapConversionHandler::convertToClientId() {
    executeConversion(
        IO::ConversionDirection::ServerToClient,
        "_client",
        "Client ID");
}

void MapConversionHandler::executeConversion(
    IO::ConversionDirection direction,
    const std::string& suffix,
    const std::string& label)
{
    auto* session = tab_manager_.getActiveSession();
    if (!session || !session->getMap()) {
        notify_(ConversionNotificationType::Warning, "No active map to convert");
        return;
    }
    
    if (!client_data_) {
        notify_(ConversionNotificationType::Error, "Client data not loaded");
        return;
    }

    if (client_data_->getDataSource() == Domain::ItemDataSource::Protobuf) {
        notify_(ConversionNotificationType::Error,
               "Cannot convert Server ID <-> Client ID using a Protobuf "
               "(appearances.dat) client where Server ID == Client ID. "
               "Load an OTB client with items.otb to perform ID conversion.");
        return;
    }
    
    auto* map = session->getMap();
    const std::filesystem::path input_path =
        Utils::toUtf8Path(map->getFilename());
    
    if (input_path.empty()) {
        notify_(ConversionNotificationType::Error, "Map must be saved before converting");
        return;
    }
    
    // Show Save As dialog
    NFD::UniquePath outPath;
    nfdfilteritem_t filters[1] = {{"OTBM Maps", "otbm"}};
    
    const std::string default_name =
        Utils::fromUtf8Path(input_path.stem()) + suffix + ".otbm";
    
    nfdresult_t nfd_result = NFD::SaveDialog(outPath, filters, 1, nullptr, default_name.c_str());
    if (nfd_result != NFD_OKAY) {
        notify_(ConversionNotificationType::Info, "Conversion cancelled");
        return;
    }
    
    const std::filesystem::path output_path = Utils::toUtf8Path(outPath.get());

    const Domain::ServerFamily target_family =
        (direction == IO::ConversionDirection::ServerToClient)
            ? Domain::ServerFamily::Canary
            : Domain::ServerFamily::Tfs;
    IO::OtbmConvertTarget target;
    target.profile = Domain::resolveDefaultProfileForFamily(target_family);
    const Domain::EffectiveFormatRules target_rules =
        Domain::resolveFormatRules(target.profile);
    target.items_major = target_rules.default_items_major;
    target.items_minor = target_rules.default_items_minor;
    const auto zone_codecs = IO::ZoneCodecRegistry::createDefault();

    auto result = IO::OtbmIdConverter::convert(
        input_path,
        output_path,
        direction,
        &client_data_->getItemDefinitionStore(),
        &zone_codecs,
        target_rules,
        target
    );
    
    if (!result.success) {
        notify_(ConversionNotificationType::Error, "Conversion failed: " + result.error);
        return;
    }
    
    notify_(ConversionNotificationType::Success,
           std::format("Converted to {}: {} items converted, {} skipped. Saved to {}",
                       label, result.items_converted, result.items_skipped,
                       Utils::fromUtf8Path(output_path.filename())));
}

} // namespace AppLogic
} // namespace MapEditor
