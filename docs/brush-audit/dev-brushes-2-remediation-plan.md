# `dev-brushes-2` Full Remediation & Architecture Modernization Plan (Packages A + B + C)

- **Created:** 2026-12-25
- **Branch / Baseline:** `dev-brushes-2` (uncommitted working tree on top of `65149aa`)
- **Source Audit:** Cold 4-stream unbiased architectural review (`arch-mode-auditor`, `brushes-domain-auditor`, `io-xml-data-auditor`, `ui-tests-auditor`)
- **Target Outcome:** Zero P0 memory/correctness/performance defects, zero `UI -> Application` inversions, zero half-migrated fallback chains, decomposed `BrushController` & pure `UI/` views, modern C++20–C++26 throughout, honest non-tautological test suite, and clean **`APPROVE` + `VERDICT: PASS`** from both independent read-only reviewers (`arch-code-reviewer` and `plan-auditor`).

---

## 0. Hard Rules, Non-Negotiables & Locked Decisions

Read `AGENTS.md`, `.agents/agents/arch-code-reviewer.md`, and `.agents/agents/plan-auditor.md` before editing a single file.

### Hard Constraints
1. **Forbidden Files (NEVER edit or revert):**
   - `ImguiMapEditor/Presentation/Overlays/TooltipOverlay.cpp`
   - `ImguiMapEditor/Rendering/Overlays/TooltipBubbleRenderer.*`
   - `ImguiMapEditor/Rendering/Sprites/CreatureRenderer.cpp`
   - `ImguiMapEditor/Tests/AnimationRenderParityTests.cpp`
   - `ImguiMapEditor/clients_templates.toml`
   - `ImguiMapEditor/UI/Dialogs/ImportMonstersDialog.*`
2. **Process & Test Safety:**
   - NEVER run `AnimationRenderParityTests` — always exclude it with `-E "^AnimationRenderParityTests$"` when running GL tests.
   - NEVER kill a running `TibiaMapEditor.exe` process (check before `-App` builds on Windows).
   - Do NOT push to any git remote unless explicitly instructed by the user's execution environment.
3. **Architecture & Modern C++20–C++26:**
   - Strictly obey `AGENTS.md`: files `<= 750` lines, functions `<= ~150` lines (target 40–80), **NEVER** evade the 750-line cap by splitting one class across multiple `.cpp` files (`FooOps2.cpp`) — extract cohesive collaborator classes/services with their own state and small interfaces.
   - Zero singletons or mutable file-scope globals. Zero per-frame heap allocations in render/tooltip/UI loops. Explicit `.cpp` registration in `ImguiMapEditor/CMakeLists.txt`.
   - Use clean modern C++20 (and C++23/26 where toolchain supports it): `std::array`, `std::span`, `std::string_view`, `std::optional`, `std::variant`/`std::visit`, `enum class`, strong types/handles, designated-initializer structs, `std::format`/`fmt`, `std::from_chars`, `std::ranges`, `constexpr` tables, RAII, UTF-8 `u8string()` + `std::error_code` filesystem calls. Reject legacy C-style patterns, adjacent-`bool` footguns, `mutable` state-machine workarounds, `const_cast`, and string-prefix mangling.
   - Preserve all user-locked UX behaviors:
     - `Space` in toggled Magic Wand exits Magic Wand back to Paint brush (or Select preserving mask from Bucket).
     - Clicking an item with Magic Wand in `Paint` mode switches base tool to `Select` (remembering `selectedBrush_` for `Space`), while `Bucket` mode preserves `Bucket` for clipping masks; `Ctrl+LMB` Magic Wand deselecting to empty does not drop `Paint`.
     - RME Redux RMB UX: `Paint -> RMB` on unselected tile enters `Select` (remembering `selectedBrush_` for `Space`) and opens context menu.
     - Option A `Bucket -> Paint`: both Ribbon `[Paint]` and `Ctrl+D` toggle-off clear selection; `Space` from `Bucket` enters `Select` preserving mask.
     - `BRUSH_SLOT_0..9` / `BRUSH_STORE_SLOT_0..9` remain removed (`0..9` and `Ctrl+0..9` free).
     - `CreatureBrush::canSmear() == true` (`canDrag() == false`, RME Redux parity).
     - No RAW subtype/charges/fluid controls in `BrushSettingsPanel` (those belong strictly in Item Properties).
     - OTBM 5 `weight = 0` default, emitted in XML iff `is_split_spawns && !is_npc && weight > 0`.

### Locked Decisions for Open Ambiguities
- **ItemXmlReader mismatched paired span (`fromid/toid` vs `fromclientid/toclientid`):** keep the safe omission of `client_id` for tail IDs past `toclientid` (do NOT overwrite unrelated client IDs), fix the warning wording so it accurately reports skipping/omitting beyond `toclientid` (and handle shorter `fromid..toid` spans with accurate text), and validate all IDs via `IO::parseInteger<int64_t>`.
- **SpawnXmlWriter unified-mode `alternatives`:** preserve strict unified `<spawns>` XML schema compatibility by NOT emitting non-standard `<alternative>` tags in unified mode, and emit an explicit warning (`spdlog::warn` / writer warning) whenever non-empty `creature->alternatives` are skipped during a unified save.

---

## 1. Package A — P0 Blockers (Memory Safety, Data Integrity, Live Regressions, Performance)

Execute Package A completely and run the Verification Gate before moving to Package B.

### A1. `BrushRegistry` Typed Namespaces, Push Invalidation & Non-Recycling `BrushId`
- **Targets:** `ImguiMapEditor/Brushes/BrushRegistry.{h,cpp}`, `ImguiMapEditor/Brushes/BrushRegistryBorders.cpp`, `ImguiMapEditor/IO/BrushXmlReaderHelpers.h`, `ImguiMapEditor/IO/DoodadXmlHelper.cpp`
- **Changes:**
  1. Replace `"monster:"` / `"npc:"` string-prefix mangling in `named_brushes_` with dedicated typed containers: `named_brushes_` (non-creature named brushes only), `monster_brushes_`, `npc_brushes_`, `raw_brushes_`, `placeholder_brushes_`.
  2. Remove the `getBrushForCreature(name)` fallback from `BrushRegistry::getBrush(name)` (`BrushRegistry.cpp:165`) so creatures never collide with Ground/Wall/Doodad brushes during XML loading or tileset resolution.
  3. Make `getBrushForCreature(name, isNpc)` strictly search the requested kind container; provide an explicit `getBrushForCreatureAny(name)` only for callers that intentionally want kind-agnostic fallback.
  4. Add a shared `BrushRegistry::upsertCreatureBrush(name, outfit, isNpc)` helper that updates `setOutfit(outfit)` when the brush already exists.
  5. Never reset `nextBrushId_ = 1` in `BrushRegistry::clear()` (`BrushRegistryBorders.cpp:351`); keep `BrushId` monotonically increasing across reloads so cached `Tile`/`TileSnapshot`/`ClipboardService` IDs never silently alias unrelated brushes.
  6. Add a lightweight listener mechanism on `BrushRegistry` (matching `BrushSettingsService` listener ID pattern): `onBeforeBrushDestroyed(const IBrush*)` and `onRegistryCleared()`, fired from `addBrush()` (when overwriting an existing brush), `clearMaterials()`, `clear()`, and destructor.

### A2. Eliminate Both `BrushController` UAFs, `mutable` Workarounds & Misleading `clearBrush()`
- **Targets:** `ImguiMapEditor/Brushes/BrushController.{h,cpp}`, `ImguiMapEditor/Brushes/BrushEntityHistory.cpp`, `ImguiMapEditor/Brushes/BrushBucketOps.cpp`, `ImguiMapEditor/Brushes/BrushPickTypes.h`
- **Changes:**
  1. **Fix DoorBrush UAF in `setBrushRegistry()` (`BrushController.cpp:48-115`):** cancel any active stroke (`cancelStroke()`) and detach/clear `selectedBrush_` and `townTempleReturnSelection_` **before** resetting or recreating the 8 `DoorBrush` `unique_ptr`s (and unsubscribe from the old registry, subscribe to the new registry).
  2. **Fix `townTempleReturnSelection_` UAF & `PreviewService` dangling pointer:** subscribe `BrushController` to `BrushRegistry`'s push-invalidation signals so whenever a brush is overwritten or materials/registry are cleared, `selectedBrush_`, `townTempleReturnSelection_`, active stroke, bucket hold state, AND `previewService_->clearPreview()` are synchronously invalidated.
  3. **Delete all 7 `mutable` state-machine qualifiers** and `purgeStaleSelectedBrush()` from `BrushController.{h,cpp}` — state is always valid eagerly.
  4. **Clarify `clearBrush()` semantics:** rename `clearBrush()` -> `switchToSelectTool()` (enters `Select` while preserving `selectedBrush_` for `Space`) and use `forgetSelectedBrush()` explicitly for `setBrush(nullptr)` and resource-delete callers (`WaypointPaletteView`, `HousePaletteView`, `ZonePaletteView`, `TownPaletteView`) so deleted map-scoped brushes cannot be resurrected by `Space`.

### A3. Fix Non-Modal `CreaturePropertiesDialog` UAF & `BasePropertiesDialog` Contract
- **Targets:** `ImguiMapEditor/UI/Dialogs/Properties/BasePropertiesDialog.h`, `ImguiMapEditor/UI/Dialogs/Properties/CreaturePropertiesDialog.{h,cpp}`, `ImguiMapEditor/UI/Dialogs/Properties/SpawnPropertiesDialog.{h,cpp}`, `ImguiMapEditor/Presentation/MainWindow.{h,cpp}`, `ImguiMapEditor/Controllers/WorkspaceController.cpp`
- **Changes:**
  1. Add `MainWindow::closeAllPropertiesDialogs()` (closing `properties_dialog_`, `creature_properties_dialog_`, `spawn_properties_dialog_` and clearing their raw pointers) and invoke it on every tab switch, tab close, session unbind, and map reload (`WorkspaceController` / `CallbackMediator`).
  2. In `CreaturePropertiesDialog::renderContent()` and `onSave()`, re-validate `map_ != nullptr`, `tile = map_->getTile(creature_pos_)`, and `tile && tile->getCreature() == current_creature_` (closing safely if the creature was undone/deleted while open).
  3. Change `BasePropertiesDialog::onSave()` to return `bool` (invoke `save_callback_()` only when `onSave()` returns `true`), removing the `didSaveChanges()` side-channel from `CreaturePropertiesDialog`, `SpawnPropertiesDialog`, and `MainWindow.cpp`.
  4. Fix `BasePropertiesDialog` footer to conform to Pattern A CTA ordering: right-aligned `[Save] [Cancel]` with identical sibling button width/height and primary accent emphasis on `Save`.
  5. Pass `on_save` by `std::move` (not value copy), use `Config::Spawn::MIN_SPAWN_TIME` / `MAX_SPAWN_TIME` in tooltip text instead of hardcoded `(1-86400)`, and fix the doc comment (`Non-modal properties window`).

### A4. Fix `AllItemsPaletteView` Live `ByName` Sort Regression & State Bugs
- **Targets:** `ImguiMapEditor/UI/Windows/Palettes/AllItemsPaletteView.{h,cpp}`, `ImguiMapEditor/UI/Helpers/PaletteGridFilter.cpp`
- **Changes:**
  1. Store `std::string lowerSortName` derived from unprefixed `item.name` (matching `PaletteGridFilter.cpp:265-270`, with empty/unnamed items ordered cleanly with `serverId` tie-breaker) separately from `displayName`, and sort `PaletteSortKey::ByName` by `lowerSortName` (NOT `"100 - grass"`).
  2. In List view, avoid duplicating the server ID on both left and right columns (display clean unprefixed item name on left, `#serverId` on right).
  3. Delete `hideEmptySyncedFromSettings_` and `hideEmptyItems_` mirror drift: read `effectiveHideEmpty(ctx)` directly from `ctx.appSettings` (with local fallback when `ctx.appSettings == nullptr`) and use a transient per-view override (`transientShowEmptyOverride_`) in `jumpToBrush()` instead of mutating persisted `appSettings->paletteAllItemsHideEmpty` + firing `onSettingsChanged()`.
  4. Reset `pendingScrollServerId_` (and transient override) in `onSessionUnbound()`, and consume `pendingScrollServerId_` only after actually scrolling inside `BeginChild(...)`. Add missing `#include <optional>` in `AllItemsPaletteView.h`.

### A5. Fix Multi-Tab Sidecar Creature Stamping & Strict Monster/NPC Lookups
- **Targets:** `ImguiMapEditor/Application/MapLoadingService.{h,cpp}`, `ImguiMapEditor/Application/MapLoadingSidecars.cpp`, `ImguiMapEditor/Services/ClientDataService.h`, `ImguiMapEditor/Services/ClientDataServiceCreatures.cpp`, `ImguiMapEditor/Services/Map/SpawnValidatorService.cpp`, `ImguiMapEditor/IO/TilesetXmlReader.cpp`
- **Changes:**
  1. Pass `Services::ClientDataService *client_data` explicitly into `loadSidecars(...)` so both `loadMap()` and `loadMapWithExistingClientData()` (2nd+ tabs) stamp creature outfits and synthesize missing creature types identically.
  2. Make `ClientDataService::getCreatureType(name, isNpc)` strictly kind-matched (no cross-kind fallback to `creature_map_`). Add an explicit `findCreatureTypeAnyKind(name)` for `SpawnValidatorService.cpp:168-178` (`KindMismatch` diagnostic).
  3. In `IO/TilesetXmlReader.cpp:277-282, 366-373`, when `preferNpc.has_value()`, do NOT fall back to unqualified `getBrushForCreature(name)` (preventing Monster brushes from binding into NPC tilesets).

### A6. Eliminate $O(N^2)$ Deduplication & Placeholder Collection Leak in `TilesetXmlReader`
- **Targets:** `ImguiMapEditor/IO/TilesetXmlReader.{h,cpp}`
- **Changes:**
  1. Pre-seed a local `std::unordered_set<const Brushes::IBrush *> seen` from `tileset.getEntries()` in `parseEntries()` and use it for $O(1)$ deduplication across `<brush>`, `<item>`, and `<creature>` entries (eliminating ~293M linear scans on `Others.xml`).
  2. Store `bool collectionTileset = false;` on `PendingPlaceholder` (instead of reading the currently-loading tileset's flag in `resolvePlaceholders()`), stop mutating shared `PlaceholderBrush::setCollection()` globally across unrelated tilesets, and check for duplicate entries before replacing `entry = resolvedBrush;`.

### A7. Harden `loadMaterials()` / `MaterialsXmlReader` Load Order & Lifecycle
- **Targets:** `ImguiMapEditor/IO/MaterialsXmlReader.{h,cpp}`, `ImguiMapEditor/Services/TilesetService.{h,cpp}`, `ImguiMapEditor/Application/MapLoadingClientData.cpp`
- **Changes:**
  1. Return a structured `MaterialsLoadReport { bool ok = false; bool loaded_creatures = false; bool loaded_items = false; bool loaded_tilesets = false; bool loaded_palettes = false; }` from `MaterialsXmlReader::load()` (and propagate through `TilesetService::loadMaterials()`), so `MapLoadingClientData` falls back to `items.xml` / `creatures/*.xml` accurately per missing section instead of suppressing them on a coarse `bool`.
  2. Update `MaterialsXmlReader::processCreaturesNode()` to use `BrushRegistry::upsertCreatureBrush(...)` so overridden creature outfits update immediately.
  3. Add a post-load `TilesetService::resolveAllPlaceholders()` pass invoked AFTER custom `tryLoadCreatures()` completes so custom `map_dir/creatures.xml` entries replace any pending `PlaceholderBrush` entries in tilesets.
  4. Load custom `items.xml` overrides before tileset item-existence filtering (or ensure custom item definitions are visible before `TilesetXmlReader` filters IDs).

### A8. Fix Render/Preview Parity & Single-Tile VBO Invalidation
- **Targets:** `ImguiMapEditor/Presentation/Overlays/PreviewOverlayDraw.cpp`, `ImguiMapEditor/Presentation/Overlays/PreviewOverlayAtlas.cpp`, `ImguiMapEditor/Services/Preview/IPreviewProvider.h`, `ImguiMapEditor/Services/Preview/CreaturePreviewProvider.{h,cpp}`, `ImguiMapEditor/Services/Preview/RawBrushPreviewProvider.{h,cpp}`, `ImguiMapEditor/Services/Preview/ZoneBrushPreviewProvider.{h,cpp}`, `ImguiMapEditor/Services/Preview/BrushPreviewFactory.cpp`, `ImguiMapEditor/UI/Map/MapContextMenuItems.cpp`
- **Changes:**
  1. In `PreviewOverlayDraw.cpp:189-203`, route Layer-3 OnTop occluders through `drawOrAdvance(item.get(), type, false)` (fixing missing `explicit_subtype` on fluid OnTop items). Carry `bool creature_is_npc = false` on `PreviewTileData` and use kind-strict `getCreatureType(name, creature_is_npc)` in both `PreviewOverlayAtlas.cpp` and `PreviewOverlayDraw.cpp`.
  2. In `MapContextMenuItems.cpp:86-90, 106-110, 121-125`, remove redundant `session->setModified(true)` calls after `rotateItemAt`, `rotateCreatureAt`, and `switchDoorAt` (those already invoke `notifyTilesMutated({pos})` under `suppressModifiedInvalidation`, avoiding full-map VBO `invalidateAll()`).
  3. Gate `CreaturePreviewProvider` auto-spawn indicator on `!tile->hasSpawn()` (matching `CreatureBrush::draw`). Pass `cachedType` into `RawBrushPreviewProvider` (matching `BrushPreviewFactory` / `RawBrush::draw`). Implement `getContentRevision()` on `CreaturePreviewProvider` and `ZoneBrushPreviewProvider`.

### A9. Fix `ShaderLoader`, `LightOverlay` Path Resolution & CMake `install()`
- **Targets:** `ImguiMapEditor/Services/StoragePaths.{h,cpp}`, `ImguiMapEditor/Rendering/Resources/ShaderLoader.{h,cpp}`, `ImguiMapEditor/Rendering/Light/LightOverlay.cpp`, `ImguiMapEditor/Application.cpp`, `ImguiMapEditor/CMakeLists.txt`
- **Changes:**
  1. Add `StoragePaths::findBundledShadersDir()` (probing `<exe_dir>/data/shaders`, bundled data dir, and dev-only source fallback) and configure shader root cleanly at startup (delete the hardcoded `"ImguiMapEditor/shaders"` band-aid inside `ShaderLoader::load()`, and eliminate process-global mutable `ShaderLoader::shader_directory_` by injecting shader directory into `RenderingManager` / `ShaderLibrary` or configuring explicitly with a clean path helper).
  2. Add `ShaderLoader::resolveShaderPaths(name)` verifying BOTH `.vert` and `.frag` exist, and route `LightOverlay.cpp:70-82` through it so `LightOverlay` never silently misses `light_overlay.{vert,frag}`.
  3. Update `CMakeLists.txt` `install()` rules to install `shaders/`, `clients_templates.toml`, `fa-solid-900.ttf`, and bundled `data/` runtime assets; delete duplicate `data/fonts/fa-solid-900.ttf` (426 KB duplicate of `ext/fontawesome6/fa-solid-900.ttf`) and remove stale `PATTERN "conversion_report.json" EXCLUDE`.

---

## 2. Package B — P1 Architectural Cleanliness, Zero Fallbacks, UTF-8, `check_arch.py` & Real Tests

Execute Package B after Package A passes full verification.

### B1. Make `CanvasModeCoordinator` a Genuine Single Authority (Zero `UI -> Application`, Zero 49 Fallbacks)
- **Targets:** `ImguiMapEditor/Core/ICanvasModeService.h` (new), `ImguiMapEditor/Core/CanvasToolTypes.h`, `ImguiMapEditor/Application/Coordination/CanvasModeCoordinator.{h,cpp}`, `ImguiMapEditor/Application/UIFactory.{h,cpp}`, `ImguiMapEditor/Application/CallbackMediator*.{h,cpp}`, `ImguiMapEditor/Application/SessionWiringService.cpp`, `ImguiMapEditor/Controllers/{HotkeyController,MapInputController,WorkspaceController}.{h,cpp}`, `ImguiMapEditor/UI/Map/*`, `ImguiMapEditor/UI/Ribbon/Panels/BrushesPanel.{h,cpp}`, `ImguiMapEditor/UI/Panels/BrushSettingsPanel.{h,cpp}`, `ImguiMapEditor/UI/Panels/Zones/*`, `ImguiMapEditor/UI/Widgets/TilesetGridWidget.{h,cpp}`, `ImguiMapEditor/UI/Windows/PaletteWindow*.{h,cpp}`, `ImguiMapEditor/UI/Windows/Palettes/*`, `ImguiMapEditor/UI/Dialogs/EditTownDialog.{h,cpp}`
- **Changes:**
  1. Define narrow interface `Core::ICanvasModeService` (in `Core/ICanvasModeService.h`, zero `Application/` dependency) implemented by `CanvasModeCoordinator` (with a small `SessionModeCallbacks` struct instead of holding `MapTabManager&` directly).
  2. Replace all 16+ `UI/` and `Controllers/` `#include "Application/Coordination/CanvasModeCoordinator.h"` includes with `Core/ICanvasModeService.h`.
  3. Inject non-null `Core::ICanvasModeService&` (or require non-null wiring in `UIFactory` / `HardcodedPaletteContext`) and **delete all 49 `if (mode_coordinator_) ... else brush_controller_->...` fallback branches** across all 18 production files.
  4. Close every remaining bypass: route `EditTownDialog::reset()`, `SessionWiringService::restoreMapScopedBrushState()`, `WorkspaceController`, `TownPaletteView`, `WaypointPaletteView`, `CanaryZonePanelModals`, `HousePaletteViewFooter` (switch to Select / forget deleted house brush instead of leaving house ID 0 active), and `PaletteWindow::jumpToBrush()` (never skip coordinator activation when Magic Wand is toggled!) through `ICanvasModeService`.
  5. Move tool-mode ownership (`activeTool_`, `lastBrushTool_`, `bucketHold*`, `townTempleReturn*`, `magicWandToggled_`) cleanly behind the coordinator boundary (passkey or private friend interface on `BrushSelectionState`) so direct mode mutations cannot bypass the coordinator.

### B2. Collapse Duplicate State Resolution & Unify RMB / Magic Wand Dispatch
- **Targets:** `ImguiMapEditor/Core/CanvasToolTypes.h`, `ImguiMapEditor/UI/Map/Tools/CanvasToolRouter.{h,cpp}`, `ImguiMapEditor/UI/Map/MapPanel.cpp`, `ImguiMapEditor/UI/Map/MapPanelInput.cpp`, `ImguiMapEditor/UI/Map/MapPanelToolShortcuts.cpp`, `ImguiMapEditor/Controllers/MapInputController.cpp`, `ImguiMapEditor/Application/Coordination/CanvasModeCoordinator.{h,cpp}`
- **Changes:**
  1. Delete duplicate `UI::Tools::resolveActiveToolState` / `ToolResolveInput` and replace `CanvasModeCoordinator::resolveState`'s 9 positional `bool` parameters with a single designated-initializer `Core::CanvasFrameInput` struct.
  2. Delete the raw `setMagicWandToggled(bool)` backdoor (`CanvasModeCoordinator.h:56-58`); reconcile the `MapPanelToolShortcuts.cpp:42-46` vs `unwindEscapeLayer()` contradiction so `Paste`/`TownTemple` suspension vs cancellation is owned in ONE place inside `CanvasModeCoordinator`.
  3. Route ALL canvas right-clicks (including Bucket and Magic Wand) through ONE path (`MapInputController::onRightClick` -> `handleCanvasRightClick`), deleting duplicate RMB guards in `MapPanelInput.cpp:180-190, 200-210, 396-400` and `MapInputController.cpp:236-242` and fixing the Bucket + Press-and-Hold `Tab` swallowed RMB bug.
  4. Return `size_t` (actual newly-selected count) from `dispatchMagicWandClick` and trigger `onMagicWandSelectionApplied()` only when `selected > 0 && !session->getSelectionService().isEmpty()` (so `Ctrl+MagicWand` clicking empty space when an unrelated selection exists does not kick the user out of `Paint`).
  5. Deduplicate the shared post-activation policy between `activateBrush` and `selectBrushFromTile`, and honor `setActiveTool(Paint)`'s `bool` return value before clearing selection.

### B3. Single UTF-8 Path Utility (`Utils/PathUtf8.h`) & Safe Filesystem Calls
- **Targets:** `ImguiMapEditor/Utils/PathUtf8.h` (new), `ImguiMapEditor/IO/XmlUtils.{h,cpp}`, `ImguiMapEditor/IO/SidecarPathUtils.h`, `ImguiMapEditor/IO/BrushXmlCommon.h`, `ImguiMapEditor/IO/PaletteXmlReader.cpp`, `ImguiMapEditor/IO/TilesetXmlReader.cpp`, `ImguiMapEditor/IO/MaterialsXmlReader.cpp`, `ImguiMapEditor/IO/HotkeyTomlReader.cpp`, `ImguiMapEditor/IO/BrushXmlReader.cpp`, `ImguiMapEditor/IO/DoodadXmlHelper.cpp`, `ImguiMapEditor/IO/TilesetXmlWriter.cpp`, `ImguiMapEditor/Application/MapLoadingClientData.cpp`, `ImguiMapEditor/Rendering/Resources/ShaderLoader.cpp`
- **Changes:**
  1. Create `Utils/PathUtf8.h` exposing `toUtf8Path(std::string_view)`, `fromUtf8Path(const fs::path&)` (native), and `toGenericUtf8Path(const fs::path&)` (forward slashes). Delete `IO::pathToUtf8()` and delegate `IO/SidecarPathUtils.h` to `Utils/PathUtf8.h`.
  2. Replace ALL remaining `.string()` calls and raw `reinterpret_cast<const char8_t*>` inline conversions across every touched `IO/`, `Application/MapLoading*`, and `ShaderLoader` file with `Utils/PathUtf8.h`.
  3. Pass `std::error_code` to `fs::exists`, `fs::absolute`, `fs::is_directory`, `fs::current_path` across `IO/` and `MapLoading*` so malformed/inaccessible paths return clean error strings instead of uncaught exceptions.

### B4. Harden XML Parsing, `HotkeyRegistry` Migration & `MapTabManager`
- **Targets:** `ImguiMapEditor/IO/ItemXmlReader.cpp`, `ImguiMapEditor/IO/SpawnXmlReader.cpp`, `ImguiMapEditor/IO/SpawnXmlWriter.cpp`, `ImguiMapEditor/IO/CreatureXmlReader.cpp`, `ImguiMapEditor/IO/TilesetXmlReader.cpp`, `ImguiMapEditor/IO/MaterialsXmlReader.cpp`, `ImguiMapEditor/IO/HotkeyTomlReader.cpp`, `ImguiMapEditor/Services/HotkeyRegistry.{h,cpp}`, `ImguiMapEditor/Application/MapLoadingSidecars.cpp`, `ImguiMapEditor/Application/MapTabManager.{h,cpp}`, `ImguiMapEditor/Application/CallbackMediator.h`
- **Changes:**
  1. Validate all integer XML attributes (`id`, `fromid`, `toid`, `fromclientid`, `toclientid`, `weight`, `looktype`, etc.) via `IO::parseInteger<int64_t>` with explicit bounds checks and warnings (zero silent negative-to-unsigned wraparound). Fix the misleading `"clamping"` warning text in `ItemXmlReader.cpp:95-99`.
  2. In `SpawnXmlWriter.cpp:153`, warn explicitly when skipping non-empty `creature->alternatives` in unified (non-OTBM5) save mode.
  3. Move ALL retired hotkey stripping (`BRUSH_REFRESH_CURRENT`, `BRUSH_RESTORE_LAST`, `BRUSH_SLOT_*`, `BRUSH_STORE_SLOT_*`) and `SHOW_SHADE` `Q -> F9` migration into a single `HotkeyRegistry::migrateLegacyBindings()` in `Services/` — leaving `IO/HotkeyTomlReader` a pure TOML codec. Align `HotkeyRegistry::hasConflict()` and `formatShortcut()` with `kPrimaryMods` (including `GLFW_MOD_SUPER`).
  4. Eliminate double-parsing the full NPC XML file in `MapLoadingSidecars.cpp:75-97, 194` (use `SpawnXmlReader::read` directly once).
  5. Guard `MapTabManager::closeTab()` (`L104-107`) with `(index == old_active || sessions_.empty())` to match `extractSession()`, replace `static s_next_session_id` (`L9`) with an instance member, and route `CallbackMediator::wireCloseMapLogic` (`CallbackMediator.h:198-219`) through `ctx.request_close_tab(index)`.

### B5. Eliminate Render-Loop Heap Allocations & Modernize UI/Service APIs
- **Targets:** `ImguiMapEditor/UI/Widgets/PaletteTooltipCard.{h,cpp}`, `ImguiMapEditor/UI/Helpers/BrushTooltipCollector.{h,cpp}`, `ImguiMapEditor/UI/Helpers/RawItemFormatting.h` (new), `ImguiMapEditor/UI/Helpers/PaletteGridFilter.cpp`, `ImguiMapEditor/UI/Panels/BrushSettingsPanel.{h,cpp}`, `ImguiMapEditor/UI/Utils/PreviewUtils.{h,cpp}`, `ImguiMapEditor/UI/Windows/BrowseTile/BrowseTileWindow.cpp`, `ImguiMapEditor/Services/ItemFactory.{h,cpp}`
- **Changes:**
  1. **Zero per-frame `RawBrush` allocations in `PaletteTooltipCard`:** add `buildTooltipCardForRawItem(uint16_t serverItemId, const TooltipCollectContext&)` in `BrushTooltipCollector`, unify `formatRawDisplayName` / `formatRawBrushTitle` in `UI/Helpers/RawItemFormatting.h`, collapse `updateHover` & `updateHoverItem` into one `updateHoverTarget(...)`, and delete both transient `RawBrush` stack constructions (`L234-242`, `L288-294`).
  2. **Zero per-frame `std::vector` / 42 `std::string` allocations in `BrushSettingsPanel::renderMainTools()`:** replace with a static `constexpr std::array` descriptor table, add null guards for `controller_`/`iconCache_`, stop reassigning `lastCreatureBrushName_` every frame, and store `bool lastCreatureBrushIsNpc_` so creature tool re-selection never switches an NPC to a colliding Monster.
  3. **Replace `PreviewUtils` adjacent-`bool` overloads** (`PreviewUtils.h:54-66`) with a designated-initializer `CreaturePreviewOptions` struct (or `Domain::CreatureKind` enum) and kind-strict lookup.
  4. **Fix `BrowseTileWindow.cpp:222`:** disable `tb_flags.can_select_raw` when `toolbar_item->isInvalidOtbmItem()` or `rawSid == 0 || rawSid > 0xFFFFu` (matching the click handler).
  5. **Replace `ItemFactory::create` untyped `std::optional<uint16_t> subtype`** with a typed `ItemInitParams { std::optional<uint16_t> subtype; std::optional<uint16_t> charges; }` struct, preserving explicit `0` charges when requested.

### B6. Close All 4 Enforcement Loopholes in `tools/check_arch.py`
- **Targets:** `tools/check_arch.py`, `ImguiMapEditor/Domain/ItemType.h`, `ImguiMapEditor/Domain/Tileset/TilesetEntry.h`
- **Changes:**
  1. Add `"Application"` to `FORBIDDEN_LAYER_EDGES["UI"]` and `FORBIDDEN_FWD_LAYER_EDGES["UI"]`.
  2. Add `AppLogic` to `FWD_NAMESPACE_RE` (mapping to `Application` / `Controllers` boundary checks).
  3. Restore `"Rendering"` and `"Brushes"` into `FORBIDDEN_FWD_LAYER_EDGES["Domain"]` and fix the 2 legacy forward declarations (`Domain/ItemType.h:8`, `Domain/Tileset/TilesetEntry.h:6`) cleanly (or isolate via `Core/` type alias / opaque handle).
  4. Resolve local non-prefixed `#include "X.h"` against `path.parent` (allowing same-controller multi-TU splits via explicit header match) so `Controllers -> Controllers` cannot be bypassed.

### B7. Replace Tautological Tests & Close Critical Coverage Gaps
- **Targets:** `ImguiMapEditor/Tests/*`, `ImguiMapEditor/CMakeLists.txt`
- **Changes:**
  1. Split `Wave4BrushCoreRegressionTests.h` into proper subsystem-owned test suites (delete sprint-numbered file names); extract shared `Tests/TestImGuiHarness.h` (`ScopedHeadlessImGui` + shared `CanvasTestHarness`).
  2. Replace tautological `AllItemsPaletteTests.h:484-489` hover test with a real headless ImGui `AllItemsPaletteView::renderBody()` hover test; add real `AllItemsPaletteView` `ByName` sort and `jumpToBrush()` unit tests.
  3. Fix `XmlLoadersFoundationTests.cpp:569-603` to exercise `ClientDataService` / `ItemDefinitionResolver` end-to-end (including override precedence); use PID-scoped unique temp directories in `XmlLoadersFoundationTests.cpp` and `BrushCoreTests.cpp`.
  4. Pre-stamp `dstPos` with a valid non-invalid `ground_brush_id` (`77u`) in the RAW clipboard paste test; add `redo()` assertions to all undo/redo tests (`Wave4` / `OtbmV5SpawnSchemaTests` / `CreatureSpawnFlagTests`); test `Tile::setSpawn(nullptr)` and `rotateItemAt` on mixed tiles.
  5. Delete the dead repeated assertion in `CanvasModeCoordinatorTests.cpp:239-243`; add tests for `resolveState(CanvasFrameInput)`, `activateBrush(nullptr, ...)`, `handleCanvasRightClick` with `magicWandToggled_`, `toggleSelectionTool()` during `TownTemplePick`, `onTabSwitched` with `TownTemple` + `BucketHold`, and `Ctrl+MagicWand` empty-space click with existing selection.
  6. Add targeted regression tests for every Package A P0 fix: `setBrushRegistry()` DoorBrush UAF, `townTempleReturnSelection_` + `PreviewService` invalidation on `clearMaterials()`, `BrushRegistry` creature/doodad name collision, multi-tab `loadMapWithExistingClientData` creature outfit stamping, `TilesetXmlReader` collection placeholder scoping, `PreviewOverlayDraw` Layer-3 fluid `explicit_subtype`, `CreaturePropertiesDialog` save/cancel/stale-creature/undo+redo, and `ShaderLoader::resolveShaderPaths`.

---

## 3. Package C — P2 Deep Decomposition, Function Sizing & Complete Dead-Code / AI-Slop Purge

Execute Package C after Package B passes full verification.

### C1. Decompose `BrushController` God-Object & Introduce `IBrush::getTraits()`
- **Targets:** `ImguiMapEditor/Brushes/*`, `ImguiMapEditor/Services/Preview/BrushPreviewFactory.cpp`, `ImguiMapEditor/CMakeLists.txt`
- **Changes:**
  1. Add `struct BrushTraits` returned by `IBrush::getTraits()` (`actionFamily`, `singleTileHistory`, `supportsGeometricDrag`, `canSmear`, `previewKind`, `mapScoped`) and change `IBrush::draw` / `undraw` to return `bool` (whether the tile was mutated) — eliminating the 10+ scattered `BrushType` switches, the `RawBrush`-only `useFastRevCheck` hack (`BrushStroke.cpp:354`), and redundant `beforeTile->clone()` allocations.
  2. Decompose `BrushController` (5,918 LOC / 16 files / 600-line header) into cohesive collaborator classes with explicit owned state and small interfaces (all registered in `CMakeLists.txt`):
     - `BrushSelectionState` (selected brush, tool state, TownTemple return stack, registry invalidation subscription)
     - `BrushTileResolver` (stateless tile-to-brush resolver unifying `BrushResolution*` and `BrushRegistry::resolveBrushForTile`, zero `const_cast`)
     - `BrushStrokeSession` (active stroke state, geometric shapes, wall hollow/push-pull, border art)
     - `BrushBucketController` (bucket tool, hold state, fill execution)
     - `TileActionOps` (`canRotateItemAt`/`rotateItemAt`/`rotateCreatureAt`/`switchDoorAt` sharing ONE unified target-resolution helper so `can*` and action methods never drift)
     - `BuiltinBrushSet` (the built-in non-registry tool brushes + 8 `DoorBrush`es)
  3. Keep `BrushController` as a lean facade (`<= ~400` lines) delegating cleanly to its collaborators (or expose collaborator accessors where cleaner).

### C2. Extract Domain/History Mutations Out of Properties Dialogs into `Services/`
- **Targets:** `ImguiMapEditor/Services/Map/EntityPropertyService.{h,cpp}` (new), `ImguiMapEditor/UI/Dialogs/Properties/{CreaturePropertiesDialog,SpawnPropertiesDialog}.{h,cpp}`, `ImguiMapEditor/Presentation/MainWindow.{h,cpp}`, `ImguiMapEditor/CMakeLists.txt`
- **Changes:**
  1. Create `Services::Map::EntityPropertyService` owning creature and spawn property updates wrapped in `HistoryManager` (`beginOperation` -> `recordTileBefore` -> mutate -> `endOperation`) and returning a typed result indicating whether tiles mutated.
  2. Keep `CreaturePropertiesDialog` and `SpawnPropertiesDialog` pure ImGui views emitting edited DTO structs to `EntityPropertyService` via callback/controller.

### C3. Split Oversized Functions (> ~150 Lines) & Align Namespaces
- **Targets:** `ImguiMapEditor/UI/Ribbon/Panels/BrushesPanel.{h,cpp}`, `ImguiMapEditor/UI/Map/MapPanel.{h,cpp}`, `ImguiMapEditor/UI/Windows/Palettes/AllItemsPaletteView.cpp`, `ImguiMapEditor/UI/Windows/BrowseTile/BrowseTileWindow.cpp`, `ImguiMapEditor/UI/Dialogs/EditTownDialog.cpp`, `ImguiMapEditor/UI/Panels/Zones/{CanaryZonePanelView,TfsZonePanelView}.cpp`, `ImguiMapEditor/UI/Windows/Palettes/HousePaletteView.cpp`, `ImguiMapEditor/IO/{SpawnXmlReader,SpawnXmlWriter,TilesetXmlReader,ItemXmlReader}.cpp`, `ImguiMapEditor/Application/{MapLoadingClientData,MapLoadingSidecars,UIFactory,CallbackMediatorUi}.cpp`, `ImguiMapEditor/Presentation/Overlays/PreviewOverlay*.{h,cpp}`
- **Changes:**
  1. Data-drive `BrushesPanel::Render()` via a `constexpr` descriptor table (eliminating magic ints `0..19`, dead `selected_brush_ = N;` writes, duplicate bucket toggle logic, and hardcoded hotkey strings — use `Domain/HotkeyActionIds.h`).
  2. Split `MapPanel::renderInternal` (430 lines) into focused private helpers (`renderCanvas`, `renderOverlays`, `handleFrameInput`) and remove obsolete `template <typename MapType>` + `if constexpr`.
  3. Split remaining > 150-line functions (`AllItemsPaletteView::renderBody`, `BrowseTileWindow::render`, `EditTownDialog::render`, `CanaryZonePanelView::renderBody`, `TfsZonePanelView::renderBody`, `HousePaletteView::renderBody`, `SpawnXmlReader::read`, `SpawnXmlWriter::write`, `TilesetXmlReader::parseEntries`, `MapLoadingClientData::loadClientData`, `MapLoadingSidecars::loadSidecars`, `UIFactory::create`, `CallbackMediator::wireMenuCallbacks`) into clean, cohesive helpers (40–80 lines target).
  4. Align namespaces with directory layers: `Presentation/Overlays/PreviewOverlay*` -> `namespace MapEditor::Presentation` (no ImGui code claiming `MapEditor::Rendering`), `Application/MapLoading*` -> `namespace MapEditor::AppLogic` (or move to `Services/` if purely service-scoped).

### C4. Complete Dead-Code, DRY & AI-Slop Purge
- **Dead code to delete:**
  - `Core/CanvasToolTypes.h`: `BrushActivationReason::TabRestore`, stale `"Bookmark 0-9"` comment, `ActiveCanvasToolState::isTownTempleActive()`, move `SelectionPolicy` private to coordinator `.cpp`.
  - `Controllers/MapInputController.{h,cpp}`: dead `toggleSelectionTool()`.
  - `IO/PaletteXmlReader.{h,cpp}`: write-only `loadedFiles_`.
  - `Services/Preview/DoodadBrushPreviewProvider.h`: dead `cachedOffsets_`.
  - `Services/Preview/RawBrushPreviewProvider.{h,cpp}`: replace `cachedOffsets_` vector copy with `size_t cachedOffsetCount_ = 0`.
  - `Domain/HotkeyActionIds.h`: dead `SELECT_ALL`.
  - `Brushes/BrushController.h`: trivial alias `isBucketModeActive()` and redundant `selectedBrushName_`; impossible branch `BrushDoorOps.cpp:273`; unreachable check `BrushBucketOps.cpp:324`.
  - `Presentation/MainWindow.{h,cpp}`, `Application.{h,cpp}`, `UI/Map/MapPanel.{h,cpp}`, `UI/Map/MapPanelInput.h`: dead declarations/members (`showNewMapDialog`, `showOpenSecDialog`, `version_registry_`, `initializeServices`, `processEvents`, `renderGrid`, `client_data_`, `isBoxSelection`, `getDragStartTime`, `getLassoMode`, `drag_start_time_`, duplicate `openPropertiesDialog`).
- **DRY consolidation:**
  - Consolidate `containsInsensitive` / `compareInsensitive` / ASCII lowercase/trim helpers into `Utils/AsciiStringUtils.h` (replacing all 12+ local copies across `UI/`, `IO/`, `Services/`, `Application/`).
  - Consolidate `isGroundOrRawGroundBrush` (4 copies -> `Brushes/Types/BrushUtils.h`), `copyCreatureToPreview` (3 copies -> `Services/Preview/PreviewInternalHelpers.h`), single Ctrl-erase tint constant (`kCtrlEraseFootprintColor`), `XmlUtils::loadXmlDocument` (multi-root support) + `XmlUtils::collectXmlFiles` (case-insensitive `.xml`), `IO::parseOutfitXml(node)` (shared by `CreatureXmlReader` & `TilesetXmlReader`), and `UI/Panels/Zones/ZoneClusterHelpers.h`.
  - Fix `CallbackMediator.cpp:290-303` (`setSelectSpecificBrushCallback`) to use `UI::resolveBrushDisplayMeta` consistently.
- **Hygiene & AI-slop cleanup:**
  - Remove all duplicate/unused `#include`s across every touched file (`UIFactory.cpp:40-41`, `HotkeyController.cpp`, `BrushController.{h,cpp}`, `HotkeyRegistry.cpp`, `BrushXmlCommon.h`, `BrowseTileWindow.cpp`, `CreaturePropertiesDialog.cpp`, `SpawnCreatureRenderer.cpp`, `BrushesPanel.cpp`, `MapPanelInput.cpp`, `CallbackMediator*.cpp`, etc.).
  - Fix include order (corresponding header FIRST, no `#define GLFW_INCLUDE_NONE` before corresponding header, no relative `../` includes in `TilesetXmlReader.cpp` / `TilesetService.{h,cpp}`).
  - Strip changelog-narration comments (`"intentionally removed per user feedback"`, etc.) and redundant `if (preview && preview.texture)` checks.

---

## 4. Verification Commands (Cross-Platform)

Run after **every** package (A, B, C) and after **any** post-review fix:

```powershell
# 1. Static architecture & lookup-table guards
python tools/check_arch.py
python tools/generate_lookup_tables.py --check

# 2. Windows build & tests (Ninja + vcpkg)
.\tools\build.ps1 -AllTests
ctest --test-dir build-ninja -LE gl --output-on-failure
ctest --test-dir build-ninja -L gl -E "^AnimationRenderParityTests$" --output-on-failure
$proc = Get-Process TibiaMapEditor -ErrorAction SilentlyContinue
if (-not $proc) { .\tools\build.ps1 -App } else { Write-Warning "TibiaMapEditor.exe running; skipped -App build." }
```

```bash
# Linux CI / Remote Sandbox equivalent
python3 tools/check_arch.py
python3 tools/generate_lookup_tables.py --check
cmake --build build --parallel
ctest --test-dir build -LE gl --output-on-failure
xvfb-run -a ctest --test-dir build -L gl -E "^AnimationRenderParityTests$" --output-on-failure
```

---

## 5. Mandatory Unbiased Post-Implementation Review Loop

Do NOT declare completion until BOTH independent read-only reviewers pass on the final working tree:

1. **Pass 1 — Cold Architectural & Modern C++ Review (`arch-code-reviewer`):**
   - Invoke the `arch-code-reviewer` subagent (strictly read-only, cold start) covering the full diff (`git diff 65149aa` + new files).
   - Require verdict **`APPROVE`** or **`APPROVE WITH NITS`** with **0 `[P0]`** and **0 `[P1]`** findings.
2. **Pass 2 — Adversarial Plan & Parity Audit (`plan-auditor`):**
   - Invoke the `plan-auditor` subagent (strictly read-only, cold start) against `docs/brush-audit/dev-brushes-2-remediation-plan.md`, `AGENTS.md`, and the verification outputs.
   - Require **`VERDICT: PASS`**.
3. **Fix-and-Reverify Loop (max 2 iterations if any `[P0]`/`[P1]` or `FAIL` is reported):**
   - Fix every verified finding cleanly (no band-aids), re-run the full Section 4 verification suite, and re-invoke the failing reviewer(s) until both pass.
   - If anything remains blocked after 2 review cycles, document the exact blocker and stop cleanly instead of hacking around it.
4. **Final Deliverable Summary:**
   - Report completed items per package (A, B, C), added/modified/deleted files, exact verification counts (headless + GL + app build + `check_arch.py`), and both reviewer verdicts (`arch-code-reviewer` + `plan-auditor`).
