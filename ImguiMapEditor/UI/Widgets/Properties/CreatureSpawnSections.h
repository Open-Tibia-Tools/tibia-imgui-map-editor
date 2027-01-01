#pragma once

#include "Core/Config.h"
#include "Domain/Position.h"
#include "Services/Properties/PropertyTypes.h"
#include "UI/Widgets/Properties/PropertyFormWidgets.h"
#include "UI/Widgets/Properties/SpawnCreaturesPanel.h"
#include <cstdint>
#include <optional>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
struct Creature;
struct Spawn;
} // namespace Domain

namespace Services {
struct AppSettings;
class ClientDataService;
class SpriteManager;
} // namespace Services

namespace UI::Properties {

struct EntitySectionResult {
  bool changed = false;
  bool committed = false;
};

struct CreatureSectionContext {
  const Domain::ChunkedMap *map = nullptr;
  const Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Services::AppSettings *app_settings = nullptr;
  const Services::Properties::ValidationResult *validation = nullptr;
  std::optional<Domain::Position> tile_pos;
  bool show_header = true;
  bool compact_layout = false;
  bool focus_spawn_time = false;
  const char *id_scope = "CreaturePropertySection";
};

struct SpawnSectionContext {
  const Domain::ChunkedMap *map = nullptr;
  const Services::Properties::ValidationResult *validation = nullptr;
  int32_t max_radius = Config::Spawn::MAX_RADIUS;
  std::optional<bool> show_npc_radius_override;
  bool show_header = true;
  bool compact_layout = false;
  bool focus_radius = false;
  const char *id_scope = "SpawnPropertySection";
};

// Shared Creature properties section: header (sprite/outfit + Name + Monster/NPC
// badge), Spawn Time (s), and 4 square tileset-style icon-only direction tiles.
[[nodiscard]] EntitySectionResult renderCreaturePropertySection(
    const Domain::Creature &creature,
    Services::Properties::CreaturePropertyEdit &edit,
    PropertyCommitMode commit_mode, const CreatureSectionContext &ctx);

// Shared Spawn properties section: Spawn TileIndicator header, Spawn Radius,
// optional Split-mode Separate NPC radius controls, and (in non-compact modal)
// live Contains counts from non-deleted creatures.
[[nodiscard]] EntitySectionResult renderSpawnPropertySection(
    const Domain::Spawn &spawn, Services::Properties::SpawnPropertyEdit &edit,
    PropertyCommitMode commit_mode, const SpawnSectionContext &ctx);

} // namespace UI::Properties
} // namespace MapEditor
