#pragma once

#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "Services/Properties/PropertyTypes.h"
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace MapEditor::Brushes {
class BrushRegistry;
} // namespace MapEditor::Brushes

namespace MapEditor::Domain {
class ChunkedMap;
class ItemDefinitionStore;
class ItemDefinition;
using ItemType = ItemDefinition;
namespace History {
class HistoryManager;
} // namespace History
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class ClientDataService;
namespace Selection {
class SelectionService;
} // namespace Selection
} // namespace MapEditor::Services

namespace MapEditor::Services::Properties {

struct TileStackSwapPlan {
  Domain::Position pos{};
  size_t index_a = 0;
  size_t index_b = 0;
  uint64_t instance_id_a = 0;
  uint64_t instance_id_b = 0;
  bool target_missing = false;
  bool blocked_by_stack_tier = false;
  std::string block_reason;
  bool has_changes = false;
};

struct TileStackMovePlan {
  Domain::Position pos{};
  uint64_t item_instance_id = 0;
  size_t from_index = 0;
  size_t target_index = 0;
  bool target_missing = false;
  bool blocked_by_ground = false;
  bool blocked_by_stack_tier = false;
  std::string block_reason;
  bool has_changes = false;
};

enum class TileDeleteKind : uint8_t {
  None = 0,
  Spawn,
  Creature,
  Ground,
  StackedItem,
};

struct TileEntityDeletePlan {
  PropertyTarget target{};
  TileDeleteKind delete_kind = TileDeleteKind::None;
  size_t item_index = 0;
  bool target_missing = false;
  bool has_changes = false;
};

struct TileFlagTogglePlan {
  Domain::Position pos{};
  Domain::TileFlag flag = Domain::TileFlag::None;
  std::string flag_label;
  bool enable = false;
  Domain::TileFlag resulting_flags = Domain::TileFlag::None;
  bool target_missing = false;
  bool blocked_by_house_pz = false;
  bool blocked_missing_ground = false;
  bool has_changes = false;
};

struct ItemRotatePlan {
  PropertyTarget target{};
  uint16_t next_server_id = 0;
  const Domain::ItemType *next_type = nullptr;
  bool target_missing = false;
  bool has_changes = false;
};

struct DoorSwitchPlan {
  PropertyTarget target{};
  uint16_t next_server_id = 0;
  bool use_wall_brush = false;
  bool prefer_locked = false;
  bool target_missing = false;
  bool has_changes = false;
};

/**
 * Pure Decide + Atomic Apply service for tile-level actions used by
 * BrowseTileWindow and MapContextMenu (stack reorder, entity delete,
 * tile flag toggle, item rotate, and door switch).
 */
namespace TileActionService {

// === Classification ===

/**
 * Canonical border-item detector matching Selection/Autoborder ownership rules:
 * checks explicit Border/Ground/OptionalBorder brush ownership, BrushRegistry
 * border metadata, and ItemDefinition::isBorder() while never misclassifying
 * ground tiles or CarpetBrush-owned items.
 */
[[nodiscard]] bool isBorderItem(
    const Domain::Item &item,
    const Domain::ItemDefinitionStore *item_store = nullptr,
    const Brushes::BrushRegistry *brushes = nullptr);

[[nodiscard]] PropertyTarget computeSurvivingTargetAfterDelete(
    const Domain::Tile *tile, const PropertyTarget &deleted) noexcept;

// === Pure Decide ===

[[nodiscard]] TileStackSwapPlan
planTileStackSwap(const Domain::ChunkedMap &map, const Domain::Position &pos,
                  size_t index_a, size_t index_b);

[[nodiscard]] TileStackMovePlan planTileStackMove(
    const Domain::ChunkedMap &map, const Domain::Position &pos,
    uint64_t item_instance_id, size_t target_index);

[[nodiscard]] TileEntityDeletePlan
planTileEntityDelete(const Domain::ChunkedMap &map,
                     const PropertyTarget &target);

[[nodiscard]] TileFlagTogglePlan
planTileFlagToggle(const Domain::ChunkedMap &map, const Domain::Position &pos,
                   Domain::TileFlag flag, std::string_view flag_label = "");

[[nodiscard]] ItemRotatePlan
planItemRotate(const Domain::ChunkedMap &map, const PropertyTarget &target,
               const Domain::ItemDefinitionStore *item_store,
               bool backwards = false);

[[nodiscard]] DoorSwitchPlan
planDoorSwitch(const Domain::ChunkedMap &map, const PropertyTarget &target,
               const Brushes::BrushRegistry *brushes,
               const Services::ClientDataService *client_data = nullptr,
               bool prefer_locked = false);

// === Atomic Apply (Map-Level) ===

[[nodiscard]] PropertyApplyResult applyTileStackSwap(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    Services::Selection::SelectionService *selection,
    const TileStackSwapPlan &plan);

[[nodiscard]] PropertyApplyResult applyTileStackMove(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    Services::Selection::SelectionService *selection,
    const TileStackMovePlan &plan);

[[nodiscard]] PropertyApplyResult applyTileEntityDelete(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    Services::Selection::SelectionService *selection,
    const TileEntityDeletePlan &plan);

[[nodiscard]] PropertyApplyResult applyTileFlagToggle(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    Services::Selection::SelectionService *selection,
    const TileFlagTogglePlan &plan);

[[nodiscard]] PropertyApplyResult applyItemRotate(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    Services::Selection::SelectionService *selection,
    const ItemRotatePlan &plan);

[[nodiscard]] PropertyApplyResult applyDoorSwitch(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    Services::Selection::SelectionService *selection,
    const DoorSwitchPlan &plan, Brushes::BrushRegistry *brushes = nullptr,
    const Domain::ItemDefinitionStore *item_store = nullptr);

// === Atomic Apply (Session-View Overloads) ===

[[nodiscard]] PropertyApplyResult
applyTileStackSwap(Core::IMapDocumentView &document,
                   Core::ISessionHistoryView &history_view,
                   const TileStackSwapPlan &plan);

[[nodiscard]] PropertyApplyResult
applyTileStackMove(Core::IMapDocumentView &document,
                   Core::ISessionHistoryView &history_view,
                   const TileStackMovePlan &plan);

[[nodiscard]] PropertyApplyResult
applyTileEntityDelete(Core::IMapDocumentView &document,
                      Core::ISessionHistoryView &history_view,
                      const TileEntityDeletePlan &plan);

[[nodiscard]] PropertyApplyResult
applyTileFlagToggle(Core::IMapDocumentView &document,
                    Core::ISessionHistoryView &history_view,
                    const TileFlagTogglePlan &plan);

[[nodiscard]] PropertyApplyResult
applyItemRotate(Core::IMapDocumentView &document,
                Core::ISessionHistoryView &history_view,
                const ItemRotatePlan &plan);

[[nodiscard]] PropertyApplyResult
applyDoorSwitch(Core::IMapDocumentView &document,
                Core::ISessionHistoryView &history_view,
                const DoorSwitchPlan &plan,
                Brushes::BrushRegistry *fallback_brushes = nullptr,
                const Domain::ItemDefinitionStore *fallback_store = nullptr);

} // namespace TileActionService

using TileActionService::isBorderItem;

} // namespace MapEditor::Services::Properties
