# AGENTS.md - Tibia ImGui Map Editor

C++20 / SDL3 / `SDL_GPU` (Vulkan, D3D12, Metal) / HLSL / Dear ImGui (`v1.93.1-docking`) Tibia map editor with **RME parity** as baseline.

Subdirectory rules: [Rendering/AGENTS.md](ImguiMapEditor/Rendering/AGENTS.md), [UI/AGENTS.md](ImguiMapEditor/UI/AGENTS.md), [Services/AGENTS.md](ImguiMapEditor/Services/AGENTS.md), [Tests/AGENTS.md](ImguiMapEditor/Tests/AGENTS.md). Active docs: `docs/INDEX.md`.

## 1. Core Rules

- **Zero Workarounds & Zero Technical Debt (non-negotiable)**: workarounds, symptom-masking guards, shadow booleans, dead enum/fallback branches, dual sources of truth, and "temporary" band-aids are strictly forbidden. When a bug, regression, or feature gap originates from underlying technical debt, refactor the root cause and eliminate the debt outright rather than patching around it. Reviewers treat violations as blocking `[P0]`/`[P1]` `REQUEST CHANGES` / `FAIL` findings.
- **No business logic in `Application.cpp`**: composition root and main-loop wiring only.
- **DRY**: check `Utils/`, `UI/Utils/`, `Rendering/Utils/`, and existing services before writing helpers.
- **No singletons/globals**: inject dependencies explicitly via constructors or designated-initializer `Context` structs (non-owning refs/ptrs).
- **~750-line soft guideline**: treat ~750 lines/file and ~150 lines/function (target 40-80) as **soft guidelines**. Extract collaborators when responsibilities mix; never split one class across `Foo2.cpp` (`check_arch.py` warns only).
- **Review-ready (`arch-code-reviewer`)**: no dead code, unused `#include`s, changelog comments, `if (newSvc) ... else legacy` fallbacks, or tautological tests. Design for the **3-month rule** (traits/polymorphism/tables, not shotgun surgery).
- **Plan-then-apply & preview parity**: `AutoborderEngine::planInto(...)` emits a pure `TileDiffList` using `AutoborderScratch` without mutating `ChunkedMap`, shared by `applyPlannedIntentWithHistory()` and `AutoborderBrushPreviewProvider`. Deterministic seeds come from `PreviewService::getCurrentSeed()`.
- **Single item-metadata source**: only `Services::ItemDefinitionResolver` merges OTB/SRV/DAT/XML into `Domain::ItemDefinitionStore`. Callers never branch on origin.
- **Generated files (never hand-edit)**: `Services/Brushes/*LookupTable.inc` (`tools/generate_lookup_tables.py --check`); `shaders/compiled/**` and `Rendering/Resources/ShaderMetadata.h` (`tools/compile_shaders.py --check`).
- **RME parity oracle**: `docs/INDEX.md`, `docs/architecture/ground-brush-pipeline.md`, and read-only RME Redux (resolve via `.agents/skills/rme-migrate/scripts/find_rme_ref.ps1`).
- **Rule-file cap**: Antigravity truncates rules at 24,000 B; `tools/check_arch.py` enforces `<= 22,000` B on every `AGENTS.md`/`GEMINI.md`. Keep runbooks in `.agents/skills/`.

## 2. Build, Targets & Tests

All source lives in `ImguiMapEditor/` (no `src/`). `ImguiMapEditor/CMakeLists.txt` lists `.cpp` files **explicitly** (no `file(GLOB)`).

- **Libraries**: `TibiaMapEditorEngine` (ImGui-free: `Domain`, `IO`, `Services`, `Brushes`, `Rendering`) and `TibiaMapEditorCore` (Platform/App/Controllers/Presentation/UI + ImGui); `TibiaMapEditor` and CTest targets link `TibiaMapEditorCore`.
- **Windows builds**: `build_ninja.bat` (fast dev default: app-only, `IPO=OFF`, shared `%LOCALAPPDATA%\tme-cache` vcpkg/ImGui/ccache, `lld-link`; pass `--full` for tests + benchmarks + `IPO=ON`, uncached). Outputs `build-ninja/TibiaMapEditor.exe` + root `compile_commands.json`. Fast worktree commands:
  ```powershell
  .\tools\bootstrap_worktree.ps1 -BuildCore -MaxParallelJobs 4
  .\tools\build.ps1 TibiaMapEditorCore
  .\tools\build.ps1 BrushSmoke -Test
  .\tools\build.ps1 -AllTests -Headless -Test
  .\tools\build.ps1 -App
  ```
- **Presets / Linux**: `ImguiMapEditor/CMakePresets.json` (`x64-Dev`/`build-dev`, `x64-Debug`, `x64-Release`, `x64-Release-Fast`), `ImguiMapEditor/BUILD.md`.
- **Tests**: standalone `require(...)` tests via `Tests/TestEntry.h` (`TME_TEST_MAIN(<Name>)`) and `add_tme_test(...)` (164 total; 18 `gpu`, 2 `local_assets` returning 77 when `TME_TESTY_DIR` is unset). With `TME_CONSOLIDATE_TESTS=ON` (default), tests compile into 4 runners (`TmeEngineTestsRunner`, `TmeEngineGpuTestsRunner`, `TmeCoreTestsRunner`, `TmeCoreGpuTestsRunner`) with per-test alias targets and `ENGINE_ONLY` support:
  ```powershell
  ctest --test-dir build-ninja --output-on-failure         # all
  ctest --test-dir build-ninja -LE gpu --output-on-failure # headless
  ```
- **Compiler & CI**: `CMAKE_CXX_STANDARD 20` (`REQUIRED ON`), `/W3 /we4715 /external:anglebrackets /external:W0` (MSVC), `-Wall -Wextra -Werror=return-type` (GCC/Clang). `PchEngine.h`/`PchUi.h` are `PRIVATE` (keep files self-contained). Build options: `TME_USE_LLD=ON`, `TME_BUILD_GPU_TESTS=ON`, `TME_CONSOLIDATE_TESTS=ON`, `TME_UNITY_BUILD=OFF`. `TibiaMapEditorAssets` runs `tools/sync_assets.py` (stat-cached). CI (`.github/workflows/build.yml`) runs `check_arch.py`, `python-tests`, `ctest -LE gpu`, and software-GPU pilot tests on `ubuntu-26.04` and `windows-2025` (IPO on `main`/tags/`workflow_dispatch`).

## 3. Layout & Layer Rules

| Dir (`ImguiMapEditor/`) | Responsibility |
| --- | --- |
| `Core/`, `Utils/` | Constants (`Config.h`, `BrushId.h`, `ThemeType.h`, `FloorIterator.h`), `Core/Feedback/` contracts, pure `Utils/`. |
| `Platform/` | `SdlWindow`, `ImGuiBackend`, `SdlFileDialogService`, `SdlPlatformPaths`, `SdlSystemLauncher`. |
| `Domain/` | `ChunkedMap`, `Chunk`, `Tile`, `Item`, `Position`, `ItemDefinitionStore`, `MapInstance`, `OpaqueTileData`, `OtbmVersion`, `ICoordinateTransformer`, `History/`, `Selection/`, `Search/`, `Tileset/`, `Palette/`, `Zones/`. |
| `IO/` | OTBM (`Otbm/`), OTB, SRV, SPR, DAT (`Readers/DatReaderV*`), SEC (`Sec/`), XML/TOML/JSON, Protobuf, `Spawns/`, `Zones/`, `Loader/SourceFragments.h`. |
| `Services/` | `ClientDataService`, `ItemDefinitionResolver`, `SettingsRegistry`, `Feedback/`, `Autoborder/`, `Brushes/`, `Preview/`, `Map/`, `Properties/`, `Replace/`, `Search/`, `Selection/`, `MapMergeService`. |
| `Brushes/` | `BrushSystem`, `BrushRegistry`, `BrushController`, `Core/` (`IBrush`, `BrushBase`), `Types/`, `Behaviors/`, `Data/`, `Enums/`, `Xml/`. |
| `Rendering/` | ImGui-free `SDL_GPU` + HLSL: `Core/`, `Backend/`, `Sprites/` (`SpriteManager`, `SpriteAsyncLoader`, `CreatureSpriteService`, `UiOutfitSpriteCompositor`, `UiSpriteFactory`), `Frame/`, `Camera/`, `Map/`, `Tile/`, `Passes/`, `Light/`, `Minimap/`, `Overlays/`, `Resources/ShaderMetadata.h`, `Selection/`, `Utils/`, `Visibility/`. |
| `Controllers/` | `Hotkey`, `MapInput`, `Replace`, `Search`, `Startup`, `Window`, `Workspace`. |
| `Application/` | `EditorSession`, `MapTabManager`, `MapLoadingService`, `SessionWiringService`, `SessionLifecycleManager`, `UIFactory`, `CallbackMediator`, `DialogContainer`, `AppStateManager`, `ClientVersionManager`, `Coordination/`, `Frame/RenderOrchestrator`. |
| `Presentation/` | `MainWindow`, `MenuBar`, `StatusBar`, `BackgroundRenderer`, `Overlays/` (`OverlayManager`), `Dialogs/*Controller`. Use `Core::UserFeedback::IFeedbackSink` / `FeedbackService`. |
| `UI/` | ImGui views only: `Map/`, `Panels/`, `Preferences/`, `Ribbon/`, `Widgets/`, `Windows/`, `Dialogs/`, `DTOs/`, `Helpers/`, `Utils/`, `Core/` (`Theme.h`, `Typography.h`, `SlotChrome.h`). |

**Forbidden dependencies**: `Core -> outer` (except frozen 13-entry `PRE_EXISTING_CORE_FWD_ALLOWLIST`), `Domain -> outer`, `IO -> Services/Rendering/UI/Presentation/Controllers/Application`, `Platform -> UI/Presentation/Controllers/Application/Services/Brushes`, `Brushes -> UI/Presentation/Controllers/Application/Rendering/Platform`, `Services -> UI/Rendering/Presentation/Controllers/Application`, `Rendering -> UI/Presentation/Controllers/Application` (or `<imgui.h>`), `UI -> Application/Presentation`, `Presentation -> Application`, `Controllers -> Controllers` or `UI/Widgets`, `<SDL3/*.h>`/`<SDL3/SDL_gpu.h>` outside `Rendering/`/`Platform/`/`Tests/`, any layer -> `Application.h`/`.cpp`.

`python -B tools/check_arch.py` (hooks + CI) blocks forbidden `#include`s/layer refs (`../`, `glad`, `GLFW`, `nfd`, `ImGuiNotify`), raw `SDL_GPU`/`GLuint`/`SDL_WINDOW_OPENGL`/`SDL_GL_` symbols, `<imgui.h>` in `Rendering/`, unregistered `.cpp`, `.hpp`, untracked `TODO`/`FIXME` without `(#issue)`, narrow `.string()`/`.generic_string()`, `FormatMessageA`, bare `ec.message()`, unguarded `resolveVersionDataDir`/`readString` paths, `AGENTS.md`/`GEMINI.md` > 22 KB, stale `*LookupTable.inc`, stale shaders (`compile_shaders.py --check`), and `tools/check_docs.py` (skip with `--skip-docs`). `> 750` lines warns only.

## 4. Ownership & Lifecycle

- **App-scoped** (`Application.h`): `SettingsRegistry`, `ClientVersionManager`, `RenderingManager`, `MapTabManager`, `BrushSystem`, `UIComponentContainer`, `DialogContainer`, `SessionLifecycleManager`, `SessionWiringService`. Init order: `initializePlatform()`, `initializeServices()`, `initializeWorkspace()`.
- **Session-scoped** (`EditorSession`): `Domain::MapInstance` (`ChunkedMap`, `HistoryManager`, path/dirty), `SelectionService`, `ViewState`, `MinimapState`, `IngamePreviewState`, `BrowseTileState`, `PreviewService`. GPU `RenderState` lives in `RenderingManager` keyed by `SessionID`; `MapRenderer` is shared.
- **RAII**: `std::unique_ptr` sole, `std::shared_ptr` shared, raw ptr/ref non-owning; GPU handles via `Rendering/Core/GpuHandles.h`.
- **Main loop (`Application::run()`)**: (1) `platform_manager_.update()`, (2) `update()` (file dialogs, `version_manager_.update()`, `search_controller->processFrame()`, `replace_controller->processFrame()`, `state_manager_.update()`), (3) `render()` (`RenderOrchestrator::render(ctx)`), (4) `processDeferredActions()` & `processPendingMapLoad()`. Never destroy tabs or reload maps mid-render. `shutdown()` calls `gpu_device->waitForIdle()` then ImGui -> GPU -> Window.
- **Wiring**: `UIFactory::create(UIFactoryContext)` returns `UIComponentContainer`; `CallbackMediator::wireAll(ctx)` runs once at startup; `DialogContainer` stores **value** members rendered by `RenderOrchestrator::renderDialogs()`.

## 5. Domain Invariants & Locked Rules

- **Coordinates (`Core/Config.h`)**: `TILE_DIMENSION=32`, `TILE_SIZE=32.0f`, `CHUNK_SIZE=32`, `ATLAS_SIZE=4096`, `MIN_FLOOR=0`, `GROUND_LAYER=7`, `MAX_FLOOR=15`. Owners: `MapViewCamera` (`UI/Map/`, `ICoordinateTransformer`), `ViewCamera` (`Rendering/Camera/`, **floor-independent** matrix), and `Core::FloorIterator::getFloorOffset(current_floor, tile_z)` (world px: `float(GROUND_LAYER - tile_z) * TILE_SIZE` for `z <= 7`, `float(current_floor - tile_z) * TILE_SIZE` underground).
- **Undo/Redo (`Domain::History::HistoryManager`)**: LZ4 `TileSnapshot` ring buffer (`HistoryBuffer`). Call `beginOperation(...)`, `recordTileBefore(...)` (or `recordTileAndNeighborsBefore(...)`) before mutating, then `endOperation(map, selection)`. Prefer `applyPlannedIntentWithHistory()`.
- **Brushes & Previews**: All **20** `BrushType` values (`Brushes/Core/IBrush.h`): `Raw`, `Doodad`, `Ground`, `Wall`, `WallDecoration`, `Table`, `Carpet`, `Border`, `Door`, `Creature`, `Spawn`, `House`, `HouseExit`, `Waypoint`, `TownTemple`, `Flag`, `Zone`, `OptionalBorder`, `Eraser`, `Placeholder`. One active `IPreviewProvider` per session via `BrushPreviewFactory`.
- **Locked Rules (`docs/architecture/locked-product-rules.md`)**:
  - Explicit user paths never mix with bundled `data/<ver>/` defaults (missing = error).
  - Spawn radius `>= 1` only (normalize non-positive XML radii on load).
  - `MIN_SPAWN_TIME = 10` / `min_spawn_time_sec = 10` globally.
  - Canary/Crystal are Protobuf-only (`appearances.dat`, never `items.otb`), `OTBM_TILE_ZONE (19)` + `*-zones.xml`, split `*-monster.xml`/`*-npc.xml` (`MixedSpawnExtractor` auto-splits mixed spawns). Wire tag `OTBM_ATTR_ATTRIBUTE_MAP (128)` and OTBM v6 are permanently unsupported (`Domain::OtbmVersion` ends at `V5`).

## 6. Worktrees & PowerShell 5.1

- **Active worktree only**: build/read inside the active worktree (never cross-read the main checkout or another worktree). Refresh worktree `build-ninja/` and root `compile_commands.json` with `.\tools\bootstrap_worktree.ps1 -BuildCore -MaxParallelJobs 4`.
- **RME Redux**: resolve via `.agents/skills/rme-migrate/scripts/find_rme_ref.ps1` (`$env:RME_REF_DIR` -> `../remeres-map-editor-redux` -> `git-common-dir` parent sibling).
- **PowerShell 5.1**: use `;` + `$LASTEXITCODE` (never `&&`/`||`), and PowerShell cmdlets instead of POSIX utilities.

## 7. C++20 & ImGui Conventions

- **Naming & headers**: `MapEditor::<Layer>` (`Application/` uses `MapEditor::` / `MapEditor::AppLogic::`). `PascalCase` types/files/enums, `camelCase` functions, `snake_case_` members, `UPPER_SNAKE_CASE` constants. `#pragma once`, `.h`/`.cpp` only; include order: matching header -> std -> third-party -> project.
- **Modern C++20**: `CMAKE_CXX_STANDARD 20` is active - no C++23/26 headers (`<expected>`, `<print>`, `std::ranges::to`, deducing `this`) unless bumping CMake. Prefer `std::array`/`std::span`/`std::string_view`, `std::optional`/`std::variant`/`std::visit`, `enum class`, designated-initializer structs, `std::format`/`fmt`, `std::from_chars`, `std::ranges`, `constexpr`, `requires`, explicit widths, `nullptr`, `[[nodiscard]]`, strict `const`, RAII, `u8string()` + `Utils::formatErrorCode(ec)`. Reject owning `new`/`delete`, C arrays, C casts, `printf`/`sprintf`/`atoi`, `std::tolower(char)`, string-prefix hacks, bare `catch(...)`. Log via `spdlog`.
- **UI/CTA/Typography**: see `.agents/skills/tme-cta-ui/SKILL.md` and [ImguiMapEditor/UI/AGENTS.md](ImguiMapEditor/UI/AGENTS.md) (Pattern A/B CTA, square icon-only toolbars, **Verdana** 3-role `Typography::ScopedFont`, no `SetWindowFontScale`, ASCII-safe labels, `PushID`/`PopID`).

## 8. Quick Wiring

| Task | Touch |
| --- | --- |
| New `.cpp` | Matching `*_SOURCES` list in `ImguiMapEditor/CMakeLists.txt`. |
| New service | `Services/`, own in `Application.h` (`initializePlatform`/`initializeServices`/`initializeWorkspace`) or `SettingsRegistry`; add to `UIFactoryContext`. |
| New setting | `Services/SettingsRegistry` (never serialize in `Domain/`). |
| New dialog | `.agents/skills/add-dialog/SKILL.md` (`UI/Dialogs/`, `DialogContainer` value, `RenderOrchestrator::renderDialogs()`, `UiCallbackWiring`/`DialogCallbackWiring`). |
| New brush | `.agents/skills/add-brush/SKILL.md` (`Brushes/Types/`, `BrushRegistry`, `BrushPreviewFactory`, `Tests/`). |
| Lookup table | `tools/generate_lookup_tables.py` (`--check`). |
| HLSL shader | `.agents/skills/shader-change/SKILL.md` (`shaders/src/*.hlsl` -> `tools/compile_shaders.py`). |
| New hotkey | `Domain/HotkeyDefinitions.h` -> `Services/HotkeyRegistry` -> `Controllers/HotkeyController`. |
| New overlay | `Presentation/Overlays/`, `OverlayManager`, `Services/ViewSettings`. |
