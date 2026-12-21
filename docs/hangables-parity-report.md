# Parity Comparison Report: Wall Hangings & Hook Detection (Resolved)

**Status: Resolved.** All four discrepancies identified against RME Redux have been fixed in the current codebase.

---

## 1. Reference Contract (RME Redux)

- Items carrying `HookSouth` / `HookEast` expose hook presence on the tile (`TILESTATE_HOOK_SOUTH` / `TILESTATE_HOOK_EAST`).
- Hangable items (`ItemFlag::IsHangable`) choose sprite `pattern_x`:
  - `1` when the tile has a South hook (`hook_south`),
  - `2` when the tile has an East hook (`hook_east`),
  - `0` otherwise (freestanding).
- Applies identically to placed items and ghost preview overlays.

---

## 2. Resolved Bugs & Landed Fixes

| # | Historical Issue | Landed Fix |
| --- | --- | --- |
| 1 | OTB hook flags overwritten by DAT properties | Logical OR merge inside `Services/ItemDefinitionResolver.cpp` (sole source of truth for merged `Domain::ItemType` flags). |
| 2 | Swapped `hook_south` / `hook_east` in secondary client loader | `Services/SecondaryClientData.cpp` delegates directly to `ItemDefinitionResolver::resolve()`. |
| 3 | Preview overlay only checked `item->getType()` (null on unattached items) | `Presentation/Overlays/PreviewOverlay.cpp` falls back to `clientData->getItemTypeByServerId()`. |
| 4 | Tile renderers skipped `client_data_` fallback for ground hooks | Ground hook fallback added across `Rendering/Map/TileRenderer.cpp`, `Rendering/Map/TileRendererDiagonal.cpp`, and `Rendering/Passes/IngamePreviewTilePass.cpp`. |

Both VBO-cached (`renderCached()`) and dynamic (`renderDynamic()`) rendering paths resolve hooks consistently from `Domain::ItemDefinitionStore`.
