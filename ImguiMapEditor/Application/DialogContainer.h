#pragma once
#include "UI/Dialogs/ExportMinimapDialog.h"
#include "UI/Dialogs/Import/ImportMapDialog.h"
#include "UI/Dialogs/Import/ImportMonstersDialog.h"
#include "UI/PreferencesDialog.h"
#include "UI/Dialogs/Properties/BrowseFieldDialog.h"
#include "UI/Dialogs/Properties/EntityPropertiesWindow.h"
#include "UI/Dialogs/Properties/MapPropertiesDialog.h"
#include "UI/Dialogs/SetOutfitDialog.h"
#include "UI/Dialogs/ClientConfiguration/ClientConfigurationDialog.h"
#include "UI/Dialogs/BulkSpawnValueDialog.h"
#include "UI/Dialogs/FeedbackModalHost.h"
#include "UI/Dialogs/ProgressModal.h"
#include "UI/Dialogs/Search/FindItemDialog.h"
#include "UI/Dialogs/Replace/OklabTuningDialog.h"
#include "UI/Dialogs/Replace/ReplaceDialog.h"
#include "UI/Dialogs/Replace/RuleNameDialog.h"
#include "UI/Dialogs/RemoveUnreachableTilesDialog.h"
#include "UI/Dialogs/SpawnValidatorDialog.h"
#include "Presentation/Dialogs/BrowseFieldController.h"
#include "Presentation/Dialogs/BrowseTileController.h"
#include "Presentation/Dialogs/BulkSpawnDialogController.h"
#include "Presentation/Dialogs/EntityPropertiesController.h"
#include "Presentation/Dialogs/MapParityValidatorController.h"
#include "Presentation/Dialogs/MapPropertiesController.h"
#include "Presentation/Dialogs/ClientConfigurationController.h"
#include "Presentation/Dialogs/ExportMinimapController.h"
#include "Presentation/Dialogs/ImportMapController.h"
#include "Presentation/Dialogs/ImportMonstersController.h"
#include "Presentation/Dialogs/CleanupController.h"
#include "Presentation/Dialogs/RemoveUnreachableTilesController.h"
#include "Presentation/Dialogs/SearchClearConfirmController.h"

namespace MapEditor {

/**
 * Container for all dialog components and controllers.
 * Groups file menu dialogs, map/properties dialogs, confirmation dialogs, and
 * value-owned Presentation controllers.
 */
struct DialogContainer {
    // File menu dialogs
    UI::ExportMinimapDialog export_minimap;
    UI::ImportMapDialog import_map;
    UI::ImportMonstersDialog import_monsters;
    UI::PreferencesDialog preferences;
    UI::ClientConfigurationDialog client_config;

    // Map & Properties dialogs
    UI::MapPropertiesDialog map_properties;
    UI::EntityPropertiesWindow entity_properties;
    UI::BrowseFieldDialog browse_field;
    UI::SetOutfitDialog set_outfit;
    UI::SpawnValidatorDialog spawn_validator_dialog;
    UI::RemoveUnreachableTilesDialog remove_unreachable_dialog;

    // Search dialogs
    UI::Dialogs::FindItemDialog find_item;

    // Replace Tool dialogs (value members, unique popup IDs)
    UI::Dialogs::ReplaceDialog replace_dialog;
    UI::Dialogs::OklabTuningDialog oklab_tuning_dialog;
    UI::Dialogs::RuleNameDialog rule_name_dialog;

    // Selection dialogs
    UI::BulkSpawnValueDialog bulk_spawn_value;

    // Declarative user feedback modal host & progress modal
    UI::FeedbackModalHost feedback_modal_host;
    UI::ProgressModal progress_modal;

    // Dialog controllers
    Presentation::ClientConfigurationController client_config_controller;
    Presentation::ExportMinimapController export_minimap_controller;
    Presentation::ImportMapController import_controller;
    Presentation::ImportMonstersController import_monsters_controller;
    Presentation::CleanupController cleanup_controller;
    Presentation::RemoveUnreachableTilesController remove_unreachable_controller;
    Presentation::SearchClearConfirmController search_clear_controller;
    Presentation::BulkSpawnDialogController bulk_spawn_controller;
    Presentation::MapParityValidatorController map_parity_validator_controller;
    Presentation::MapPropertiesController map_properties_controller;
    Presentation::EntityPropertiesController entity_properties_controller;
    Presentation::BrowseFieldController browse_field_controller;
    Presentation::BrowseTileController browse_tile_controller;
};

} // namespace MapEditor
