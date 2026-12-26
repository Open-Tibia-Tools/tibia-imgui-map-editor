#pragma once

#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/Position.h"
#include "Services/Properties/ContainerEditSession.h"
#include "Services/Properties/PropertyPlanner.h"
#include "Services/Properties/PropertyTypes.h"
#include "Services/Properties/TileActionService.h"
#include <cstddef>
#include <cstdint>
#include <optional>

namespace MapEditor::Domain {
class ChunkedMap;
class ItemDefinitionStore;
namespace History {
class HistoryManager;
} // namespace History
} // namespace MapEditor::Domain

namespace MapEditor::Services::Selection {
class SelectionService;
} // namespace MapEditor::Services::Selection

namespace MapEditor::Services::Properties::PropertyApplier {

// === Pure Map-Level Apply Overloads (Entity Properties & Containers) ===

[[nodiscard]] PropertyApplyResult
applyItemEdit(Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
              Services::Selection::SelectionService *selection,
              const ItemPropertyPlan &plan,
              const Domain::ItemDefinitionStore *item_store = nullptr);

[[nodiscard]] PropertyApplyResult applyCreatureEdit(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    Services::Selection::SelectionService *selection,
    const CreaturePropertyPlan &plan);

[[nodiscard]] PropertyApplyResult
applySpawnEdit(Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
               Services::Selection::SelectionService *selection,
               const SpawnPropertyPlan &plan);

// Immediate single-step container helpers (dockable inspector)
[[nodiscard]] PropertyApplyResult addContainerItem(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    const Domain::Position &pos, uint64_t container_instance_id,
    uint16_t server_id, const Domain::ItemDefinitionStore *item_store = nullptr,
    std::optional<size_t> insert_index = std::nullopt);

[[nodiscard]] PropertyApplyResult removeContainerItem(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    const Domain::Position &pos, uint64_t container_instance_id,
    size_t child_index);

[[nodiscard]] PropertyApplyResult moveContainerItem(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    const Domain::Position &pos, uint64_t src_container_instance_id,
    size_t src_index, uint64_t dst_container_instance_id, size_t dst_index,
    const Domain::ItemDefinitionStore *item_store = nullptr);

// FE-5 atomic ContainerEditSession commit
[[nodiscard]] PropertyApplyResult applyContainerSessionCommit(
    Domain::ChunkedMap &map, Domain::History::HistoryManager *history,
    const ContainerEditSession &session);

// === Session-View Overloads (guarantee notifyTilesMutated on commit) ===

[[nodiscard]] PropertyApplyResult
applyItemEdit(Core::IMapDocumentView &document,
              Core::ISessionHistoryView &history_view,
              const ItemPropertyPlan &plan);

[[nodiscard]] PropertyApplyResult
applyCreatureEdit(Core::IMapDocumentView &document,
                  Core::ISessionHistoryView &history_view,
                  const CreaturePropertyPlan &plan);

[[nodiscard]] PropertyApplyResult
applySpawnEdit(Core::IMapDocumentView &document,
               Core::ISessionHistoryView &history_view,
               const SpawnPropertyPlan &plan);

[[nodiscard]] PropertyApplyResult addContainerItem(
    Core::IMapDocumentView &document, Core::ISessionHistoryView &history_view,
    const Domain::Position &pos, uint64_t container_instance_id,
    uint16_t server_id, std::optional<size_t> insert_index = std::nullopt);

[[nodiscard]] PropertyApplyResult removeContainerItem(
    Core::IMapDocumentView &document, Core::ISessionHistoryView &history_view,
    const Domain::Position &pos, uint64_t container_instance_id,
    size_t child_index);

[[nodiscard]] PropertyApplyResult moveContainerItem(
    Core::IMapDocumentView &document, Core::ISessionHistoryView &history_view,
    const Domain::Position &pos, uint64_t src_container_instance_id,
    size_t src_index, uint64_t dst_container_instance_id, size_t dst_index);

[[nodiscard]] PropertyApplyResult
applyContainerSessionCommit(Core::IMapDocumentView &document,
                            Core::ISessionHistoryView &history_view,
                            const ContainerEditSession &session);

// Re-export tile-level action appliers from TileActionService.
using TileActionService::applyDoorSwitch;
using TileActionService::applyItemRotate;
using TileActionService::applyTileEntityDelete;
using TileActionService::applyTileFlagToggle;
using TileActionService::applyTileStackMove;
using TileActionService::applyTileStackSwap;

} // namespace MapEditor::Services::Properties::PropertyApplier
