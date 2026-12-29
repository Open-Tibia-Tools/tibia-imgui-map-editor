#include "MapConversionHandler.h"
#include "MapTabManager.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/FormatRules.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Services/ClientDataService.h"
#include "Services/Map/MapSavingService.h"
#include "IO/Otbm/OtbmIdConverter.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include "Utils/ScopedFlag.h"
#include <format>
#include <spdlog/spdlog.h>
#include <utility>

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
    
    if (!file_dialog_service_) {
        notify_(ConversionNotificationType::Error, "File dialog service unavailable");
        return;
    }

    const std::string default_name =
        Utils::fromUtf8Path(input_path.stem()) + suffix + ".otbm";

    Core::SaveFileDialogOptions opts;
    opts.filters = {{"OTBM Maps", "otbm"}};
    opts.default_directory = input_path.parent_path();
    opts.default_filename = default_name;

    file_dialog_service_->showSaveFileDialog(
        opts, file_dialog_owner_.token(),
        [this, direction, label, input_path](const Core::FileDialogResult& res) {
            if (!res.isSelected()) {
                notify_(ConversionNotificationType::Info, "Conversion cancelled");
                return;
            }
            if (!client_data_) {
                notify_(ConversionNotificationType::Error, "Client data not loaded");
                return;
            }

            const std::filesystem::path& output_path = res.firstPath();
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
        });
}

void MapConversionHandler::saveConvertedCopy(
    const Domain::MapFormatProfile& target_profile,
    uint32_t items_major,
    uint32_t items_minor,
    bool remap_fluid_subtypes,
    const IO::ZoneCodecRegistry* zone_codecs,
    const Domain::ClientVersion* loaded_cv,
    bool* is_loading_flag)
{
    auto* session = tab_manager_.getActiveSession();
    if (!session || !session->getMap()) {
        notify_(ConversionNotificationType::Warning, "No active map to convert.");
        return;
    }

    const auto* map = session->getMap();
    const auto current_family = map->getFormatProfile().server_family;
    const auto conversion_mode = Services::MapSavingService::resolveConversionMode(
        current_family, target_profile.server_family);

    if (conversion_mode != IO::OtbmConversionMode::None && !client_data_) {
        notify_(ConversionNotificationType::Error,
                "Client item catalog is required to save an ID-converted copy.");
        return;
    }

    if (!file_dialog_service_) {
        notify_(ConversionNotificationType::Error, "File dialog service unavailable.");
        return;
    }

    std::string stem = "untitled";
    const std::filesystem::path current_path =
        Utils::toUtf8Path(map->getFilename());
    if (!current_path.empty() && !current_path.stem().empty()) {
        stem = Utils::fromUtf8Path(current_path.stem());
    }
    const std::string suffix =
        (current_family != target_profile.server_family)
            ? ("_" + Utils::toLowerAscii(std::string(
                         Domain::serverFamilyDisplayName(
                             target_profile.server_family))))
            : std::string("_converted");
    const std::string default_name = stem + suffix + ".otbm";

    Core::SaveFileDialogOptions opts;
    opts.filters = {{"OTBM Maps", "otbm"}};
    opts.default_directory = current_path.parent_path();
    opts.default_filename = default_name;

    const auto target_sid = session->getID();
    file_dialog_service_->showSaveFileDialog(
        opts, file_dialog_owner_.token(),
        [this, target_sid, target_profile, items_major, items_minor,
         remap_fluid_subtypes, conversion_mode, zone_codecs, loaded_cv,
         is_loading_flag](const Core::FileDialogResult& res) {
            if (!res.isSelected()) {
                return;
            }
            EditorSession* target = nullptr;
            for (int i = 0; i < tab_manager_.getTabCount(); ++i) {
                if (auto* s = tab_manager_.getSession(i);
                    s && s->getID() == target_sid) {
                    target = s;
                    break;
                }
            }
            if (!target || !target->getMap()) {
                spdlog::warn(
                    "Target map session {} closed before converted copy save",
                    target_sid);
                return;
            }
            if (conversion_mode != IO::OtbmConversionMode::None && !client_data_) {
                notify_(ConversionNotificationType::Error,
                        "Client item catalog is required to save an ID-converted copy.");
                return;
            }

            const std::filesystem::path& save_path = res.firstPath();
            bool dummy_loading = false;
            Utils::ScopedFlag loading(is_loading_flag ? *is_loading_flag : dummy_loading);

            Services::MapSavingService saving_service(client_data_, zone_codecs);
            saving_service.setSaveHouses(true);
            saving_service.setSaveSpawns(true);

            const bool loaded_matches_target =
                loaded_cv &&
                (Domain::inferServerFamily(loaded_cv->getDataSource()) ==
                     target_profile.server_family ||
                 (loaded_cv->getDataSource() == Domain::ItemDataSource::Protobuf &&
                  Domain::isProtobufServerFamily(target_profile.server_family)));
            const Domain::ClientVersion* target_cv =
                loaded_matches_target ? loaded_cv : nullptr;

            const Services::ConvertedCopyOptions copy_opts{
                .target_profile = target_profile,
                .target_items_major = items_major,
                .target_items_minor = items_minor,
                .client_version = target_cv,
                .conversion_mode = conversion_mode,
                .remap_fluid_subtypes = remap_fluid_subtypes,
            };

            spdlog::info(
                "Saving converted copy ({} OTBM v{}) to: {}",
                Domain::serverFamilyDisplayName(target_profile.server_family),
                Domain::toDisplayOtbmVersion(target_profile.otbm_version),
                Utils::fromUtf8Path(save_path));

            const auto save_result = saving_service.saveConvertedCopy(
                save_path, *target->getMap(), copy_opts,
                [](int percent, const std::string& status) {
                    spdlog::info("Converted copy progress: {}% - {}", percent,
                                 status);
                });

            if (!save_result.success) {
                spdlog::error("Failed to save converted copy: {}", save_result.error);
                notify_(ConversionNotificationType::Error,
                        "Failed to save converted copy: " + save_result.error);
                return;
            }

            for (const auto& w : save_result.warnings) {
                spdlog::warn("Converted copy warning: {}", w);
            }

            const std::string filename = Utils::fromUtf8Path(save_path.filename());
            const std::string_view family_label =
                Domain::serverFamilyDisplayName(target_profile.server_family);
            std::string summary =
                (conversion_mode != IO::OtbmConversionMode::None)
                    ? std::format(
                          "Saved converted copy '{}' ({} OTBM v{}, {} IDs "
                          "converted, {} skipped).",
                          filename, family_label,
                          Domain::toDisplayOtbmVersion(target_profile.otbm_version),
                          save_result.items_converted, save_result.items_skipped)
                    : std::format(
                          "Saved converted copy '{}' ({} OTBM v{}, {} tiles).",
                          filename, family_label,
                          Domain::toDisplayOtbmVersion(target_profile.otbm_version),
                          save_result.tiles_saved);

            if (!save_result.warnings.empty() || save_result.items_skipped > 0u) {
                if (!save_result.warnings.empty()) {
                    summary += std::format(" {} warning(s) logged.",
                                           save_result.warnings.size());
                }
                notify_(ConversionNotificationType::Warning, summary);
            } else {
                notify_(ConversionNotificationType::Success, summary);
            }
        });
}

} // namespace AppLogic
} // namespace MapEditor
