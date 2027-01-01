---
status: active
doc_kind: parity-contract
layer: [Domain, IO, Services, Controllers, Presentation, UI, Application]
owner: Search / UI
last_verified_commit: 8092ea9c
last_verified_date: 2027-01-01
oracle: "REDUX-WX"
test_targets: [SearchServiceTests, SearchEnhancementsTests, SearchInteractionTests, ItemDatabaseResolverTest, MenuBarTomlTests]
---

# Search & Find — RME Redux Parity Contract

## Reference

- Oracle: `REDUX-WX` @ `7ee36a61` (`data/menubar.xml`, `source/editor/operations/search_query.*`, `source/map/missing_ground*`, `source/ui/find_item_window*`, `source/core/models/search_result_model.*`, `source/ui/result_window.cpp`).
- Primary modules in TIME:
  - **Domain**: `ImguiMapEditor/Domain/ItemType.h`, `ImguiMapEditor/Domain/HotkeyActionIds.h`, `ImguiMapEditor/Domain/Search/SearchTypes.h`, `ImguiMapEditor/Domain/Search/FindItemFilter.h`, `ImguiMapEditor/Domain/Search/SearchSessionState.h`, `ImguiMapEditor/Domain/Search/MissingGroundRules.h`
  - **IO & Resolver**: `ImguiMapEditor/IO/Loader/SourceFragments.h`, `ImguiMapEditor/IO/ItemXmlReader.cpp`, `ImguiMapEditor/IO/SrvReader.cpp`, `ImguiMapEditor/IO/Readers/DatReaderBase.cpp`, `ImguiMapEditor/IO/Protobuf/ProtobufToDatConverter.cpp`, `ImguiMapEditor/Services/ItemDefinitionResolver.cpp`, `ImguiMapEditor/Services/ClientDataService.h`, `ImguiMapEditor/Services/ClientDataService.cpp`
  - **Services**: `ImguiMapEditor/Services/Search/MissingGroundClassifier.h`, `ImguiMapEditor/Services/Search/MapSearchScanner.h`, `ImguiMapEditor/Services/Search/ItemCatalogService.h`, `ImguiMapEditor/Services/Search/SearchResultProjector.h`, `ImguiMapEditor/Services/Search/SearchResultLiveTracker.h`, `ImguiMapEditor/Services/Search/SearchSelectionOps.h`, `ImguiMapEditor/Services/Map/ItemPropertyClearService.h`, `ImguiMapEditor/Services/AppSettings.h`, `ImguiMapEditor/Services/HotkeyRegistry.cpp`
  - **Controllers**: `ImguiMapEditor/Controllers/SearchController.h`, `ImguiMapEditor/Controllers/HotkeyController.h`, `ImguiMapEditor/Controllers/WorkspaceController.h`
  - **UI & Presentation**: `ImguiMapEditor/UI/Widgets/Search/SearchSlotBadges.h`, `ImguiMapEditor/UI/Widgets/Search/SearchResultCardRenderer.h`, `ImguiMapEditor/UI/Widgets/Search/FindItemResultsView.h`, `ImguiMapEditor/UI/Widgets/Search/SearchResultsContextMenus.h`, `ImguiMapEditor/UI/Dialogs/Search/FindItemDialog.h`, `ImguiMapEditor/UI/Panels/SearchResultsPanel.h`, `ImguiMapEditor/UI/Map/MapViewCamera.h`, `ImguiMapEditor/UI/Map/MapPanel.h`, `ImguiMapEditor/Presentation/MenuBar.h`, `ImguiMapEditor/Presentation/MenuBarActionRegistrar.cpp`, `ImguiMapEditor/Presentation/Dialogs/SearchClearConfirmController.h`, `ImguiMapEditor/Presentation/Overlays/MissingGroundOverlay.h`, `ImguiMapEditor/Presentation/Overlays/SilhouetteImGuiBridge.h`, `ImguiMapEditor/Presentation/Overlays/SearchTargetPulseOverlay.h`, `ImguiMapEditor/Presentation/Overlays/OverlayManager.h`
  - **Application & Data**: `ImguiMapEditor/Application/EditorSession.h`, `ImguiMapEditor/Application/DialogContainer.h`, `ImguiMapEditor/Application/UIFactory.cpp`, `ImguiMapEditor/Application/CallbackMediator.h`, `ImguiMapEditor/Application/UiCallbackWiring.cpp`, `ImguiMapEditor/Application/SearchMediator.h`, `ImguiMapEditor/Rendering/Selection/SearchTargetSilhouetteBuilder.h`, `ImguiMapEditor/Application/Frame/RenderOrchestrator.h`, `data/menubar.toml`, `data/hotkeys.toml`

---

## Behavioral Contract

### 1. 10 + 10 Entry Points & Hotkey Symmetry
- **`Search` menu (map scope)**: `Find Item...` (`Ctrl+F`), `Find Unique`, `Find Action`, `Find Container`, `Find Writeable`, `Find Teleports`, `Find Creatures`, `Find Pickupable Items`, `Find Missing Grounds`, `Find Everything`.
- **`Selection` menu (selection scope)**: `Find Item on Selection` + `Find on Selection` submenu matching all 10 modes (including `SEARCH_ON_SELECTION_MISSING_GROUND`).
- **`Navigate -> Jump to Item...` (`Ctrl+J`)**: opens `FindItemDialog` defaulting to `Select Item`, honoring `Search Filtered`, `Search Map`, and `Select Item`.
- **`Window -> Search Results`**: opens/focuses dockable `SearchResultsPanel` (no default hotkey).
- Legacy `ADVANCED_SEARCH` (`Ctrl+Shift+F`), `QUICK_SEARCH`, and `AdvancedSearchDialog` are removed; `Ctrl+Shift+F` is bound to `REPLACE_ITEMS`.

### 2. Map Traversal & 10 Search Predicates
- **Map scope** scans populated chunks across `z = 0..15` (skipping zero-creature chunks for creature queries). **Selection scope** snapshots deduplicated tiles from `SelectionService`.
- **Container BFS**: depth cap `64`, never deduplicates distinct container instances on the same tile, tracks `parent_container_name`.
- **Categorical rules**:
  - `Find Item` / `Search Filtered`: always matches empty containers and unset teleports; unbounded filtered search.
  - `Find Container`: requires `isContainer()` (excludes `Depot`) AND `(!children.empty() || uid > 0 || aid > 0)`.
  - `Find Writeable`: non-empty instance text (`ATTR_TEXT`).
  - `Find Teleports`: requires non-zero destination OR `uid > 0 || aid > 0`.
  - `Find Creatures`: matches Monsters and NPCs; ignores spawns.
  - `Find Everything`: bitmask `UniqueId | ActionId | Container | Writeable | Teleport` with strict single-entry priority `Container > Teleport > UniqueId > ActionId > Writeable` preserving all populated tokens.
  - `Find Missing Grounds`: 9 tile role flags and 6 prioritized reasons (`Functional`, `MaskedByCarpetOrContent`, `OccludedBehindBarrier`, `InteriorWall`, `SealedPocket`, `SurroundedInterior`). Upstream void probing `(-1,0)/(0,-1)/(-1,-1)` onto `nullptr` tiles runs in **Map scope only** (skipped in Selection scope).
- Single-group results auto-expand; multi-group results sort by match count descending, then ASCII case-insensitive name.

### 3. Dual-Mode `FindItemDialog` & 37 Filters (`15 OR + 22 AND`)
- Evaluation: `(any checked OR bit matches, or all if OR == 0) AND (all checked AND bits match) AND (text query matches)`. Checking any `AND` bit excludes creature rows (`"-" ` for SID/CID).
- **15 `OR` type filters**: `Depot`, `Mailbox`, `Trash Holder`, `Container`, `Door`, `Magic Field`, `Teleport`, `Bed`, `Key`, `Podium`, `Weapon`, `Ammo`, `Armor`, `Rune`, `Creature`.
- **22 `AND` filters**: `Unpassable`, `Unmovable`, `Block Missiles`, `Block Pathfinder`, `Has Elevation`, `Floor Change`, `Full Tile`, `Readable`, `Writeable`, `Pickupable`, `Force Use`, `Dist Read`, `Rotatable`, `Hangable`, `Has Light`, `Animation`, `Always Top`, `Ignore Look`, `Has Charges`, `Client Charges`, `Decays`, `Has Speed`.
- Modes: `SearchAndSelect` (`[Search Filtered] [Search Map] [Select Item] [Cancel]`, Pattern A, persists `[search_finder]` in `config.toml`) and `ConfirmOnly` (`[OK] [Cancel]`, `include_creatures = false`).
- Wildcard tokenizer (`pre*`, `*suf`, `*sub*`), exact pure-numeric SID/CID matching without wildcards, 7-button square icon-only toolbar, virtualized `List`/`Grid` views, and RMB-release guard for double-RMB `Select Item` so `MapContextMenu` never opens on release.

### 4. Dockable `SearchResultsPanel`, Live Tracking & Atomic Clear
- Virtualized variable-height cards (`GroupHeader = 38 px`, `NormalChild = 44 px`, `ContainerChild = 74 px` with inline contents strip and `+N` overflow) using precomputed `y` offsets + `std::lower_bound`.
- Left-click switches floor and centers `MapViewCamera::centerOnTile(pos)` with exact upper-floor parallax **without changing map selection**, and arms the focused `SearchTargetPulseOverlay` golden silhouette pulse (`2.0 s` pulse -> `0.5 s` ease-out -> steady contour).
- Full explorer multi-selection (`Ctrl`, `Shift`, `Ctrl+Shift`, `Ctrl+A`, `Shift+Up/Down`, `Esc`).
- `SearchResultLiveTracker` reconciles mutated tiles incrementally in `O(mutated_tiles)` using ABA-safe `EntityInstanceToken`s (`[Removed]` status + Undo resurrection).
- `ItemPropertyClearService` + Pattern A `SearchClearConfirmController` clear AID/UID/Text/Description/Container Contents atomically via `HistoryManager`.
- `Show -> Show Missing Ground` overlay (`MissingGroundOverlay`) shares `MissingGroundClassifier` with 34x34 halo role grids and per-chunk 1024-bit mask caching.

### 5. Threading, Lifecycle & UI Contracts
- Time-sliced main-thread scans (`28 ms` first frame / `12 ms` continuation) with synchronous fork-join `ChunkWorkerPool` inside `MapSearchScanner::step()` (workers join before return).
- Per-tab `SearchSessionState` owned by `EditorSession`; jobs cancel on tab close / client unload; `ItemCatalogService` tracks `ClientDataService::getCatalogEpoch()`.
- Zero per-frame heap allocations in visible card rendering; `Verdana` 3-role typography (`Typography::ScopedFont`), ASCII-safe strings, full 16-theme support.

---

## Verification

- `SearchServiceTests`, `SearchEnhancementsTests`, `SearchInteractionTests`, `ItemDatabaseResolverTest`, `ProtobufAssetsTests`, `DatReaderTests`, `MenuBarTomlTests`.
- `python -B tools/check_arch.py` and `python -B tools/check_docs.py`.
