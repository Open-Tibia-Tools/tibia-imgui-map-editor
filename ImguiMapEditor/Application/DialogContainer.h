#pragma once
#include "UI/Dialogs/UnsavedChangesModal.h"
#include "UI/Dialogs/ExportMinimapDialog.h"
#include "UI/Dialogs/Import/ImportMapDialog.h"
#include "UI/Dialogs/Import/ImportMonstersDialog.h"
#include "UI/PreferencesDialog.h"
#include "UI/Dialogs/Properties/MapPropertiesDialog.h"
#include "UI/Dialogs/SetOutfitDialog.h"
#include "UI/Dialogs/ClientConfiguration/ClientConfigurationDialog.h"
#include "UI/Dialogs/BulkSpawnValueDialog.h"
#include "UI/Dialogs/ConfirmationDialog.h"
#include "UI/Dialogs/Search/FindItemDialog.h"
#include "UI/Dialogs/Replace/OklabTuningDialog.h"
#include "UI/Dialogs/Replace/ReplaceDialog.h"
#include "UI/Dialogs/Replace/RuleChanceDialog.h"
#include "UI/Dialogs/Replace/RuleNameDialog.h"
#include "UI/Dialogs/SpawnValidatorDialog.h"
#include "Presentation/Dialogs/BulkSpawnDialogController.h"
#include "Presentation/Dialogs/ClientConfigurationController.h"
#include "Presentation/Dialogs/ExportMinimapController.h"
#include "Presentation/Dialogs/ImportMapController.h"
#include "Presentation/Dialogs/ImportMonstersController.h"
#include "Presentation/Dialogs/CleanupController.h"
#include "Presentation/Dialogs/SearchClearConfirmController.h"
namespace MapEditor {

/**
 * Container for all dialog components and controllers.
 * Groups file menu dialogs, map menu dialogs, confirmation dialogs, and controllers.
 */
struct DialogContainer {
    // File menu dialogs
    UI::UnsavedChangesModal unsaved_changes;
    UI::ExportMinimapDialog export_minimap;
    UI::ImportMapDialog import_map;
    UI::ImportMonstersDialog import_monsters;
    UI::PreferencesDialog preferences;
    UI::ClientConfigurationDialog client_config;
    
    // Map menu dialogs
    UI::MapPropertiesDialog map_properties;
    UI::SetOutfitDialog set_outfit;
    UI::ConfirmationDialog cleanup_confirm;
    UI::SpawnValidatorDialog spawn_validator_dialog;

    // Search dialogs
    UI::Dialogs::FindItemDialog find_item;
    UI::ConfirmationDialog search_clear_confirm;

    // Replace Tool dialogs (value members, unique popup IDs)
    UI::Dialogs::ReplaceDialog replace_dialog;
    UI::Dialogs::OklabTuningDialog oklab_tuning_dialog;
    UI::Dialogs::RuleChanceDialog rule_chance_dialog;
    UI::Dialogs::RuleNameDialog rule_name_dialog;
    UI::ConfirmationDialog replace_confirm;
    UI::UnsavedChangesModal replace_unsaved_rules{"###ReplaceUnsavedRulesModal"};

    // Selection dialogs
    UI::BulkSpawnValueDialog bulk_spawn_value;
    
    // Dialog controllers
    Presentation::ClientConfigurationController client_config_controller;
    Presentation::ExportMinimapController export_minimap_controller;
    Presentation::ImportMapController import_controller;
    Presentation::ImportMonstersController import_monsters_controller;
    Presentation::CleanupController cleanup_controller;
    Presentation::SearchClearConfirmController search_clear_controller;
    Presentation::BulkSpawnDialogController bulk_spawn_controller;
};

} // namespace MapEditor
