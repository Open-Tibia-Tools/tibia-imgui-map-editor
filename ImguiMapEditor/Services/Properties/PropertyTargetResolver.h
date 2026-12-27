#pragma once

#include "Core/FloorVisibilityMode.h"
#include "Domain/Position.h"
#include "Services/Properties/PropertyTypes.h"
#include <cstdint>
#include <optional>

namespace MapEditor::Domain {
class ChunkedMap;
class Item;
class ItemDefinitionStore;
class Tile;
namespace Selection {
struct SelectionEntry;
} // namespace Selection
} // namespace MapEditor::Domain

namespace MapEditor::Services {
struct ViewSettings;
namespace Selection {
class SelectionService;
} // namespace Selection
} // namespace MapEditor::Services

namespace MapEditor::Services::Properties {

struct TargetResolveOptions {
  bool show_spawns = true;
  bool show_creatures = true;
  bool pixel_perfect_active = false;
  bool show_all_floors = false;
  Core::FloorVisibilityMode floor_visibility_mode =
      Core::FloorVisibilityMode::ClientVisible;
  const Domain::ItemDefinitionStore *item_store = nullptr;

  [[nodiscard]] static TargetResolveOptions
  fromViewSettings(const Services::ViewSettings *view_settings,
                   bool pixel_perfect_active = false,
                   const Domain::ItemDefinitionStore *item_store = nullptr) noexcept;
};

enum class TileSelectionClassification : uint8_t {
  None = 0,
  SingleItem,
  SingleGround,
  GroundWithBorders, // BORDER_IS_GROUND: Ground + border-layer items only
  SingleCreature,
  SingleSpawn,
  Multiple,
};

struct ContextMenuTargetInfo {
  TileSelectionClassification selection_class =
      TileSelectionClassification::None;
  PropertyTarget properties_target{};
  bool can_open_properties = false;
  bool can_browse_field = false;
  const Domain::Item *active_item = nullptr;
  const Domain::Item *ground_item = nullptr;
};

namespace PropertyTargetResolver {

/**
 * Classifies the selection entries on a single tile, recognizing
 * BORDER_IS_GROUND multi-entry selections (Ground + border items only)
 * as GroundWithBorders instead of Multiple.
 */
[[nodiscard]] TileSelectionClassification classifyTileSelection(
    const Domain::Tile &tile,
    const Services::Selection::SelectionService &selection,
    const Domain::ItemDefinitionStore *item_store = nullptr);

/**
 * Canonical target resolution for a specific tile (Right-Click, BrowseTile,
 * explicit open). Honors explicit single-entity selection first, handles
 * BORDER_IS_GROUND ground+border groups, and falls back to:
 *   Spawn (if show_spawns) -> Creature (if show_creatures)
 *   -> Topmost item by render layer -> Ground.
 */
[[nodiscard]] PropertyTarget resolveForTileOpen(
    const Domain::ChunkedMap &map,
    const Services::Selection::SelectionService *selection,
    const Domain::Position &pos, const TargetResolveOptions &options = {});

/**
 * Double-click resolution preserving any existing multi-tile selection.
 * If cursor_pos is empty and show_all_floors is enabled, searches visible
 * lower floors using Core::FloorIterator offsets.
 */
[[nodiscard]] PropertyTarget resolveForDoubleClick(
    const Domain::ChunkedMap &map,
    const Services::Selection::SelectionService *selection,
    const Domain::Position &cursor_pos,
    const TargetResolveOptions &options = {});

/**
 * Resolves right-click MapContextMenu capabilities without duplicating
 * entity-lookup or BORDER_IS_GROUND rules in UI code.
 */
[[nodiscard]] ContextMenuTargetInfo resolveContextMenuCapability(
    const Domain::ChunkedMap &map,
    const Services::Selection::SelectionService *selection,
    const Domain::Position &pos, const TargetResolveOptions &options = {});

/**
 * Resolves a single SelectionEntry directly into its ABA PropertyTarget.
 */
[[nodiscard]] PropertyTarget resolveFromSelectionEntry(
    const Domain::ChunkedMap &map,
    const Domain::Selection::SelectionEntry &entry);

/**
 * Resolves an entity directly by ABA (pos, instance_id), including nested
 * container children (populating PropertyTarget::container_path).
 */
[[nodiscard]] PropertyTarget resolveByInstanceId(const Domain::ChunkedMap &map,
                                                 const Domain::Position &pos,
                                                 uint64_t instance_id);

} // namespace PropertyTargetResolver
} // namespace MapEditor::Services::Properties
