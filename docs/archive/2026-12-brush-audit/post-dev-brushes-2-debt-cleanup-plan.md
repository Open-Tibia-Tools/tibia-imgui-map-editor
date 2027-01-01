# Post-`dev-brushes-2` Technical Debt Cleanup Plan (Packages 1–4)

- **Created:** 2026-12-25
- **Branch / Baseline:** `dev-brushes-2` (commit `841f650`, 12 clean local commits on top of `65149aa`)
- **Prerequisite State:** Packages A + B + C and Round 3 + Post-R4 fixes from [dev-brushes-2-remediation-plan.md](dev-brushes-2-remediation-plan.md) are complete, verified (`80/80` headless + `10/10` GL tests, `check_arch.py` PASS, `generate_lookup_tables.py --check` PASS), and passed both read-only review gates (`arch-code-reviewer` and `plan-auditor`).
- **Scope:** All remaining technical debt that was either previously deferred by the now-lifted `dev-brushes-2` file/test exclusions (lifted 2026-12-25) or intentionally scoped out of the brush remediation sprint.
- **Target Outcome:** Zero previously deferred files left unhardened, `AnimationRenderParityTests` running and passing in unfiltered CTest (`91/91`), **zero** legacy architecture allowlist exceptions (`tools/arch_allowlist.json` deleted), **zero** narrow `path.string()` calls across non-test code, clean modern C++20–C++26 across remaining legacy modules, and clean `APPROVE` + `VERDICT: PASS` from `arch-code-reviewer` and `plan-auditor`.

---

## 0. Hard Rules & Non-Negotiables

Read `AGENTS.md`, `.agents/agents/arch-code-reviewer.md`, and `.agents/agents/plan-auditor.md` before starting any package.

- **No file or test exclusions remain:** All historical `dev-brushes-2` file exclusions and the `AnimationRenderParityTests` CTest filter were lifted on 2026-12-25. Always run unfiltered `ctest --test-dir build-ninja --output-on-failure`.
- **Process safety:** Never kill a running `TibiaMapEditor.exe` process (check `Get-Process TibiaMapEditor` before `.\tools\build.ps1 -App`). Never push to any remote unless explicitly requested.
- **Hard architectural limits (`AGENTS.md`):**
  - Keep every source file `<= 750` lines and functions `<= ~150` lines (target 40–80); never evade the cap by splitting one class across `FooOps2.cpp` files — extract cohesive collaborators/services.
  - Zero singletons or process-wide mutable statics (Package 1 deletes the last one in `ShaderLoader.cpp`).
  - Zero per-frame heap allocations in render/tooltip/UI loops.
  - Explicit `.cpp` registration in `ImguiMapEditor/CMakeLists.txt` (no `file(GLOB)`).
  - Never hand-edit generated `Services/Brushes/*LookupTable.inc` files (`tools/generate_lookup_tables.py --check`).
  - Modern C++20–C++26 (`std::array`, `std::span`, `std::string_view`, `std::optional`, `std::format`/`std::format_to`, `Utils/PathUtf8.h` + `std::error_code`, RAII, `[[nodiscard]]`, Pattern A/B CTA button conventions).

---

## 1. Package 1 — Previously Deferred / Now Unblocked Files

All 6 files below were previously held untouched during `dev-brushes-2` and are now unblocked. Execute Package 1 first so the last mutable static (`ShaderLoader`) is deleted and all `91/91` tests pass unfiltered.

### 1A. `Presentation/Overlays/TooltipBubbleRenderer.{h,cpp}` & Delete `ShaderLoader` Mutable Static
- **Targets:**
  - `ImguiMapEditor/Presentation/Overlays/TooltipBubbleRenderer.h` (127L)
  - `ImguiMapEditor/Presentation/Overlays/TooltipBubbleRenderer.cpp` (204L)
  - `ImguiMapEditor/Presentation/Overlays/TooltipOverlay.{h,cpp}` (call site for `TooltipBubbleRenderer`)
  - `ImguiMapEditor/Rendering/Resources/ShaderLoader.{h,cpp}` (99L / 148L)
  - `ImguiMapEditor/Application.cpp:132` (remove `Rendering::ShaderLoader::setShaderDirectory(shaders_dir)`)
- **Verified Findings & Changes:**
  1. **Inject `shader_directory`:** Pass `const std::filesystem::path &shader_directory` into `TooltipBubbleRenderer::initialize(...)` (threaded from `RenderingManager` / `OverlayManager` / `TooltipOverlay`) and call `Rendering::ShaderLoader::load("tooltip_bubble", shader_directory)` instead of the 1-arg overload (`TooltipBubbleRenderer.cpp:24`).
  2. **Delete last process-wide mutable static in `ShaderLoader`:** With `TooltipBubbleRenderer.cpp:24` migrated (the sole remaining caller), delete `defaultShaderDirState()` (`ShaderLoader.cpp:13-21`), `setShaderDirectory()`, `getShaderDirectory()`, 1-arg `resolveShaderPaths(name)` (`ShaderLoader.cpp:60-62`), 1-arg `load(name)` (`ShaderLoader.cpp:116-118`), and the `Application.cpp:132` setup call.
  3. **Remove relative includes & align namespace:** Replace `#include "../../Core/Config.h"` (`TooltipBubbleRenderer.h:8`, `.cpp:2`) with `#include "Core/Config.h"`. Align `namespace MapEditor::Rendering` -> `namespace MapEditor::Presentation` in `TooltipBubbleRenderer.{h,cpp}` (and `TooltipOverlay.{h,cpp}` lines `10-11` / `316-317`, plus `BackgroundRenderer.{h,cpp}` lines `20-21` if touched cleanly in the same sweep).
  4. **Modern C++ & GL hygiene:** Replace raw C array `float quad_vertices[]` (`TooltipBubbleRenderer.cpp:39`) with `constexpr std::array<float, 12>`, replace all 5 C-style `(void*)` casts (`L53, 64, 69, 74, 79`) with `Rendering/Core/GLOffset.h` (`glOffset`), and pass explicit `static_cast<GLsizei>(stride)`.
  5. **Hot-path performance fixes (`docs/performance-antipatterns-audit.md` Section 4):**
     - Stop copying `std::string text` by value into `PendingBubble` every frame (`TooltipBubbleRenderer.cpp:100, 141`): accept `std::string_view` and pack all per-frame bubble text into a single reused contiguous `std::string text_arena_` with `(uint32_t offset, uint32_t length)` slices on `PendingBubble`.
     - Replace synchronous per-frame `glIsEnabled(GL_SCISSOR_TEST)` / `glIsEnabled(GL_BLEND)` / `glGetIntegerv(GL_BLEND_SRC_ALPHA / GL_BLEND_DST_ALPHA)` queries (`L163-167`) with explicit expected state restoration (or caller-supplied state contract).
     - Orphan `instance_vbo_` (`glBufferData(GL_ARRAY_BUFFER, capacityBytes, nullptr, GL_DYNAMIC_DRAW)` before `glBufferSubData`, or double/triple-buffered ring upload) at `L158` to prevent implicit GPU sync stalls on in-flight frames.

### 1B. `Presentation/Overlays/TooltipOverlay.cpp` (317L) — Zero-Alloc Formatting
- **Targets:** `ImguiMapEditor/Presentation/Overlays/TooltipOverlay.{h,cpp}`
- **Verified Findings & Changes:**
  1. In `renderFromCollector` (`L39-96`), eliminate the per-entry `std::string tooltip_text` + repeated `std::to_string(...)` concatenations by formatting directly into a hoisted member scratch buffer (`std::string scratch_text_`) using `std::format_to(std::back_inserter(scratch_text_), ...)` (or caching formatted tile text keyed on `chunk->getContentVersion()` / tile revision).
  2. In `renderHoverTooltip` (`L149-200`), replace `std::stringstream ss;` and per-item `std::string text = item->getText();` copy + `ss.str()` with `scratch_text_` + `std::string_view` truncation (`std::string_view text = item->getText();`).
  3. Remove unused `#include <sstream>` (`L7`) once `std::stringstream` is gone.

### 1C. Wire & Harden `UI/Dialogs/Import/ImportMonstersDialog.{h,cpp}`
- **Targets:**
  - `ImguiMapEditor/UI/Dialogs/Import/ImportMonstersDialog.{h,cpp}` (46L / 135L)
  - `ImguiMapEditor/Application/Frame/RenderOrchestrator.cpp:219` (currently discards `dialogs.import_monsters.render()` return value; historically L200 in `docs/brush-audit/creature-brush.md:135, 246`)
  - `ImguiMapEditor/Presentation/Dialogs/ImportMonstersController.{h,cpp}` (new, registered in `ImguiMapEditor/CMakeLists.txt` + `Application/DialogContainer.h`)
- **Verified Findings & Changes:**
  1. Wire `ImportMonstersDialog` via a dedicated `Presentation/Dialogs/ImportMonstersController` that executes `IO::SpawnXmlReader` according to `MergeMode` (`ReplaceAll`, `Merge`, `SkipDuplicates`) inside a single `HistoryManager` undo/redo transaction, notifies tiles/map dirty state, and reports structured toast feedback (`NotificationHelper`).
  2. Replace `#include "../../../Utils/StringCopy.h"` (`ImportMonstersDialog.cpp:2`) with `"Utils/StringCopy.h"` (or switch `path_buffer_` to `std::string` with `imgui_stdlib.h` to remove both `std::memset(path_buffer_, 0, sizeof(path_buffer_))` at `L14` and fixed buffer truncation).
  3. Replace narrow `std::filesystem::exists(options_.source_path)` (`L90`) with `std::filesystem::exists(Utils::toUtf8Path(options_.source_path), ec)` using `std::error_code`.
  4. Align footer buttons (`L89-116`) to `AGENTS.md` / `cta-first-ui` **Pattern A**: right-aligned `[Import] [Cancel]` with identical calculated width/height and primary accent styling on `Import`, and convert inline Browse button (`L40`) to compact square icon-only `ICON_FA_FOLDER_OPEN` with tooltip.
  5. Add headless unit tests covering all 3 `MergeMode`s + undo/redo.

### 1D. Enable & Fix `Tests/AnimationRenderParityTests.cpp` (475L) in Default CTest
- **Targets:** `ImguiMapEditor/Tests/AnimationRenderParityTests.cpp`, plus any animation/render target revealed by running it.
- **Verified Findings & Changes:**
  1. Run `ctest --test-dir build-ninja -R "^AnimationRenderParityTests$" --output-on-failure` (and the full unfiltered `ctest --test-dir build-ninja --output-on-failure`).
  2. Diagnose any stale expectation or genuine cached-vs-dynamic animation parity bug revealed by the test, fix the root cause cleanly (respecting the `AGENTS.md` golden rendering rule: `renderCached()` and `renderDynamic()` must remain pixel-identical), and confirm **91/91** tests pass with zero `-E` filters.

### 1E. Audit `Rendering/Tile/CreatureRenderer.cpp` (454L) & `ImguiMapEditor/clients_templates.toml` (2664L)
- **Targets:** `ImguiMapEditor/Rendering/Tile/CreatureRenderer.cpp`, `ImguiMapEditor/clients_templates.toml`
- **Verified Findings & Changes:**
  1. **Real kind-strictness bug in `CreatureRenderer.cpp:113`:** `client_data_->getCreatureType(creature->name)` still calls the 1-arg lookup instead of the kind-strict `client_data_->getCreatureType(creature->name, creature->is_npc)` introduced in Package A5. On OTBM 5 maps with Monster/NPC name collisions (e.g. the 17 collisions in `1525-CrystalServer`), an NPC falling back to `ClientDataService` resolves the colliding Monster's outfit. Update `L113` to pass `creature->is_npc` and add a targeted regression test.
  2. Verify `CreatureRenderer.cpp` remains free of `const_cast`/`dynamic_cast`/per-frame heap allocations (already verified clean on common `STACK_SLOTS = 256` path in `docs/performance-antipatterns-audit.md` Section 4).
  3. Audit `ImguiMapEditor/clients_templates.toml` (2664L) for schema validity, duplicate keys, missing/stale client version definitions, and alignment with `Services/ClientVersionRegistry` + `IO/ClientConfigToml*` (verify via `ClientConfigTomlTests` / `DataPacksXmlTests`).

---

## 2. Package 2 — Burn Down All 60 Legacy Edges in `tools/arch_allowlist.json` & Delete the File

`tools/arch_allowlist.json` currently ratchets **60** pre-existing legacy `UI -> Presentation` and `UI -> Application` edges across 4 distinct groups (`10 + 8 + 26 + 16 = 60`). Execute Groups 2A–2D sequentially, removing each edge from `tools/arch_allowlist.json` as it is eliminated, and delete `tools/arch_allowlist.json` completely once 0 edges remain.

| Sub-Package | Edge Group | Exact Count | Target Architectural Boundary |
| --- | --- | ---: | --- |
| **2A** | `UI -> Presentation/NotificationHelper.h` | **10** | Narrow `Core/INotificationSink.h` (or callback) injected into UI views |
| **2B** | `UI/Dialogs/ClientConfiguration/* -> Presentation` | **8** (`5` header + `3` `namespace Presentation`) | Narrow `Core/` or `Services/` `IClientConfigurationPresenter` / model interface |
| **2C** | `UI -> Application` (`EditorSession`, `AppLogic`, `MapTabManager`, `Application/Selection/*`) | **26** (`10 + 8 + 2 + 6`) | Narrow `Core/IEditorSessionView.h` + tab callbacks + move pure selection helpers to `Services/Selection/` |
| **2D** | `UI/Map/* -> Presentation/Overlays/*` & `Presentation/IUIComponent.h` | **16** (`15` overlays + `1` `IUIComponent`) | Move `IUIComponent.h` to `UI/Core/` + narrow `Core/IMapOverlayPipeline.h` (or `Presentation` host) |
| **Total** | **All legacy allowlist entries** | **60** | **Delete `tools/arch_allowlist.json`** |

### 2A. `UI -> Presentation/NotificationHelper.h` (10 Edges)
- **Exact Files:**
  - `UI/Dialogs/AdvancedSearchDialog.cpp`
  - `UI/Dialogs/Properties/MapPropertiesDialog.cpp`
  - `UI/Map/MapContextMenu.cpp`, `UI/Map/MapContextMenuHelpers.h`, `UI/Map/MapContextMenuItems.cpp`
  - `UI/Map/MapPanelInput.cpp`, `UI/Map/MapPanelToolShortcuts.cpp`
  - `UI/PreferencesDialog.cpp`, `UI/PreferencesDialogTabs.cpp`
  - `UI/Windows/MinimapWindow.cpp`
- **Plan:** Introduce a small `Core/INotificationSink.h` (`notifyInfo`/`notifySuccess`/`notifyWarning`/`notifyError`, accepting `std::string_view`), adapt `Presentation/NotificationHelper` to implement it, inject `Core::INotificationSink *` (or ref) via `UIFactory` / dialog context structs, and remove all 10 `#include "Presentation/NotificationHelper.h"` edges.

### 2B. `UI/Dialogs/ClientConfiguration/* -> Presentation` (8 Edges)
- **Exact Files:**
  - Header includes (`Presentation/Dialogs/ClientConfigurationController.h`, 5 edges): `ClientConfigurationDialog.cpp`, `ClientListPanel.cpp`, `ClientPropertyEditor.cpp`, `ClientPropertyEditorFiles.cpp`, `ClientPropertyEditorInternal.h`
  - Namespace forward decls (`namespace Presentation`, 3 edges): `ClientConfigurationDialog.h`, `ClientListPanel.h`, `ClientPropertyEditor.h`
- **Plan:** Extract the controller's UI-facing query/command surface and draft DTOs into a narrow interface in `Core/` or `Services/` (e.g. `Services/ClientConfig/IClientConfigEditorModel.h` + `ClientConfigurationDraft.h`), have `Presentation/Dialogs/ClientConfigurationController` implement it, and switch all 8 `UI/Dialogs/ClientConfiguration/*` files to depend only on the narrow interface.

### 2C. `UI -> Application` (26 Edges)
- **Exact Breakdown:**
  1. **`Application/Selection/*` (6 edges) -> Move pure selection/geometry services into `Services/Selection/`:**
     - `UI/Map/MapPanel.cpp -> Application/Selection/BucketRegionPreview.h`
     - `UI/Map/MapPanel.cpp -> Application/Selection/MagicWandSelector.h`
     - `UI/Map/MapPanelInput.cpp -> Application/Selection/FloorScopeHelper.h`
     - `UI/Map/MapPanelInput.h -> Application/Selection/FloorScopeHelper.h`
     - `UI/Map/MapPanelSelectionInput.cpp -> Application/Selection/FloorScopeHelper.h`
     - `UI/Map/MapPanelSelectionInput.cpp -> Application/Selection/LassoSelectionProcessor.h`
     - Check each of these 4 selection helpers' dependencies (`FloorScopeHelper`, `LassoSelectionProcessor`, `BucketRegionPreview`, `MagicWandSelector`): move pure selection/floor-scope types into `Services/Selection/` (or expose narrow `Core/` query interfaces if any depend on `Rendering/`), updating `ImguiMapEditor/CMakeLists.txt`.
  2. **`Application/MapTabManager.h` (2 edges) + `namespace AppLogic` (2 of the 8):**
     - `UI/Ribbon/Panels/EditPanel.{h,cpp}`, `UI/Ribbon/Panels/SelectionPanel.{h,cpp}`
     - Replace `MapTabManager*` with narrow tab/session action callbacks or `Core::IActiveSessionProvider` wired in `UIFactory` / `CallbackMediator`.
  3. **`Application/EditorSession.h` (10 edges) + remaining `namespace AppLogic` (6 of the 8):**
     - `UI/Map/MapContextMenu.{h,cpp}`, `UI/Map/MapContextMenuHelpers.h`, `UI/Map/MapContextMenuItems.cpp`
     - `UI/Map/MapPanel.{h,cpp}`, `UI/Map/MapPanelInput.{h,cpp}`, `UI/Map/MapPanelSelectionInput.cpp`, `UI/Map/MapPanelToolShortcuts.cpp`
     - `UI/Windows/BrowseTile/BrowseTileWindow.{h,cpp}`, `UI/Windows/BrowseTile/ItemsListRenderer.{h,cpp}`
     - `UI/Windows/IngameBoxWindow.{h,cpp}`
     - Introduce a narrow, non-owning `Core/IEditorSessionView.h` (or split per-concern facades: map/selection/history accessors, view/camera state, preview service, dirty/modified notification) implemented by `AppLogic::EditorSession`. Replace all concrete `EditorSession` includes and `namespace AppLogic` forward declarations across `UI/`.

### 2D. `UI/Map/* -> Presentation/Overlays/*` & `Presentation/IUIComponent.h` (16 Edges)
- **Exact Breakdown:**
  - `UI/Map/MapPanel.h` (5 edges): `Presentation/IUIComponent.h` (1), `OverlayManager.h` (1), `OverlayRenderer.h` (1), `SelectionOverlay.h` (1), `ZoneOverlay.h` (1).
  - `UI/Map/MapPanel.cpp` (10 edges): `DoorIndicatorOverlay.h`, `GridOverlay.h`, `HouseOverlay.h`, `OverlayManager.h`, `OverlayRenderer.h`, `PreviewOverlay.h`, `SelectionOverlay.h`, `StatusOverlay.h`, `TileFlagOverlay.h`, `ZoneOverlay.h`.
  - `UI/Map/Tools/CanvasCursorPresenter.cpp` (1 edge): `SelectionOverlay.h`.
- **Plan:**
  1. Move `IUIComponent.h` from `Presentation/` to `UI/Core/IUIComponent.h` (it is a pure ImGui UI lifecycle interface).
  2. Extract a narrow `Core/IMapOverlayRenderer.h` (or `UI/Map/IMapOverlayHost.h`) defining the frame-render contract (`renderOverlays(const MapViewportFrame&)`, cursor/silhouette query hooks) implemented by `Presentation::OverlayManager` (which already owns all concrete overlay instances).
  3. Inject the narrow overlay interface into `MapPanel` and `CanvasCursorPresenter` from `Presentation/MainWindow` / `UIFactory`, eliminating all 15 concrete `Presentation/Overlays/*` includes from `UI/Map/`.

### Package 2 Definition of Done
- **Delete `tools/arch_allowlist.json`** and remove allowlist fallback branches (or verify `tools/check_arch.py` enforces zero allowlist entries when absent).
- `python tools/check_arch.py` exits `0` with **0** allowlisted edges.

---

## 3. Package 3 — Legacy Code Modernization

### 3A. Modernize `UI/Widgets/Properties/PropertyPanelRenderer.{h,cpp}`
- **Targets:** `ImguiMapEditor/UI/Widgets/Properties/PropertyPanelRenderer.{h,cpp}`, `ImguiMapEditor/Services/Map/EntityPropertyService.{h,cpp}`, `ImguiMapEditor/Domain/OtbmVersion.h` (or `Core/Config.h`)
- **Verified Findings & Changes:**
  1. **Unbounded text editing & remove `std::memset`:** Replace fixed `char text[4096]` (`PropertyPanelRenderer.h:153`), `std::memset(&edit_, 0, sizeof(edit_))` (`PropertyPanelRenderer.cpp:81`), and `copyTruncate(edit_.text, text)` (`L114`) with value-initialized `edit_ = EditState{}` and `std::string text` bound via `imgui_stdlib.h` (matching `ItemPropertiesDialog`'s `>255`-byte lossless text fix from Round 3).
  2. **Route mutations through `Services/Map/EntityPropertyService` DTOs:** Stop mutating `Domain::Item`/`Domain::Creature`/`Domain::Spawn` directly inside `PropertyPanelRenderer::applyChangesToContext()` (`L135-245`); emit typed edit DTOs into `EntityPropertyService` so live-panel and modal property edits share identical validation, clamping, and `HistoryManager` transactions.
  3. **Feature-gate & OTBM constant parity with `ItemPropertiesDialog`:**
     - Align writeable/readable text gating (`PropertyPanelRenderer.cpp:53-54`) with `ItemPropertiesDialog` (`isWriteable() || isReadable()` + existing text check) and align `Charges` / `Tier` gating (`L160-170, 318-326`) with `ItemPropertiesDialog` & `EntityPropertyService`.
     - Replace duplicated local `constexpr uint32_t kOtbmVersionV4 = 3u;` (`L160, 323`) and `kOtbmVersionV5 = 4u;` (`L512`) with one shared domain/core constant matching `IO::OtbmVersion`.

### 3B. Eliminate All Remaining 38 Narrow `path.string()` / `.generic_string()` Calls & `current_path()`
- **Verified Inventory (38 hits across 13 non-test files):**
  1. `ImguiMapEditor/Services/ConfigService.cpp` (11)
  2. `ImguiMapEditor/UI/Dialogs/Startup/AvailableClientsPanel.cpp` (4)
  3. `ImguiMapEditor/Services/Map/MinimapExportService.cpp` (4)
  4. `ImguiMapEditor/UI/Dialogs/Startup/RecentMapsPanel.cpp` (4)
  5. `ImguiMapEditor/UI/Utils/IconTextureCache.cpp` (3)
  6. `ImguiMapEditor/Services/ClientVersionRegistry.cpp` (3)
  7. `ImguiMapEditor/UI/PreferencesDialog.cpp` (2)
  8. `ImguiMapEditor/Presentation/Dialogs/ExportMinimapController.cpp` (2)
  9. `ImguiMapEditor/Services/RecentLocationsService.cpp` (1)
  10. `ImguiMapEditor/UI/Windows/MinimapWindow.cpp` (1)
  11. `ImguiMapEditor/Services/ClientAssetDetectorOps.cpp` (1)
  12. `ImguiMapEditor/Services/Map/MinimapExportOtmm.cpp` (1)
  13. `ImguiMapEditor/UI/Dialogs/MapCompatibilityPopup.cpp` (1)
- **Additional Path Fix:**
  - `ImguiMapEditor/Presentation/BackgroundRenderer.cpp:27-35`: replace `std::filesystem::current_path(ec) / "data" / "background.jpg"` with `Services::StoragePaths::findBundledFile("background.jpg")` (or injected asset path) so launching from an arbitrary working directory still finds `background.jpg`.
- **Definition of Done:** **0** narrow `path.string()` / `.generic_string()` calls across the entire non-test `ImguiMapEditor/` codebase; all conversions use `Utils::fromUtf8Path` / `Utils::toGenericUtf8Path` / `Utils::toUtf8Path` with `std::error_code`. Consider adding an automated guard in `tools/check_arch.py` once 0 hits remain.

### 3C. Eliminate `const_cast`, `std::memset`, Legacy `Brushes::BrushId` Aliases & Top `dynamic_cast` Clusters
- **Remaining 10 `const_cast` hits (6 files):**
  - `Brushes/Helpers/DoorResolveUtils.h` (3) — split const/mutable overloads or resolve via `BrushRegistry` mutable accessor.
  - `Services/Preview/AutoborderBrushPreviewHelpers.cpp` (2) — make helper/brush query methods `const`-correct instead of stripping `const`.
  - `Domain/ItemDefinitionStore.h` (2) — replace Scott Meyers `const_cast` forwarding with a small private `findImpl(auto &self, ...)` template (or C++23 deducing-this if enabled).
  - `IO/Compression/GzipCodec.cpp` (1), `IO/MemoryNodeFileReader.cpp` (1), `IO/NodeFileWriter.cpp` (1) — check whether third-party `zlib` (`z_const` / `Bytef*`) requires a C API boundary cast; keep/document ONLY true C API boundaries and eliminate any internal `const_cast`.
- **Remaining 9 `std::memset` hits (6 files):**
  - `UI/Dialogs/Import/ImportMonstersDialog.cpp` (1, covered in 1C) and `UI/Widgets/Properties/PropertyPanelRenderer.cpp` (1, covered in 3A).
  - `UI/Dialogs/Import/ImportMapDialog.cpp` (1) -> value-init or `std::string` (`imgui_stdlib.h`).
  - `Rendering/Resources/SpriteAtlasLUT.cpp` (2), `Application/Selection/SpriteContourBuilder.cpp` (1), `Application/Selection/UnifiedSilhouetteRaster.cpp` (3) -> replace `std::memset` with `std::ranges::fill` / `std::fill_n` (verify identical codegen in Release for hot `UnifiedSilhouetteRaster` clear path!).
- **Remaining 27 `Brushes::BrushId` / `Brushes::InvalidBrushId` aliases outside `Brushes/` (14 files):**
  - Migrate all 27 references in `Services/TileMetadataTransfer.h` (6), `Services/Map/GroundFloodFillBorderOps.cpp` (3), `Services/Selection/PostBorderizeSelectionTracker.{h,cpp}` (5), `Services/Map/MapCleanupService.cpp` (3), `Services/Map/Fill/ScatterEraseFillStrategies.cpp` (2), `Services/MapMergeService.cpp` (1), `UI/Windows/Palettes/WaypointPaletteView.cpp` (1), `Services/Preview/AutoborderBrushPreviewProvider.cpp` (1), `Services/Autoborder/DualGridBorderPlanner.cpp` (1), `Services/Autoborder/AutoborderResolvers.cpp` (1), `Services/Map/Fill/RoomOverlayFillStrategy.cpp` (1), `Services/Preview/AutoborderBrushPreviewHelpers.cpp` (1), and `Presentation/Overlays/DoorIndicatorOverlay.cpp` (1) to `Core::BrushId` / `Core::InvalidBrushId`.
- **Top `dynamic_cast` clusters (currently 130 hits across 42 non-test files):**
  - Prioritize hot & high-density brush/autoborder/fill files using `IBrush::getType()` + `static_cast` (or a small typed `Brushes::asBrush<T>(IBrush*)` helper in `Brushes/Core/BrushCast.h` checking `getType() == T::kStaticType`):
    1. `Brushes/DoodadVariationController.cpp` (10)
    2. `UI/Helpers/BrushTooltipCollector.cpp` (10)
    3. `Services/Autoborder/AutoborderEngine.cpp` (8)
    4. `Services/Autoborder/AlignedAutoborderResolvers.cpp` (8)
    5. `Services/Map/Fill/SurfaceFillStrategies.cpp` (6)
    6. `Brushes/Types/DoorBrush.cpp` (5)
    7. `Brushes/TileBrushMatchers.cpp` (5)
    8. `Services/Preview/BrushPreviewFactory.cpp` (5)
    9. `Services/Map/GroundFloodFillTarget.cpp` (5)
    10. `Brushes/Types/WallBrush.cpp` (4), `UI/Helpers/AllBrushesModel.cpp` (4), `Application/Selection/MagicWandTargetResolver.cpp` (4)

---

## 4. Package 4 — Test Suite Hygiene & Final `[P2]` Polish

### 4A. Rename 7 Pre-Existing Sprint-Named Test Files to Domain Names
Rename the remaining legacy sprint/phase/wave-named test files (updating `#include`s and explicit `add_tme_test(...)` registrations in `ImguiMapEditor/CMakeLists.txt` — preserving all CTest coverage):
1. `Tests/AutoborderSmokePhase1.h` (356L) -> `Tests/AutoborderCoreCases.h`
2. `Tests/CarpetSmokePhase1.h` (191L) -> `Tests/CarpetCoreCases.h`
3. `Tests/WallBrushSmokePhase1.h` (246L) -> `Tests/WallBrushCoreCases.h`
4. `Tests/Gate2RegressionTests.cpp` (488L) -> `Tests/BrushLayerOrderingTests.cpp` (match exact test domain inside file)
5. `Tests/Phase3BrushPolishTests.cpp` (473L) -> `Tests/BrushStrokePolishTests.cpp` (match exact test domain inside file)
6. `Tests/Wave17AutoborderEdgeTests.h` (316L) -> `Tests/AutoborderEdgeCases.h`
7. `Tests/Wave17AutoborderFeaturesTests.h` (491L) -> `Tests/AutoborderFeatureCases.h`

### 4B. Split / Trim Test Files Approaching the 750-Line Cap
Maintain comfortable headroom (`<= ~600` lines per file) so future regression tests never trip `check_arch.py`:
- `ImguiMapEditor/Tests/SilhouetteOverlayGlTests.cpp` (739L) -> extract GPU preview atlas overlay tests into a sibling `.h` or dedicated GL test target.
- `ImguiMapEditor/Tests/WallPushPullTests.cpp` (736L) -> split push-vs-pull / corner-preservation cases into cohesive domain headers.
- `ImguiMapEditor/Tests/ItemDatabaseResolverTest.cpp` (735L) -> split OTB/SRV/DAT/XML precedence fixtures into a helper header.
- `ImguiMapEditor/Tests/BucketRegionCollectorTests.cpp` (730L) -> split ground vs room-overlay collector cases.
- `ImguiMapEditor/Tests/EntityPropertyAndDialogTests.cpp` (719L) -> keep dialog vs service unit suites cleanly separated if further cases are added in Package 3A.

### 4C. Final `[P2]` Architectural & Hygiene Nits
1. **`ImguiMapEditor/Application.h:39-48`:** Remove redundant forward declarations (`SessionWiringService` and `namespace AppLogic { HotkeyController; MapInputController; MapOperationHandler; SearchController; SessionLifecycleManager; ClipboardService; }`) whose concrete headers are already `#include`d at `L2-32` (verify `ClipboardService` inclusion before removing).
2. **`ImguiMapEditor/Core/BrushModeKey.h:13-17`:** Explicitly `= delete` copy/move constructors and assignment operators (`BrushModeKey(const BrushModeKey&) = delete;`, `BrushModeKey(BrushModeKey&&) = delete;`, etc.) so the unforgeable passkey cannot be copied or stashed across boundaries once constructed by `CanvasModeCoordinator`.
3. **`PreviewOverlay` `clipEps` parity:** Align the hard-coded `0.5f` epsilon in `Presentation/Overlays/PreviewOverlayAtlasRenderer.cpp:120` with `const float clipEps = std::min(0.5f, tileSizePx * 0.1f);` in `Presentation/Overlays/PreviewOverlayTileRenderer.cpp:165` via a single shared helper in `Presentation/Overlays/PreviewMultiCellLayout.h` (or `PreviewRenderTraversal.h`) so low-zoom covered-cell clipping stays pixel-identical between the Atlas and Tile preview paths.
4. **`beginBucketHold()` vs `magicWandToggled_` UX parity:** Audit `Application/Coordination/CanvasModeCoordinator.cpp:207-209` and `UI/Map/MapPanelInput.cpp` for press-and-hold `Ctrl+D` bucket behavior while `magicWandToggled_` is active; verify and cover the exact expected state transition with a dedicated `CanvasModeCoordinatorTests` case.
5. **`ImguiMapEditor/Utils/AsciiStringUtils.h:39-43, 58-61, 81-84`:** Trim redundant forwarding aliases (`trimAscii` -> `trimAsciiWhitespace`, `equalsInsensitive` -> `equalsIgnoreCaseAscii`, `compareInsensitive` -> `compareIgnoreCaseAscii`) by standardizing call sites on one canonical name per operation.

---

## 5. Verification Commands & Mandatory Review Gates

Run after **every** package (1, 2, 3, 4) and after **any** post-review fix:

```powershell
# 1. Static architecture & lookup-table guards (Package 2+ must pass with NO tools/arch_allowlist.json)
python tools/check_arch.py
python tools/generate_lookup_tables.py --check

# 2. Windows build & FULL unfiltered CTest suite (ZERO -E exclusions!)
.\tools\build.ps1 -AllTests
ctest --test-dir build-ninja --output-on-failure

# 3. Safe app binary build (NEVER kill a running TibiaMapEditor.exe)
$proc = Get-Process TibiaMapEditor -ErrorAction SilentlyContinue
if (-not $proc) { .\tools\build.ps1 -App } else { Write-Warning "TibiaMapEditor.exe running; skipped -App build." }
```

```bash
# Linux CI / Remote Sandbox equivalent
python3 tools/check_arch.py
python3 tools/generate_lookup_tables.py --check
cmake --build build --parallel
xvfb-run -a ctest --test-dir build --output-on-failure
```

### Mandatory Read-Only Review Gates (Before Declaring Any Package Complete)
1. **Cold Architectural & Modern C++ Review (`arch-code-reviewer`):**
   - Run strictly read-only on the full diff; require **`APPROVE`** or **`APPROVE WITH NITS`** with **0 `[P0]`** and **0 `[P1]`** findings.
2. **Adversarial Plan & Parity Audit (`plan-auditor`):**
   - Run strictly read-only against this plan, `AGENTS.md`, and fresh `LastTest.log` (with `LastTestsFailed.log` absent); require **`VERDICT: PASS`**.
3. **Final Hygiene Check:**
   - Clean `git status --short` after logical commits, 0 narrow `path.string()` in non-test code (post-Package 3B), `tools/arch_allowlist.json` absent (post-Package 2), and `91/91`+ unfiltered tests green (post-Package 1D).
