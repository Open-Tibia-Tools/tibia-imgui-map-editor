# Entity, Container, Tile & Map Properties — RME Redux Parity Report

## Reference
- **Authoritative RME Redux Reference**: `E:\Github\REDUX-WX` @ commit `7ee36a61` (branch `refactor/pre-migration-option-b`).
  - Core property validation & applier: `source/editor/properties/property_validation.{h,cpp}`, `source/editor/properties/property_applier.{h,cpp}`
  - Modal properties dialogs: `source/ui/properties/{object_properties_base,item_properties_window,container_properties_window,depot_properties_window,podium_properties_window,splash_properties_window,writable_properties_window,creature_properties_window,spawn_properties_window,property_validator}.{h,cpp}`
  - Dockable tile inspector: `source/ui/tile_properties/{tile_properties_panel,item_property_panel,container_property_panel,depot_property_panel,door_property_panel,teleport_property_panel,creature_property_panel,spawn_property_panel}.{h,cpp}`, `source/ui/tile_properties/custom_property_panel.h`
  - Browse Field popup, Map Properties & context menu: `source/ui/browse_tile_window.{h,cpp}`, `source/ui/map/map_properties_window.{h,cpp}`, `source/ui/map_popup_menu.{h,cpp}`
  - Outfit chooser & palette: `source/game/outfit.h`, `source/game/outfit_colors.{h,cpp}`, `source/ui/controls/outfit_color_palette.{h,cpp}`, `source/ui/dialogs/outfit_chooser_dialog.{h,cpp}`
- **Target Modules in TME (`ImguiMapEditor/`)**:
  - **Domain & Utils**: `Domain/Item.{h,cpp}` (`PodiumData`, `uint32_t duration`, compact `ItemData`/`Item`), `Domain/ItemType.h` (`hasCharges()`, `containerSize()`, `ItemFlag::WriteOnce`), `Domain/FluidColorMap.h` (`kValidFluidTypes` 22 canonical fluids), `Domain/MapFormatProfile.h` (`MapContainerFormat`), `Domain/OtbmVersion.h` (`otbmSupportsNativeTier`, `otbmSupportsAttributeMap`, `otbmSupportsClassificationTiers`, `otbmOmitsPodiumOutfit`), `Domain/History/{HistoryEntry,HistoryManager,MapMetadataDeltas,TileSnapshot}`, `Utils/TransparentStringHash.h`, `Utils/PositionParser.{h,cpp}`
  - **IO & Metadata Resolver**: `IO/Otbm/{OtbmFastItemParser,OtbmWriterItems,OtbmWriter,OtbmWriterEntry}`, `IO/{ItemXmlReader,SrvReader,SecReader}`, `IO/Readers/DatReaderBase.cpp`, `IO/Protobuf/ProtobufToDatConverter.cpp`, `Services/ItemDefinitionResolver.cpp`, `Services/Map/MapSavingService.{h,cpp}`, `Services/AppSettings.{h,cpp}`
  - **Services/Properties**: `PropertyTypes.h`, `PropertyUniquenessIndex.{h,cpp}` (`BE-1`), `PropertyTargetResolver.{h,cpp}`, `PropertyCapabilityResolver.{h,cpp}`, `PropertyValidator.{h,cpp}`, `PropertyPlanner.{h,cpp}`, `TileActionService.{h,cpp}`, `ContainerEditSession.{h,cpp}` (`FE-5`), `PropertyApplier.{h,cpp}`, `MapPropertyService.{h,cpp}`
  - **Rendering (`BE-2`)**: `Rendering/Tile/PodiumRenderer.{h,cpp}`, `Rendering/Tile/ItemRenderer.{h,cpp}`
  - **Presentation**: `Presentation/Dialogs/{EntityPropertiesController,ContainerSessionActions,BrowseFieldController,MapPropertiesController}.{h,cpp}`, `Presentation/MapContextActionDispatcher.{h,cpp}` (`BE-7`)
  - **UI**:
    - Shared Property Widgets: `UI/Widgets/Properties/{PropertyHeaderWidget,PropertyFormWidgets,ItemPropertySections,CreatureSpawnSections,ContainerGridWidget,TeleportPreviewWidget}.{h,cpp}`
    - Shared Outfit Picker: `UI/Widgets/Outfit/{OutfitPaletteRenderer,OutfitCatalogBrowser,OutfitPickerWidget}.{h,cpp}`, `UI/Dialogs/SetOutfitDialog.{h,cpp}`
    - Floating Windows & Dialogs: `UI/Dialogs/Properties/{EntityPropertiesWindow,BrowseFieldDialog,MapPropertiesDialog}.{h,cpp}`, `UI/Dialogs/ConfirmationDialog.{h,cpp}`
    - Dockable Tile Inspector: `UI/Windows/BrowseTile/{BrowseTileWindow,ItemsListRenderer,SpawnCreatureRenderer,TileEntityInspector}.{h,cpp}`
    - Map Context Menu & Preferences: `UI/Map/{MapContextAction.h,MapContextMenu*,MapPanel*}`, `UI/PreferencesDialogEditorSections.cpp`
  - **Application & Controllers**: `Application/PropertiesWiring.{h,cpp}`, `Application/EditorSession.{h,cpp}`, `Application/DialogContainer.h`, `Application/Frame/RenderOrchestrator.{h,cpp}`, `Application/CallbackMediator*.cpp`, `Application/MapOperationHandler.cpp`, `Controllers/{MapInputController,HotkeyController,WorkspaceController}.{h,cpp}`

---

## 1. Architectural Decisions & Enhancements

### UX & Window Separation
1. **Separate Non-Modal `BrowseFieldDialog` Popup vs Dockable `BrowseTileWindow` Live Inspector**:
   - **Browse Field (`UI::BrowseFieldDialog` + `Presentation::BrowseFieldController`)**: mirrors RME Redux's dedicated `BrowseTileWindow` popup (Right-Click `Browse Field`). Displays a compact, focused item-stack popup (`Move Up`, `Move Down`, `Properties`, `Select RAW`, `Switch Door`, `Rotate`, `Delete`) without forcing open or mutating the dockable side inspector.
   - **Tile Properties (`UI::BrowseTileWindow` + `TileEntityInspector`)**: dockable live inspector (`Window -> Tile Properties`, Right-Click `Tile Properties`, `Ctrl+B`) that follows single-tile selection, supports deferred `selectEntityByInstanceId(...)` targeting, edits tile flags/stack/entities live with **commit-on-deactivation** (typing `"1234"` commits in exactly **1** undo step on Enter/focus-loss instead of 4 keystroke entries), syncs automatically after external Undo/Redo via map revision/epoch, and resets cleanly on tile change or `setMap(nullptr)`.
2. **Non-Modal Floating `EntityPropertiesWindow` with `FE-5` Tibia-Style Stacked Container Column**:
   - Built on `ImGui::Begin(...)` (never `BeginPopupModal`) so mappers can freely pan/zoom the viewport, inspect surrounding tiles, pick teleport targets on the map (`FE-3`), or open `FindItemDialog`.
   - **Unified orthogonal layout**: replaces Redux's 8 separate modal classes with one composable capability-driven window. Any item displaying orthogonal capabilities (e.g., `Depot + Container + AID/UID`, `Writable + Charges`, `Podium + AID/UID`) renders every applicable section without losing controls.
   - **`FE-5` Tibia Backpack-Stack (`Services::Properties::ContainerEditSession`)**: when inspecting a container (or depot with volume), `EntityPropertiesWindow` opens a 2-column layout with item properties on the left and a Tibia-client-style stacked container column on the right (`open_containers_` with root `{}` at top and opened nested bags stacked below in parent-first order).
   - **Working-tree transaction model**: `ContainerEditSession` deep-clones the root container while preserving every surviving node's `original_instance_id` across intra-container reorders, cross-container drag-and-drop moves (with ancestor->descendant cyclic-move rejection and capacity enforcement), nested child property edits, copy/paste contents, and exclusive `FindItemDialog` (`ActionSet::ConfirmOnly`) picker additions. Clicking **OK** commits the entire tree in **1 atomic `ActionType::Properties` undo entry** (preserving surviving ABA tokens and minting fresh unique tokens for newly added/pasted items); clicking **Cancel** or closing rolls back with **zero** map mutation and **zero** undo entries.
3. **`FE-3` Teleport Eyedropper & Live 3x3 Destination Preview**:
   - `TeleportPreviewWidget` renders a `96x96 px` (`3x3` tiles @ `32 px`) cached-sprite preview centered on the destination with a live status pill (`Walkable`, `Blocking`, `Void`, `Out of Bounds`, `Unset`), a `Go To` button (centers viewport on destination without closing `EntityPropertiesWindow`), a clipboard coordinate paste button powered by `Utils::parsePositionString` (Lua table, JSON, CSV, `Position(x,y,z)`, slash/semicolon/range formats), and a **`Pick on Map`** eyedropper toggle.
   - While picking is active, `renderTeleportPickBanner` displays a compact floating status banner; **LMB** on the map captures the clicked tile without modifying map selection, and **RMB** or **Esc** cancels picking without opening `MapContextMenu` or closing `EntityPropertiesWindow`.

### Backend & Rendering Architecture (`BE-1`..`BE-7`)
| Code | Feature | Contract & Implementation |
| --- | --- | --- |
| **`BE-1`** | Incremental Map-Wide Unique ID Index | `Services::Properties::PropertyUniquenessIndex` owned per `EditorSession`. Lazily built on demand (`ensureBuilt`), tracks all `UID >= 1000` across direct tile items AND recursive container children, updates incrementally in `O(items-on-tile)` via `EditorSession::notifyTilesMutated()`, `undo()`, and `redo()`, and invalidates on bulk loads/cleanups. Conflicts trigger a 3-button Pattern A warning `[Save Anyway] [Go To Conflict] [Cancel]` that jumps directly to the conflicting tile without closing `EntityPropertiesWindow`. |
| **`BE-2`** | Pixel-Identical Podium Rendering | `Rendering::PodiumRenderer` resolves typed `Domain::PodiumData` into effective `Domain::Outfit` (including mount-only promotion when `show_outfit == false` or `look_type == 0` with `show_mount == true`), applies `prior_elevation + item_elevation`, and queues quads through `CreatureRenderer` from `ItemRenderer` in **both** cached (`tile_batch`) and dynamic (`sprite_batch`) paths. |
| **`BE-4`** | Distinct `Float32` vs `Double64` OTBM Attrs + Save Warning | `ExtendedAttributes::AttributeValue` distinguishes `float` (`WireAttrType::Float = 3`, 4 bytes) from `double` (`WireAttrType::Double = 5`, 8 bytes) bit-for-bit across `TileSnapshot`, `OtbmWriter`, and `OtbmFastItemParser`. Out-of-range generic attributes increment `OtbmWriteResult::invalid_generic_attrs`, propagated via `MapSavingService` to `MapOperationHandler` as a non-fatal save warning notification. |
| **`BE-5`** | Compact `Item` Layout & Transparent Lookup | Permanent `static_assert` locks (`sizeof(ItemData) <= 12`, `sizeof(Item) <= 48` on x64). `ExtendedAttributes` allocates lazily and releases when empty; `GenericAttributeMap` uses `Utils::TransparentStringHash`/`Equal` for zero-alloc `std::string_view` queries; typed `PodiumData` & `uint32_t duration` never pollute `generic_attributes`. |
| **`BE-6`** | Deterministic Property Fuzzer | `ImguiMapEditor/Tests/PropertyFuzzTests.cpp` (`seed = 0x50524F50`, 550 seeded operations, `< 500 ms` headless) exercising all orthogonal item/creature/spawn edits, recursive `ContainerEditSession` commits & rollbacks, interleaved Undo/Redo, incremental `PropertyUniquenessIndex` parity, and OTBM V1..V5 round-trips. |
| **`BE-7`** | Typed Context Menu Dispatch | `UI::MapContextAction` (`std::variant` of strongly typed action structs) + `Presentation::MapContextActionDispatcher` (`std::visit`) replace 18 legacy proxy `std::function` callbacks on `MainWindow` and `CallbackMediator`. |

---

## 2. Target Resolution & Qualification Parity

### A. Entry Points & Target Resolution (`PropertyTargetResolver`)
| Entry Point | Target Selection Contract |
| --- | --- |
| **Right-Click -> Properties** | Disabled when multiple tiles are selected (`unique_tiles > 1`) or multiple unrelated entities are selected on the tile. Recognizes **`BORDER_IS_GROUND`** multi-entry selections (`Ground + border-layer items only` -> `TileSelectionClassification::GroundWithBorders`) and enables `Properties` targeting the ground item. Single explicit entity selection beats visible Spawn/Creature; otherwise falls back to `Spawn (if show_spawns) -> Creature (if show_creatures) -> Topmost item by render layer -> Ground`. |
| **Double-Click on Tile** | Gated by `AppSettings::doubleClickOpensProperties` (default `true`, configurable in `Preferences -> Properties`). Resolves the cursor tile **without clearing an active multi-tile selection**. When cursor tile is empty and `show_all_floors == true`, scans visible lower floors using exact `Core::FloorIterator` upper-floor parallax offsets. |
| **Browse Field (Right-Click -> `Browse Field`)** | Opens separate non-modal `BrowseFieldDialog` popup for the clicked tile with the active item pre-selected by `EntityInstanceToken` (does not open dockable `BrowseTileWindow`). |
| **Tile Properties (`Window -> Tile Properties` / Right-Click -> `Tile Properties` / `Ctrl+B`)** | Opens/focuses dockable `BrowseTileWindow` live inspector and queues deferred `selectEntityByInstanceId(...)` without opening `BrowseFieldDialog`. |
| **Map Properties (`Map -> Properties...`)** | Opens `MapPropertiesDialog` (`MapPropertyService` + `MapPropertiesController`). Supported on all OTBM maps **including unsaved new maps with empty filename** (checks `MapFormatProfile::container_format == MapContainerFormat::Otbm`, rejecting SEC maps cleanly). Preserves `descriptions_[1..N]` untouched and records a single undoable `MapPropertiesDelta`. |

### B. Orthogonal Item Capability Qualification (`PropertyCapabilityResolver`)
| Capability / Section | Qualification Rule | Notes & Version Gates |
| --- | --- | --- |
| **Action ID / Unique ID** | Always enabled on every item | `0` (unset) or `100..65535` (AID) / `1000..65535` (UID). Edits scrub stale V4 mirrored keys (`aid`, `uid`, `text`, `desc`, `tier`, `charges`). |
| **Fluid / Splash** | `type->isFluidContainer() \|\| type->isSplash()` | Excludes stackable count; exposes all **22** canonical fluids (`Domain::kValidFluidTypes`) + `None` (`LIQUID_NONE`). |
| **Charges** | `type->hasCharges() \|\| item.getCharges() > 0` | Max limit precedence: `extra_chargeable` -> `65500`, `ClientCharges` -> `250`, otherwise `100`. Setting `charges == 0` clears charges and synchronizes `subtype = 1` (non-stackable); non-zero syncs `subtype = charges`. |
| **Stackable Count** | `type->isStackable() && !isFluidOrSplash()` | Range `1..100` (when not superseded by Charges/Fluid). |
| **Tier** | `otbmSupportsNativeTier(otbm_ver)` (`V1..V4`, omitted on `V5`) AND `otbmSupportsClassificationTiers(major, minor)` (`OTB >= 3.60`) AND `(classification > 0 \|\| isWeapon() \|\| isArmor() \|\| item.getTier() > 0)` | Native `OTBM_ATTR_TIER (41)` serialized on V1..V4 and omitted on V5. |
| **Depot** | `type->isDepot() \|\| item.getDepotId() > 0` | Coexists orthogonally with `Container` when `type->containerSize() > 0` (fixes Redux losing depot or container fields). |
| **Container** | `type->isContainer() \|\| (type->isDepot() && volume > 0) \|\| !children.empty()` | Unknown-type container falls back to volume `20`; respects `max(volume, child_count)` so overfull OTBM maps never clip children. |
| **House Door ID** | `is_door && is_real_door && tile->isHouseTile()` | `resolveIsRealDoor()` consults `BrushRegistry` `WallBrush` door metadata to **exclude `Archway`, `Window`, and `HatchWindow`** from house door ID editing. |
| **Teleport Destination** | `type->isTeleport() \|\| item.getTeleportDestination() != nullptr` | Editing `action_id` on an unset teleport never materializes `(0, 0, 0)`. Supports explicit Clear (`std::nullopt`), `FE-3` Eyedropper, `3x3` preview, and `Go To`. |
| **Writable / Readable Text** | `can_read_text \|\| can_write_text \|\| allow_dist_read \|\| !item.getText().empty()` | Unbounded `std::string` editing (`>255 B` and `>4096 B` lossless up to OTBM limit `65534 B`). Clearing preexisting text on a non-writable item downgrades `shows_text_section` to `false`. |
| **Podium Outfit & Mount** | `type->isPodium() \|\| item.hasPodiumOutfit()` | Uses shared `OutfitPickerWidget` (reused by `SetOutfitDialog`). Editing only `action_id` on a fresh podium does not materialize `PodiumData`. Displays format warning on OTBM V5 (`otbmOmitsPodiumOutfit(V5)`). |
| **Creature Properties** | `PropertyTargetKind::Creature` | `spawn_time` `1..86400` s, `direction` `0..3` (`N/E/S/W`). |
| **Spawn Properties** | `PropertyTargetKind::Spawn` | `radius` `1..Config::Spawn::MAX_RADIUS` (`30`). Split-spawn maps (`SplitMonsterNpc`) expose `npc_radius` (`0..30`, `nullopt` preserves existing); unified maps hide `npc_radius` and normalize stale `npc_radius` to `0` on applied shrinks while keeping unchanged edits a true no-op. |

---

## 3. Validation Parity Contract (`PropertyValidator`)

| Field / Entity | Severity | Condition | Behavior / Dialog Buttons |
| --- | --- | --- | --- |
| **Action ID** | Error (blocks save) | `aid != 0 && (aid < 100 \|\| aid > 65535)` | Inline validation banner; commit blocked |
| **Unique ID** | Error (blocks save) | `uid != 0 && (uid < 1000 \|\| uid > 65535)` | Inline validation banner; commit blocked |
| **Unique ID (`BE-1`)** | Warning (confirm) | `uid >= 1000` already owned by another item/nested child on map | 3-button Pattern A: **`[Save Anyway] [Go To Conflict] [Cancel]`** (`Esc` -> safe `Cancel`) |
| **Tier** | Error (blocks save) | `tier < 0 \|\| tier > 255` | Inline validation banner; commit blocked |
| **Door ID** | Error (blocks save) | `door_id > 255` | Inline validation banner; commit blocked |
| **Door ID Duplicate** | Warning (confirm) | `warnDuplicateDoorId && door_id > 0` matches another door in same house (`door_id == 0` never warns) | 3-button Pattern A: **`[Save Anyway] [Go To Conflict] [Cancel]`** |
| **Teleport Destination** | Error (blocks save) | Destination outside map bounds or `> Config::Map::MAX_SIZE` | Inline validation banner; commit blocked |
| **Teleport Destination** | Warning (confirm) | Target tile is missing (`nullptr` void) or `tile->isBlocking()` | 2-button Pattern A: **`[Save Anyway] [Change Destination]`** (`Esc` -> safe cancel, never saves!) |
| **Text Length** | Error (blocks save) | `text.size() >= 0xFFFF` (exceeds OTBM u16 string limit `65534`) | Inline validation banner; commit blocked |
| **Text Length** | Warning (confirm) | `(can_read_text \|\| can_write_text) && max_text_len > 0 && text.size() > max_text_len` | 2-button Pattern A: **`[Save Anyway] [Cancel]`** |
| **Podium Fields** | Error (blocks save) | `direction > 3`, `look_type/look_mount > 65535`, any color `> 132` (`133` Tibia palette colors `0..132`), or `addon > 3` | Inline validation banner; commit blocked |
| **Creature** | Error (blocks save) | `spawn_time` outside `1..86400` or `direction` outside `0..3` | Inline validation banner; commit blocked |
| **Spawn** | Error (blocks save) | `radius` outside `1..max_radius` or split `npc_radius` outside `0..max_radius` | Inline validation banner; commit blocked |

---

## 4. Intentional Bug Fixes & Improvements Over RME Redux

1. **Zero Pointer UAF / Full ABA Safety**: All property windows, controllers, inspectors, and container sessions reference targets by `(Position, EntityInstanceToken)` rather than raw `Item*`/`Creature*`/`Spawn*` pointers. Deleting and immediately recreating an identical entity at the same coordinate mints a strictly distinct `EntityInstanceToken`, causing open windows to auto-close safely on `map_mutation_epoch` change instead of mutating the wrong entity or crashing.
2. **Orthogonal Multi-Capability Items**: Unlike Redux's single-dispatch modal hierarchy (`if depot ... else if container ...`), items that combine capabilities (e.g., `Depot + Container`, `Writable + Charges`, `Podium + AID/UID`) expose all applicable fields simultaneously.
3. **Zero-Stale-Metadata Cleanups**:
   - Editing an item scrubs legacy V4 mirrored generic keys (`"aid"`, `"uid"`, `"text"`, `"desc"`, `"tier"`, `"charges"`) while preserving legitimate custom attributes (including `BE-4` distinct `Float32` vs `Double64` values) and `uint32_t Duration > 65535`.
   - Clearing `charges -> 0` on non-stackable chargeable items cleanly resets `subtype = 1`, and `Services::ItemFactory::create()` synchronizes `subtype = charges` for non-zero charges on non-stackable items (caught by `BE-6` `PropertyFuzzTests`, preventing stale subtype mismatches on OTBM reload).
   - `PodiumData` is stored as a strongly typed optional field on `ExtendedAttributes` rather than string-mangled `"podium_*"` generic attributes.
4. **Safe `Esc` & Pattern A Confirmation Semantics**: Pressing `Esc` in `ConfirmationDialog` always returns `Result::Cancelled` (never accidentally accepting `"Save Anyway"` on `InvalidTeleportDest` or `DuplicateUniqueId`).
5. **Lossless Long Text & Unsaved-Map Properties**: Text buffers use `std::string` (`imgui_stdlib.h`) with no 255 B or 4096 B truncation, and `Map Properties` works on brand-new unsaved OTBM maps (checking `MapContainerFormat::Otbm` rather than filename extension) while preserving `descriptions_[1..N]`.
6. **Complete Legacy Retirement (Wave 5)**: Deleted all superseded legacy modules (`Services/Map/EntityPropertyService.{h,cpp}`, `UI/Dialogs/Properties/{BasePropertiesDialog.h,ItemPropertiesDialog.*,CreaturePropertiesDialog.*,SpawnPropertiesDialog.*}`, `UI/Widgets/Properties/{PropertyPanelRenderer.*,PropertyWidgets.*,PodiumPropertySection.*}`, `UI/Dialogs/SetOutfitDialogInternal.h`, obsolete `Domain::otbmSupportsTier()`, and legacy test targets) leaving zero dual shims or dead code.

---

## 5. Preferences & Session Lifecycle Safety

- **Preferences (`UI/PreferencesDialogEditorSections.cpp` -> `Services/AppSettings`)**:
  - `Double-click opens Properties` (`doubleClickOpensProperties`, default `true`)
  - `Warn on duplicate house Door ID` (`warnDuplicateDoorId`, default `true`)
  - `Large container icons (32px)` (`useLargeContainerIcons`, default `true`)
- **Multi-Tab & Session Lifecycle (`Application/PropertiesWiring`)**:
  - Every properties controller (`EntityPropertiesController`, `BrowseFieldController`, `MapPropertiesController`) is bound to `SessionID` and cancelled cleanly via `cancelForSession()` / `cancelAll()` on tab switch, tab close, session destruction, map reload, and client unload.
  - `EntityPropertiesController` tracks exclusive `FindItemDialog` picker ownership so opening `Find Item` (`Ctrl+F`) elsewhere cannot inject items into a container session.

---

## 6. Test Verification Matrix

| Test Target | Labels | Coverage Summary |
| --- | --- | --- |
| **`PropertiesDomainIoTests`** | `core io items` | `BE-5` `sizeof(ItemData) <= 12` & `sizeof(Item) <= 48` locks, `BE-4` distinct `float`/`double` OTBM V4 wire types (`3` vs `5`) & `TileSnapshot` bit-exact round-trip + `invalid_generic_attrs` propagation, `uint32_t Duration > 65535` & typed `PodiumData` V1..V5 OTBM + `TileSnapshot` round-trips, `ItemDefinitionResolver` (`WRITABLE` vs `WRITABLE_ONCE`, `classification`, `writeable="0"`, `readable="1" maxtextlen="0"`, `hasCharges()`, `containerSize()`), 22 canonical fluids, `MapContainerFormat::Sec`, `AppSettings` round-trip, `HistoryEntry` revision bump & `MapPropertiesDelta` undo/redo. |
| **`PropertiesServiceTests`** | `core services` | `Utils::parsePositionString` (all formats + OOB), `PropertyTargetResolver` (`BORDER_IS_GROUND`, single/multi-tile, lower-floor double-click parallax, recursive `container_path`), `PropertyCapabilityResolver` (Depot+Container, 65500/250/100 charge precedence, splash exclusion, `WallBrush` Archway/Window/HatchWindow exclusion, OTBM/OTB tier & V5 podium gates), `BE-1` `PropertyUniquenessIndex`, `PropertyValidator` (all error/warning rules & labels), `PropertyPlanner`/`PropertyApplier`/`TileActionService` (charges=0 sync, V4 key scrub, spawn cache invalidation, stack swap, rotate, door switch, house-PZ lock), `FE-5` `ContainerEditSession` (stack remap, cross-container move, cycle rejection, copy/paste, atomic 1-undo commit & Cancel rollback), `MapPropertyService` (unsaved OTBM vs SEC). |
| **`PropertiesUiControllerTests`** | `core services ui` | 3-button Pattern A `ConfirmationDialog` + safe `Esc`, `EntityPropertiesWindow` + `EntityPropertiesController` (Item/Creature/Spawn, hard-error blocking, ABA auto-close, `cancelIfSession`), `FE-5` Tibia backpack-stack UI workflow (rollback vs atomic commit + exclusive `FindItemDialog` picker), `FE-3` Teleport Eyedropper (`Esc`, LMB pick, `Go To`, safe-Esc `InvalidTeleportDest`), `BE-1` UID conflict `[Go To Conflict]` & `[Save Anyway]`, `BrowseFieldDialog` + `BrowseFieldController`, `MapPropertiesDialog` + `MapPropertiesController`, Wave 4 `BrowseTileWindow` (`setMap(nullptr)` reset, tile-change reset, commit-on-deactivation 1-undo typing, deferred `instance_id`), `BE-7` `MapContextActionDispatcher`, `EditorSession` UID index & `MapInputController` hooks, plus migrated legacy parity regressions (Creature/Spawn `EntityInstanceToken` self-assign/copy, zero-alloc plain traversal, `>4096 B` lossless text, fresh podium/teleport AID-only no-materialize, PZ-requires-ground, ground-delete selection clearing). |
| **`PropertyFuzzTests`** (`BE-6`) | `core services io` | Deterministic headless PRNG fuzzer (`seed = 0x50524F50`, 550 randomized steps, `< 500 ms`) across all orthogonal capabilities (AID, UID, Charges 0/non-zero, Count, all 22 fluids, Tier, Door, Teleport, Depot, Writable, Podium, Creature, Spawn), recursive `ContainerEditSession` commits & rollbacks + cyclic-move rejection, interleaved `HistoryManager::undo()`/`redo()`, incremental `PropertyUniquenessIndex` vs fresh rebuild 100% parity, zero stale `"podium_*"`/mirrored V4 keys, unique non-zero `EntityInstanceToken`s, no-op immutability, and OTBM V1..V5 round-trips (incl. `uint32_t Duration > 65535` and `BE-4` `Float32` vs `Double64`). |
| **`BulkSpawnOperationsTests`** | `core services ui` | Updated A3 unified spawn shrink test verified directly against `PropertyPlanner::planSpawnEdit` + `PropertyApplier::applySpawnEdit`. |
| **Architecture & Build Gate** | CI / Local | `python -B tools/check_arch.py` (zero violations), `.\tools\build.ps1 -AllTests -Test -Headless` (100% pass), and warning-free `TibiaMapEditor.exe` build (`/W3 /we4715`). |
