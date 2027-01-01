---
status: active
doc_kind: parity-contract
layer: [UI, Controllers, Services]
owner: UI / Properties
last_verified_commit: 8092ea9c
last_verified_date: 2027-01-01
oracle: "RME Redux"
test_targets: [ContextMenuBrushCandidatesTests, MapPropertiesAndContextUiTests]
---

# Right-Click Context Menu — RME Parity Contract

Current verified behavior of the map right-click context menu (`ImguiMapEditor/UI/Map/MapContextMenu.cpp` and `ImguiMapEditor/UI/Map/MapContextMenuHelpers.h`), replacing the superseded June 2026 "Before Fix" draft (archived if referenced externally).

---

## 1. Selection & Active Item Resolution

- When the user right-clicks a tile, `MapInputController` updates or preserves selection per current canvas mode semantics (`Paint -> RMB` on an unselected tile enters `Select` preserving the remembered brush for `Space`).
- `resolveItemActionCapabilities(...)` in `ImguiMapEditor/UI/Map/MapContextMenu.cpp` determines the active item via:
  1. Explicit `target_info.active_item` when provided, else
  2. `getActiveItem(current_tile, getTopSelectedItem(ctx.history, current_tile, position))`.
- Item metadata is always resolved safely: uses `selected_item->getType()` if cached, otherwise falls back to `client_data->getItemTypeByServerId(selected_item->getServerId())` — so map-loaded items without pre-attached `type_` still expose rotation, doors, names, and properties.

## 2. Capability-Driven Menu Actions

- **Clipboard & Selection**: Cut, Copy, Copy Position, Paste, Delete, and `Replace tiles...` (when selection is non-empty).
- **Item Actions**:
  - **Rotate**: enabled when `TileActionService::planItemRotate(...)` reports changes or `brush_controller->canRotateItemAt(...)` is true.
  - **Switch Door**: queried via `EntityBrushResolver::queryItemDoorOpenState(...)`.
  - **Properties / Browse Field / Tile Properties**: routed through `MapContextActionDispatcher` / property dialogs.
- **Brush Selection Candidates**: evaluates tile entities across ground, walls, decorations, doors, tables, carpets, doodads, creatures, spawns, houses, and raw fallback via `EntityBrushResolver`.
- **Verification**: covered by `ContextMenuBrushCandidatesTests` and `MapPropertiesAndContextUiTests`.
