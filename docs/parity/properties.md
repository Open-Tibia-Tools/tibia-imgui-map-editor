---
status: active
doc_kind: parity-contract
layer: [Domain, IO, Services, Rendering, Presentation, UI, Application, Controllers]
owner: Properties / UI
last_verified_commit: 8092ea9c
last_verified_date: 2027-01-01
oracle: "REDUX-WX"
test_targets: [PropertiesDomainIoTests, PropertiesServiceTests, PropertyValidationTests, ContainerSessionTests, TileActionServiceTests, EntityBrushResolverTests, PropertyCoordinatorsUiTests, EntityPropertiesUiTests, ContainerPropertiesUiTests, BrowseTileUiTests, BrowseTileInspectorUiTests, BrowseFieldUiTests, PropertiesWidgetsUiTests, MapPropertiesAndContextUiTests, SlotStyleTests, PropertyFuzzTests, BulkSpawnOperationsTests]
---

# Entity, Container, Tile & Map Properties — RME Redux Parity Contract

## Reference

- Oracle: `REDUX-WX` @ `7ee36a61` (`source/editor/properties/*`, `source/ui/properties/*`, `source/ui/tile_properties/*`, `source/ui/browse_tile_window.*`, `source/ui/map/map_properties_window.*`, `source/ui/map_popup_menu.*`, `source/ui/dialogs/outfit_chooser_dialog.*`).
- Primary modules in TIME:
  - **Domain & Utils**: `ImguiMapEditor/Domain/Item.h`, `ImguiMapEditor/Domain/ItemType.h`, `ImguiMapEditor/Domain/FluidColorMap.h`, `ImguiMapEditor/Domain/MapFormatProfile.h`, `ImguiMapEditor/Domain/OtbmVersion.h`, `ImguiMapEditor/Utils/TransparentStringHash.h`, `ImguiMapEditor/Services/Properties/PositionParser.h`
  - **Services/Properties**: `ImguiMapEditor/Services/Properties/PropertyTypes.h`, `ImguiMapEditor/Services/Properties/PropertyUniquenessIndex.h`, `ImguiMapEditor/Services/Properties/PropertyTargetResolver.h`, `ImguiMapEditor/Services/Properties/PropertyCapabilityResolver.h`, `ImguiMapEditor/Services/Properties/PropertyValidator.h`, `ImguiMapEditor/Services/Properties/PropertyPlanner.h`, `ImguiMapEditor/Services/Properties/TileActionService.h`, `ImguiMapEditor/Services/Properties/ContainerEditSession.h`, `ImguiMapEditor/Services/Properties/PropertyApplier.h`, `ImguiMapEditor/Services/Properties/MapPropertyService.h`
  - **Rendering**: `ImguiMapEditor/Rendering/Tile/PodiumRenderer.h`, `ImguiMapEditor/Rendering/Tile/ItemRenderer.h`, `ImguiMapEditor/Rendering/Passes/TeleportPreviewRenderer.h`, `ImguiMapEditor/Rendering/Minimap/MinimapRenderer.h`
  - **Presentation**: `ImguiMapEditor/Presentation/Dialogs/EntityPropertiesController.h`, `ImguiMapEditor/Presentation/Dialogs/ContainerSessionActions.h`, `ImguiMapEditor/Presentation/Dialogs/BrowseFieldController.h`, `ImguiMapEditor/Presentation/Dialogs/MapPropertiesController.h`, `ImguiMapEditor/Presentation/MapContextActionDispatcher.h`
  - **UI**: `ImguiMapEditor/Core/SlotStyle.h`, `ImguiMapEditor/UI/Core/SlotChrome.h`, `ImguiMapEditor/UI/Dialogs/SetOutfitDialog.h`, `ImguiMapEditor/UI/Dialogs/Properties/EntityPropertiesWindow.h`, `ImguiMapEditor/UI/Dialogs/Properties/BrowseFieldDialog.h`, `ImguiMapEditor/UI/Dialogs/Properties/MapPropertiesDialog.h`, `ImguiMapEditor/UI/Dialogs/FeedbackModalHost.h`, `ImguiMapEditor/UI/Windows/BrowseTile/BrowseTileWindow.h`, `ImguiMapEditor/UI/PreferencesDialog.cpp`
  - **Application & Controllers**: `ImguiMapEditor/Application/PropertiesWiring.h`, `ImguiMapEditor/Application/EditorSession.h`, `ImguiMapEditor/Application/DialogContainer.h`, `ImguiMapEditor/Application/Frame/RenderOrchestrator.h`, `ImguiMapEditor/Controllers/MapInputController.h`, `ImguiMapEditor/Controllers/HotkeyController.cpp`, `ImguiMapEditor/Controllers/WorkspaceController.h`

---

## 1. Architectural Decisions & UX

1. **Unified `TileStackView` across `BrowseFieldDialog` & Dockable `BrowseTileWindow`**:
   - Shared `UI::Properties::TileStack*` suite with drag-and-drop reorder (`TME_TILE_STACK_ITEM`), `38 px` rows, `32x32` `SlotStyle`-aware wells (`Rounded` / `Sunken`), border warning accent bar, and full per-row RMB context menu.
   - **Browse Field (`BrowseFieldDialog`)**: floating non-modal popup with trimmed 4-icon toolbar (`Properties`, `Move Up`, `Move Down`, `Delete`).
   - **Tile Properties (`BrowseTileWindow`)**: dockable live inspector (`Ctrl+B`) with adaptive Narrow/Wide split (`520/540 px` hysteresis), symmetric `30 px` pane headers (no redundant top context bar or bottom footers), `CommitOnDeactivate` editing, inline Teleport `Destination [X][Y][Z]` + `[Pick]`/`[Go To]`, inline `SpawnCreaturesPanel` roster, container child thumbnails + `[+]` quick-add, and revision-gated selection focus sync.
2. **Non-Modal Floating `EntityPropertiesWindow` + `ContainerEditSession`**:
   - Capability-driven window combining orthogonal sections (e.g., `Depot + Container + AID/UID`, `Writable + Charges`, `Podium + AID/UID`).
   - Tibia backpack-stack working-tree session (`ContainerEditSession`) supporting cross-container drag-and-drop, cycle rejection, nested edits, copy/paste, and `FindItemDialog` (`only_pickupables = true`) picker — committing in **1 atomic `HistoryManager` undo entry** on `OK` and zero mutation on `Cancel`.
   - Spawn properties support `radius >= 1` (see [`../architecture/locked-product-rules.md`](../architecture/locked-product-rules.md)), Canary split-mode `Separate NPC radius`, deferred inline delete/restore toggle, and atomic commit.
3. **Teleport Eyedropper & Offscreen `15x11` Previews**:
   - `Rendering::TeleportPreviewRenderer` renders `480x352` (`15x11` tiles) offscreen `SDL_GPU` previews on demand (`Game` tab via `IngamePreviewRenderer` + `Minimap` tab via `MinimapRenderer::renderViewTo`).
   - LMB captures destination without mutating selection; RMB or `Esc` cancels picking cleanly.
4. **Backend Invariants (`BE-1`..`BE-7`)**:
   - `BE-1`: Incremental per-session `PropertyUniquenessIndex` (`UID >= 1000`, direct + nested containers) with 3-button Pattern A `[Save Anyway] [Go To Conflict] [Cancel]`.
   - `BE-2`: `Rendering::PodiumRenderer` renders typed `PodiumData` identically across cached (`tile_batch`) and dynamic (`sprite_batch`) paths.
   - `BE-4`: Distinct `float` vs `double` generic attribute types across `TileSnapshot`, `OtbmWriter`, and `OtbmFastItemParser` with save warning counts.
   - `BE-5`: `static_assert` locks (`sizeof(ItemData) <= 12`, `sizeof(Item) <= 48` on x64); lazy `ExtendedAttributes`; zero-alloc `std::string_view` lookup via `Utils::TransparentStringHash`.
   - `BE-6`: Deterministic `PropertyFuzzTests` (`seed = 0x50524F50`, 550 ops).
   - `BE-7`: Typed `UI::MapContextAction` (`std::variant`) + `Presentation::MapContextActionDispatcher` (`std::visit`).

---

## 2. Target Resolution, Qualification & Validation

- **Right-Click -> Properties**: recognizes `BORDER_IS_GROUND` (`GroundWithBorders`) and falls back `Spawn -> Creature -> Topmost item -> Ground`.
- **Double-Click on Tile**: gated by `AppSettings::doubleClickOpensProperties` (default `true`), never clears multi-tile selection.
- **Map Properties**: supported on all OTBM maps including unsaved new maps; preserves `descriptions_[1..N]` and records an undoable `MapPropertiesDelta`.
- **Orthogonal Bounds**:
  - `Action ID`: `0` or `100..65535` (hard error otherwise).
  - `Unique ID`: `0` or `1000..65535` (hard error; duplicate triggers `[Save Anyway] [Go To Conflict] [Cancel]`).
  - `Charges`: `extra_chargeable -> 65500`, `ClientCharges -> 250`, else `100` (setting `0` clears charges and syncs `subtype = 1`).
  - `Door ID`: house real doors only (excludes `Archway`, `Window`, `HatchWindow`); duplicate house door ID warns when `warnDuplicateDoorId` is enabled.
  - `Teleport Destination`: out-of-bounds = hard error; missing/blocking tile = `[Save Anyway] [Change Destination]` (`Esc` cancels safely).
  - `Text`: unbounded `std::string` up to `0xFFFE` (65,534 B); warns if exceeding `max_text_len`.
  - `Podium`: hidden on OTBM V5 (`otbmOmitsPodiumOutfit`); validated bounds `direction 0..3`, `look/mount 0..65535`, colors `0..132`, `addon 0..3`.
  - `Creature / Spawn`: `spawn_time >= 10s` globally (`MIN_SPAWN_TIME = 10`), `radius >= 1` strictly (see [`../architecture/locked-product-rules.md`](../architecture/locked-product-rules.md)).

---

## 3. Intentional Improvements Over REDUX-WX

1. Zero pointer UAF / full ABA safety via `(Position, EntityInstanceToken)`.
2. Orthogonal multi-capability composition (`Depot + Container`, `Writable + Charges`, `Podium + AID/UID`).
3. Legacy V4 mirrored generic key scrubbing and strongly typed `PodiumData` + `uint32_t duration`.
4. Safe `Esc` semantics (`Result::Cancelled`) and Pattern A CTA clusters (`tme-cta-ui`).
5. Lossless long text editing and unsaved OTBM map properties support.

---

## 4. Verification Matrix

- Headless CTest suites (`-LE gpu`): `PropertiesDomainIoTests`, `PropertiesServiceTests`, `PropertyValidationTests`, `ContainerSessionTests`, `TileActionServiceTests`, `EntityBrushResolverTests`, `PropertyCoordinatorsUiTests`, `EntityPropertiesUiTests`, `ContainerPropertiesUiTests`, `BrowseTileUiTests`, `BrowseTileInspectorUiTests`, `BrowseFieldUiTests`, `PropertiesWidgetsUiTests`, `MapPropertiesAndContextUiTests`, `SlotStyleTests`, `PropertyFuzzTests`, `BulkSpawnOperationsTests`.
- GPU CTest suites (`LABELS rendering gpu`): `IngamePreviewGlTests` and `MinimapGlTests` (native `SDL_GPU` offscreen verification of `TeleportPreviewRenderer` and `MinimapRenderer::renderViewTo`).
- Guards: `python -B tools/check_arch.py` and `python -B tools/check_docs.py`.
