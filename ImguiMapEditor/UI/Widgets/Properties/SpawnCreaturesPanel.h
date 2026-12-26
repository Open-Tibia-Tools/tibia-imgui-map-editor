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
  Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Brushes::BrushRegistry *brushes = nullptr;
  const Brushes::BrushController *brush_controller = nullptr;
  const Services::AppSettings *app_settings = nullptr;
  const char *id_scope = "SpawnCreaturesPanel";
};

struct SpawnCreaturesPanelResult {
  bool changed = false;
  bool committed = false;
  std::optional<Domain::Position> jump_to_pos;
  std::optional<Services::Properties::PropertyTarget> open_creature_properties;
  UI::MapContextAction context_action{};
};

// Right-column Spawn creatures panel: batch spawn time control + scrollable
// creature rows with 24x24 sprite preview, click-to-jump, per-creature Spawn
// Time (s), deferred delete/restore toggle, and 6-item RMB context menu.
[[nodiscard]] SpawnCreaturesPanelResult renderSpawnCreaturesPanel(
    Services::Properties::SpawnPropertyEdit &edit, int32_t &batch_spawn_time,
    PropertyCommitMode commit_mode, const SpawnCreaturesPanelContext &ctx);

} // namespace UI::Properties
} // namespace MapEditor
