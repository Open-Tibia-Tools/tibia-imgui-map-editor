#pragma once

#include "Domain/Position.h"
#include "Services/Properties/PropertyTypes.h"
#include "UI/Map/MapContextAction.h"
#include "UI/Widgets/Properties/PropertyFormWidgets.h"
#include <cstdint>
#include <optional>

namespace MapEditor {

namespace Brushes {
class BrushController;
class BrushRegistry;
} // namespace Brushes

namespace Domain {
class ChunkedMap;
} // namespace Domain

namespace Services {
struct AppSettings;
class ClientDataService;
class SpriteManager;
} // namespace Services

namespace UI::Properties {

struct SpawnCreaturesPanelContext {
  const Domain::ChunkedMap *map = nullptr;
  const Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Brushes::BrushRegistry *brushes = nullptr;
  const Brushes::BrushController *brush_controller = nullptr;
  const Services::AppSettings *app_settings = nullptr;
  bool compact_layout = false;
  const char *id_scope = "SpawnCreaturesPanel";
};

struct SpawnCreaturesPanelResult {
  bool changed = false;
  bool committed = false;
  std::optional<Domain::Position> jump_to_pos;
  std::optional<Services::Properties::PropertyTarget> open_creature_properties;
  std::optional<Services::Properties::PropertyTarget> delete_creature_target;
  UI::MapContextAction context_action{};
};

// Shared Spawn creatures roster panel (used in both floating Spawn Properties
// modal in Buffered deferred-delete mode and docked Tile Properties in live
// CommitOnDeactivate immediate-commit mode).
[[nodiscard]] SpawnCreaturesPanelResult renderSpawnCreaturesPanel(
    Services::Properties::SpawnPropertyEdit &edit, int32_t &batch_spawn_time,
    PropertyCommitMode commit_mode, const SpawnCreaturesPanelContext &ctx);

} // namespace UI::Properties
} // namespace MapEditor
