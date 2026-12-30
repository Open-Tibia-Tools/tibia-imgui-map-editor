#include "MapConversionHandler.h"
#include "MapSaveCoordinator.h"
#include "MapTabManager.h"
#include "Core/Feedback/FeedbackHelpers.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/FormatRules.h"
#include "IO/Zones/ZoneCodecRegistry.h"
#include "Services/ClientDataService.h"
#include "Services/Map/MapBackupService.h"
#include "Services/Map/MapSavingService.h"
#include "IO/Otbm/OtbmIdConverter.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <format>
#include <memory>
#include <optional>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor {
namespace AppLogic {

MapConversionHandler::MapConversionHandler(
    MapTabManager& tab_manager,
    Services::ClientDataService* client_data,
    Core::UserFeedback::IOperationRunner& operation_runner)
    : tab_manager_(tab_manager)
    , client_data_(client_data)
    , operation_runner_(operation_runner)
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
        Core::UserFeedback::postAlertOrLog(
            feedback_sink_, Core::UserFeedback::Severity::Error, "MapConvert",
            "Cannot Convert Map", "No active map is open to convert.");
        return;
    }
    
    if (!client_data_) {
        Core::UserFeedback::postAlertOrLog(
            feedback_sink_, Core::UserFeedback::Severity::Error, "MapConvert",
            "Cannot Convert Map", "Client data is not loaded.");
        return;
    }

    if (client_data_->getDataSource() == Domain::ItemDataSource::Protobuf) {
        Core::UserFeedback::postAlertOrLog(
            feedback_sink_, Core::UserFeedback::Severity::Error, "MapConvert",
            "ID Conversion Not Supported",
            "Cannot convert Server ID <-> Client ID using a Protobuf "
            "(appearances.dat) client where Server ID == Client ID. "
            "Load an OTB client with items.otb to perform ID conversion.");
        return;
    }
    
    auto* map = session->getMap();
    const std::filesystem::path input_path =
        Utils::toUtf8Path(map->getFilename());
    
    if (input_path.empty()) {
        Core::UserFeedback::postAlertOrLog(
            feedback_sink_, Core::UserFeedback::Severity::Error, "MapConvert",
            "Map Must Be Saved",
            "Save the map to disk before converting its item IDs.");
        return;
    }
    
    if (!file_dialog_service_) {
        Core::UserFeedback::postAlertOrLog(
            feedback_sink_, Core::UserFeedback::Severity::Error, "MapConvert",
            "Cannot Convert Map", "File dialog service is unavailable.");
        return;
    }

    if (session->isModified() && feedback_sink_) {
        const auto sid = session->getID();
        const auto tok = feedback_owner_.token();
        Core::UserFeedback::ChoiceRequest req;
        req.severity = Core::UserFeedback::Severity::Warning;
        req.priority = Core::UserFeedback::ModalPriority::Front;
        req.title = "Unsaved Map Changes";
        req.message = std::format(
            "The map \"{}\" has unsaved changes. Convert Map ID reads the "
            "saved file on disk.\n\nSave the map before converting?",
            session->getDisplayName());
        req.source = "MapConvert";
        req.scope_session_id = sid;
        req.owner_token = tok;
        req.options.push_back(Core::UserFeedback::ChoiceOption{
            .label = "Save & Convert",
            .icon = ICON_FA_FLOPPY_DISK,
            .emphasis = Core::UserFeedback::ButtonEmphasis::PrimaryAccent,
            .on_selected =
                [this, sid, direction, suffix, label, input_path, tok]() {
                    if (!tok.isAlive()) {
                        return;
                    }
                    if (!save_session_async_) {
                        Core::UserFeedback::postAlertOrLog(
                            feedback_sink_, Core::UserFeedback::Severity::Error,
                            "MapConvert", "Cannot Save Map",
                            "Save handler is unavailable for Save & Convert.");
                        return;
                    }
                    save_session_async_(
                        sid, [this, sid, direction, suffix, label, input_path,
                              tok](bool saved) {
                            if (!tok.isAlive() || !saved) {
                                return;
                            }
                            std::filesystem::path live_path = input_path;
                            if (auto* target = tab_manager_.findSessionById(sid);
                                target && target->getMap()) {
                                const auto latest = Utils::toUtf8Path(
                                    target->getMap()->getFilename());
                                if (!latest.empty()) {
                                    live_path = latest;
                                }
                            }
                            promptAndRunConversion(direction, suffix, label,
                                                   live_path);
                        });
                },
        });
        req.options.push_back(Core::UserFeedback::ChoiceOption{
            .label = "Convert Disk File",
            .icon = ICON_FA_ARROW_RIGHT_ARROW_LEFT,
            .emphasis = Core::UserFeedback::ButtonEmphasis::SecondaryNeutral,
            .on_selected =
                [this, direction, suffix, label, input_path, tok]() {
                    if (tok.isAlive()) {
                        promptAndRunConversion(direction, suffix, label,
                                               input_path);
                    }
                },
        });
        req.options.push_back(Core::UserFeedback::ChoiceOption{
            .label = "Cancel",
            .icon = ICON_FA_XMARK,
            .emphasis = Core::UserFeedback::ButtonEmphasis::SubtleDismiss,
            .on_selected = []() {},
        });
        req.on_escape = []() {};
        feedback_sink_->requestChoice(std::move(req));
        return;
    }

    promptAndRunConversion(direction, suffix, label, input_path);
}

void MapConversionHandler::promptAndRunConversion(
    IO::ConversionDirection direction,
    const std::string& suffix,
    const std::string& label,
    const std::filesystem::path& input_path)
{
    const std::string default_name =
        Utils::fromUtf8Path(input_path.stem()) + suffix + ".otbm";

    Core::SaveFileDialogOptions opts;
    opts.filters = {{"OTBM Maps", "otbm"}};
    opts.default_directory = input_path.parent_path();
    opts.default_filename = default_name;

    file_dialog_service_->showSaveFileDialog(
        opts, file_dialog_owner_.token(),
        [this, direction, label, input_path](const Core::FileDialogResult& res) {
            if (res.outcome == Core::FileDialogOutcome::Error) {
                Core::UserFeedback::postAlertOrLog(
                    feedback_sink_, Core::UserFeedback::Severity::Error,
                    "MapConvert", "Save Dialog Failed",
                    res.error.empty() ? "Failed to open save dialog."
                                      : res.error);
                return;
            }
            if (!res.isSelected()) {
                spdlog::info("Conversion cancelled");
                return;
            }
            if (!client_data_) {
                Core::UserFeedback::postAlertOrLog(
                    feedback_sink_, Core::UserFeedback::Severity::Error,
                    "MapConvert", "Cannot Convert Map",
                    "Client data is no longer loaded.");
                return;
            }

            const std::filesystem::path output_path = res.firstPath();
            if (!MapSaveCoordinator::checkNotOpenInOtherTab(
                    tab_manager_, 0u, output_path, feedback_sink_, "MapConvert",
                    "Cannot Convert Map")) {
                return;
            }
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

            auto handleResult = [this, label, output_path](
                                    Core::UserFeedback::JobState final_state,
                                    const IO::OtbmConvertResult& result) {
                if (!result.success &&
                    (final_state == Core::UserFeedback::JobState::Cancelled ||
                     result.cancelled)) {
                    Core::UserFeedback::postStatusOrLog(
                        feedback_sink_, Core::UserFeedback::Severity::Info,
                        "MapConvert", "Map ID conversion cancelled.");
                    return;
                }
                if (!result.success) {
                    Core::UserFeedback::postAlertOrLog(
                        feedback_sink_, Core::UserFeedback::Severity::Error,
                        "MapConvert", "Map Conversion Failed",
                        result.error.empty() ? "Failed to convert map IDs."
                                             : result.error);
                    return;
                }

                const std::string out_name =
                    Utils::fromUtf8Path(output_path.filename());
                std::vector<std::string> warnings = result.warnings;
                if (result.items_skipped > 0u) {
                    warnings.push_back(std::format(
                        "{} item(s) could not be mapped to {} and were skipped.",
                        result.items_skipped, label));
                }
                if (!warnings.empty()) {
                    if (feedback_sink_) {
                        feedback_sink_->postWarnings({
                            .title = "Map Conversion Warnings",
                            .summary = std::format(
                                "Converted '{}' with {} warning(s).",
                                out_name, warnings.size()),
                            .warnings = std::move(warnings),
                            .source = "MapConvert",
                            .respect_suppress_preference = true,
                        });
                    } else {
                        spdlog::warn("Conversion produced {} warning(s)",
                                     warnings.size());
                    }
                }

                Core::UserFeedback::postStatusOrLog(
                    feedback_sink_, Core::UserFeedback::Severity::Success,
                    "MapConvert",
                    std::format("Converted to {}: {} item(s) converted, {} skipped ({}).",
                                label, result.items_converted, result.items_skipped,
                                out_name));
            };

            const Domain::ItemDefinitionStore* item_store =
                &client_data_->getItemDefinitionStore();
            const std::filesystem::path user_config_dir =
                storage_paths_.getUserConfigDir();
            const std::filesystem::path crash_marker_path =
                user_config_dir.empty()
                    ? std::filesystem::path{}
                    : Services::MapBackupService::allocateCrashMarkerPath(
                          user_config_dir);

            auto shared_result = std::make_shared<IO::OtbmConvertResult>();
            const bool started = operation_runner_.startAsync(
                Core::UserFeedback::AsyncOperationSpec{
                    .title = "Converting Map IDs",
                    .initial_stage = "Converting map item IDs...",
                    .cancellable = true,
                    .determinate = true,
                    .freeze_scope = Core::UserFeedback::FreezeScope::Workspace,
                    .owner_token = feedback_owner_.token(),
                    .worker =
                        [input_path, output_path, direction, item_store,
                         target_rules, target, crash_marker_path,
                         shared_result](
                            Core::UserFeedback::IProgressReporter& reporter)
                        -> Core::UserFeedback::JobState {
                        const auto zone_codecs =
                            IO::ZoneCodecRegistry::createDefault();
                        IO::OtbmConvertOptions conv_opts;
                        conv_opts.zone_codecs = &zone_codecs;
                        conv_opts.rules = target_rules;
                        conv_opts.target = target;
                        conv_opts.crash_marker_path = crash_marker_path;
                        if (!crash_marker_path.empty()) {
                            const uint64_t pid = IO::currentProcessId();
                            const std::string started_at =
                                Services::MapBackupService::
                                    formatIsoUtcTimestamp();
                            conv_opts.crash_marker_builder =
                                [pid, started_at, output_path](
                                    std::span<const std::filesystem::path>
                                        pending_backups) {
                                    return Services::MapBackupService::
                                        serializeCrashMarkerJson(
                                            pid, started_at, output_path,
                                            pending_backups);
                                };
                        }
                        conv_opts.progress =
                            Core::UserFeedback::makeScaledIntProgress(
                                reporter, 0.0f, 1.0f);
                        conv_opts.is_cancelled =
                            Core::UserFeedback::makeCancelPredicate(reporter);
                        *shared_result = IO::OtbmIdConverter::convert(
                            input_path, output_path, direction, item_store,
                            conv_opts);
                        if (shared_result->success) {
                            return Core::UserFeedback::JobState::Completed;
                        }
                        if (shared_result->cancelled || reporter.isCancelled()) {
                            return Core::UserFeedback::JobState::Cancelled;
                        }
                        return Core::UserFeedback::JobState::Failed;
                    },
                    .on_complete =
                        [handleResult = std::move(handleResult),
                         shared_result](Core::UserFeedback::JobState final_state) {
                            handleResult(final_state, *shared_result);
                        },
                });
            if (!started) {
                Core::UserFeedback::postStatusOrLog(
                    feedback_sink_, Core::UserFeedback::Severity::Warning,
                    "MapConvert",
                    "Cannot convert map while another operation is in progress.");
            }
        });
}

void MapConversionHandler::saveConvertedCopy(
    const Domain::MapFormatProfile& target_profile,
    uint32_t items_major,
    uint32_t items_minor,
    bool remap_fluid_subtypes,
    const IO::ZoneCodecRegistry* zone_codecs,
    const Domain::ClientVersion* loaded_cv)
{
    saveConvertedCopy(0u, target_profile, items_major, items_minor,
                      remap_fluid_subtypes, zone_codecs, loaded_cv, nullptr);
}

void MapConversionHandler::saveConvertedCopy(
    EditorSession::SessionID target_session_id,
    const Domain::MapFormatProfile& target_profile,
    uint32_t items_major,
    uint32_t items_minor,
    bool remap_fluid_subtypes,
    const IO::ZoneCodecRegistry* zone_codecs,
    const Domain::ClientVersion* loaded_cv,
    std::function<void(bool accepted)> on_dialog_resolved)
{
    EditorSession* session = (target_session_id != 0u)
                                 ? tab_manager_.findSessionById(target_session_id)
                                 : tab_manager_.getActiveSession();
    if (!session || !session->getMap()) {
        Core::UserFeedback::postAlertOrLog(
            feedback_sink_, Core::UserFeedback::Severity::Error, "MapConvert",
            "Cannot Save Converted Copy", "No active map is open to convert.");
        if (on_dialog_resolved) {
            on_dialog_resolved(false);
        }
        return;
    }

    const auto* map = session->getMap();
    const auto current_family = map->getFormatProfile().server_family;
    const auto conversion_mode = Services::MapSavingService::resolveConversionMode(
        current_family, target_profile.server_family);

    if (conversion_mode != IO::OtbmConversionMode::None && !client_data_) {
        Core::UserFeedback::postAlertOrLog(
            feedback_sink_, Core::UserFeedback::Severity::Error, "MapConvert",
            "Cannot Save Converted Copy",
            "Client item catalog is required to save an ID-converted copy.");
        if (on_dialog_resolved) {
            on_dialog_resolved(false);
        }
        return;
    }

    if (!file_dialog_service_) {
        Core::UserFeedback::postAlertOrLog(
            feedback_sink_, Core::UserFeedback::Severity::Error, "MapConvert",
            "Cannot Save Converted Copy",
            "File dialog service is unavailable.");
        if (on_dialog_resolved) {
            on_dialog_resolved(false);
        }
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
    std::optional<Domain::ClientVersion> loaded_cv_copy;
    if (loaded_cv) {
        loaded_cv_copy = *loaded_cv;
    }

    struct ResolvedCallbackGuard {
        std::function<void(bool)> callback;
        bool resolved = false;
        explicit ResolvedCallbackGuard(std::function<void(bool)> cb)
            : callback(std::move(cb)) {}
        ~ResolvedCallbackGuard() { resolve(false); }
        void resolve(bool ok) {
            if (resolved) return;
            resolved = true;
            auto cb = std::exchange(callback, nullptr);
            if (cb) cb(ok);
        }
    };
    auto resolve_guard =
        std::make_shared<ResolvedCallbackGuard>(std::move(on_dialog_resolved));

    file_dialog_service_->showSaveFileDialog(
        opts, file_dialog_owner_.token(),
        [this, target_sid, target_profile, items_major, items_minor,
         remap_fluid_subtypes, conversion_mode, zone_codecs, loaded_cv_copy,
         resolve_guard](const Core::FileDialogResult& res) {
            if (res.outcome == Core::FileDialogOutcome::Error) {
                Core::UserFeedback::postAlertOrLog(
                    feedback_sink_, Core::UserFeedback::Severity::Error,
                    "MapConvert", "Save Dialog Failed",
                    res.error.empty() ? "Failed to open save dialog."
                                      : res.error);
                resolve_guard->resolve(false);
                return;
            }
            if (!res.isSelected()) {
                resolve_guard->resolve(false);
                return;
            }
            EditorSession* target = tab_manager_.findSessionById(target_sid);
            if (!target || !target->getMap()) {
                spdlog::warn(
                    "Target map session {} closed before converted copy save",
                    target_sid);
                resolve_guard->resolve(false);
                return;
            }
            if (conversion_mode != IO::OtbmConversionMode::None && !client_data_) {
                Core::UserFeedback::postAlertOrLog(
                    feedback_sink_, Core::UserFeedback::Severity::Error,
                    "MapConvert", "Cannot Save Converted Copy",
                    "Client item catalog is required to save an ID-converted copy.");
                resolve_guard->resolve(false);
                return;
            }

            const std::filesystem::path save_path = res.firstPath();
            if (!MapSaveCoordinator::checkNotOpenInOtherTab(
                    tab_manager_, 0u, save_path, feedback_sink_, "MapConvert",
                    "Cannot Save Converted Copy")) {
                resolve_guard->resolve(false);
                return;
            }
            const Domain::ChunkedMap* const_map = target->getMap();
            const bool loaded_matches_target =
                loaded_cv_copy.has_value() &&
                (Domain::inferServerFamily(loaded_cv_copy->getDataSource()) ==
                     target_profile.server_family ||
                 (loaded_cv_copy->getDataSource() ==
                      Domain::ItemDataSource::Protobuf &&
                  Domain::isProtobufServerFamily(target_profile.server_family)));

            auto handleSaveResult =
                [this, save_path, target_profile, conversion_mode](
                    Core::UserFeedback::JobState final_state,
                    const Services::MapSaveResult& save_result) {
                    if (!save_result.success &&
                        (final_state == Core::UserFeedback::JobState::Cancelled ||
                         save_result.cancelled)) {
                        Core::UserFeedback::postStatusOrLog(
                            feedback_sink_, Core::UserFeedback::Severity::Info,
                            "MapConvert", "Converted copy save cancelled.");
                        return;
                    }
                    if (!save_result.success) {
                        Core::UserFeedback::postAlertOrLog(
                            feedback_sink_, Core::UserFeedback::Severity::Error,
                            "MapConvert", "Failed to Save Converted Copy",
                            save_result.error.empty()
                                ? "Failed to save converted copy."
                                : save_result.error);
                        return;
                    }

                    std::vector<std::string> warnings = save_result.warnings;
                    if (save_result.items_skipped > 0u) {
                        warnings.push_back(std::format(
                            "{} item(s) could not be mapped during conversion and were "
                            "skipped.",
                            save_result.items_skipped));
                    }

                    const std::string filename =
                        Utils::fromUtf8Path(save_path.filename());
                    const std::string_view family_label =
                        Domain::serverFamilyDisplayName(
                            target_profile.server_family);
                    std::string summary =
                        (conversion_mode != IO::OtbmConversionMode::None)
                            ? std::format(
                                  "Saved converted copy '{}' ({} OTBM v{}, {} IDs "
                                  "converted, {} skipped).",
                                  filename, family_label,
                                  Domain::toDisplayOtbmVersion(
                                      target_profile.otbm_version),
                                  save_result.items_converted,
                                  save_result.items_skipped)
                            : std::format(
                                  "Saved converted copy '{}' ({} OTBM v{}, {} tiles).",
                                  filename, family_label,
                                  Domain::toDisplayOtbmVersion(
                                      target_profile.otbm_version),
                                  save_result.tiles_saved);

                    if (!warnings.empty()) {
                        if (feedback_sink_) {
                            feedback_sink_->postWarnings({
                                .title = "Converted Copy Warnings",
                                .summary = std::format(
                                    "Saved '{}' with {} warning(s).", filename,
                                    warnings.size()),
                                .warnings = std::move(warnings),
                                .source = "MapConvert",
                                .respect_suppress_preference = true,
                            });
                        } else {
                            for (const auto& w : warnings) {
                                spdlog::warn("Converted copy warning: {}", w);
                            }
                        }
                    }

                    Core::UserFeedback::postStatusOrLog(
                        feedback_sink_, Core::UserFeedback::Severity::Success,
                        "MapConvert", std::move(summary));
                };

            spdlog::info(
                "Saving converted copy ({} OTBM v{}) to: {}",
                Domain::serverFamilyDisplayName(target_profile.server_family),
                Domain::toDisplayOtbmVersion(target_profile.otbm_version),
                Utils::fromUtf8Path(save_path));

            const Services::ClientDataService* client_data = client_data_;

            const std::filesystem::path user_config_dir =
                storage_paths_.getUserConfigDir();
            const std::filesystem::path crash_marker_path =
                user_config_dir.empty()
                    ? std::filesystem::path{}
                    : Services::MapBackupService::allocateCrashMarkerPath(
                          user_config_dir);

            auto shared_res = std::make_shared<Services::MapSaveResult>();
            const bool started = operation_runner_.startAsync(
                Core::UserFeedback::AsyncOperationSpec{
                    .title = "Saving Converted Copy",
                    .initial_stage = "Writing converted OTBM copy...",
                    .cancellable = true,
                    .determinate = true,
                    .lock_session_id = target_sid,
                    .owner_token = feedback_owner_.token(),
                    .worker =
                        [save_path, const_map, client_data, zone_codecs,
                         target_profile, items_major, items_minor,
                         loaded_cv_copy, loaded_matches_target,
                         conversion_mode, remap_fluid_subtypes,
                         crash_marker_path, shared_res](
                            Core::UserFeedback::IProgressReporter& reporter)
                        -> Core::UserFeedback::JobState {
                        Services::MapSavingService saving_service(client_data,
                                                                  zone_codecs);
                        saving_service.setSaveHouses(true);
                        saving_service.setSaveSpawns(true);
                        const Services::ConvertedCopyOptions copy_opts{
                            .target_profile = target_profile,
                            .target_items_major = items_major,
                            .target_items_minor = items_minor,
                            .client_version = loaded_matches_target
                                                  ? &*loaded_cv_copy
                                                  : nullptr,
                            .conversion_mode = conversion_mode,
                            .remap_fluid_subtypes = remap_fluid_subtypes,
                            .crash_marker_path = crash_marker_path,
                            .is_cancelled =
                                Core::UserFeedback::makeCancelPredicate(
                                    reporter),
                        };
                        *shared_res = saving_service.saveConvertedCopy(
                            save_path, *const_map, copy_opts,
                            Core::UserFeedback::makeScaledIntProgress(
                                reporter, 0.0f, 1.0f));
                        if (shared_res->success) {
                            return Core::UserFeedback::JobState::Completed;
                        }
                        if (shared_res->cancelled || reporter.isCancelled()) {
                            return Core::UserFeedback::JobState::Cancelled;
                        }
                        return Core::UserFeedback::JobState::Failed;
                    },
                    .on_complete =
                        [handleSaveResult = std::move(handleSaveResult),
                         shared_res, resolve_guard](
                            Core::UserFeedback::JobState final_state) {
                            handleSaveResult(final_state, *shared_res);
                            resolve_guard->resolve(shared_res->success);
                        },
                });
            if (!started) {
                Core::UserFeedback::postStatusOrLog(
                    feedback_sink_, Core::UserFeedback::Severity::Warning,
                    "MapConvert",
                    "Cannot save converted copy while another operation is in progress.");
                resolve_guard->resolve(false);
                return;
            }
        });
}

} // namespace AppLogic
} // namespace MapEditor
