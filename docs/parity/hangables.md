---
status: active
doc_kind: parity-contract
layer: [Services, Rendering, Presentation]
owner: Rendering
last_verified_commit: 8092ea9c
last_verified_date: 2027-01-01
oracle: "RME Redux"
test_targets: [BrushSmoke, RenderCacheParityTests]
---

# Wall Hangings & Hook Detection — RME Parity Contract

All four discrepancies identified against RME Redux are resolved.

---

## 1. Reference Contract (RME Redux)

- Items carrying `HookSouth` / `HookEast` expose hook presence on the tile (`TILESTATE_HOOK_SOUTH` / `TILESTATE_HOOK_EAST`).
- Hangable items (`ItemFlag::IsHangable`) choose sprite `pattern_x`:
  - `1` when the tile has a South hook (`hook_south`),
  - `2` when the tile has an East hook (`hook_east`),
  - `0` otherwise (freestanding).
- Applies identically to placed items and ghost preview overlays.

---

## 2. Landed Fixes

| # | Historical Issue | Landed Fix |
| --- | --- | --- |
| 1 | OTB hook flags overwritten by DAT properties | Logical OR merge inside `ImguiMapEditor/Services/ItemDefinitionResolver.cpp` (sole source of truth for merged `Domain::ItemType` flags). |
| 2 | Swapped `hook_south` / `hook_east` in secondary client loader | Delegates directly to `ItemDefinitionResolver::resolve()`. |
| 3 | Preview overlay checked only `item->getType()` | `ImguiMapEditor/Presentation/Overlays/PreviewOverlay.cpp` falls back to `clientData->getItemTypeByServerId()`. |
| 4 | Tile renderers skipped `client_data_` fallback for ground hooks | Ground hook fallback added in `ImguiMapEditor/Rendering/Map/TileRenderer.cpp` and `ImguiMapEditor/Rendering/Passes/IngamePreviewTilePass.cpp`. |

Both cached (`renderCached()`) and dynamic (`renderDynamic()`) rendering paths resolve hooks consistently from `Domain::ItemDefinitionStore`.
