#pragma once

#include "Brushes/BrushPickTypes.h"
#include "Domain/Position.h"
#include "Services/Properties/PropertyTypes.h"
#include <cstdint>
#include <string>
#include <variant>

namespace MapEditor::UI {

namespace ContextActions {

struct CutSelectionAction {};
struct CopySelectionAction {};
struct PasteClipboardAction {};
struct DeleteSelectionAction {};

struct CopyTextAction {
  std::string text;
  std::string status_message;
};

struct FillSelectionAction {};
struct ReplaceSelectedTilesAction {};
struct ChangeSpawnSizeAction {};
struct ChangeSpawnTimerAction {};

struct SearchItemOnMapAction {
  uint32_t server_id = 0;
};

struct SearchCreatureOnMapAction {
  std::string creature_name;
};

struct RotateItemAction {
  Domain::Position pos{};
  uint64_t instance_id = 0;
};

struct RotateCreatureAction {
  Domain::Position pos{};
};

struct SwitchDoorAction {
  Domain::Position pos{};
  uint64_t instance_id = 0;
};

struct GoToPositionAction {
  Domain::Position destination{};
};

struct SelectBrushCandidateAction {
  Brushes::ResolvedBrushSelection selection;
};

struct OpenPropertiesAction {
  Services::Properties::PropertyTarget target{};
};

struct BrowseFieldAction {
  Domain::Position pos{};
  uint64_t initial_item_instance_id = 0;
};

struct TilePropertiesAction {
  Domain::Position pos{};
  uint64_t initial_entity_instance_id = 0;
};

} // namespace ContextActions

using MapContextAction = std::variant<
    std::monostate,
    ContextActions::CutSelectionAction,
    ContextActions::CopySelectionAction,
    ContextActions::PasteClipboardAction,
    ContextActions::DeleteSelectionAction,
    ContextActions::CopyTextAction,
    ContextActions::FillSelectionAction,
    ContextActions::ReplaceSelectedTilesAction,
    ContextActions::ChangeSpawnSizeAction,
    ContextActions::ChangeSpawnTimerAction,
    ContextActions::SearchItemOnMapAction,
    ContextActions::SearchCreatureOnMapAction,
    ContextActions::RotateItemAction,
    ContextActions::RotateCreatureAction,
    ContextActions::SwitchDoorAction,
    ContextActions::GoToPositionAction,
    ContextActions::SelectBrushCandidateAction,
    ContextActions::OpenPropertiesAction,
    ContextActions::BrowseFieldAction,
    ContextActions::TilePropertiesAction>;

} // namespace MapEditor::UI
