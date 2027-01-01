> [!CAUTION]
> This is not YET a fully finished app. It is a work in progress. Please report any issues in the Issues tab.

<h1 align="center">TIME - Tibia ImGui Map Editor</h1>

<p align="center">
  <strong>A Modern, Community-Driven 2D Tile-Based Map Editor for Open Tibia.</strong>
</p>

<img width="2554" height="1387" alt="TIME screenshot" src="https://github.com/user-attachments/assets/dac2c242-a2f3-4a9f-b2a3-23929fd90c3b" />

<p align="center">
  <img src="https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus" alt="C++20">
  <img src="https://img.shields.io/badge/SDL3-SDL__GPU-1F6FEB" alt="SDL3 + SDL_GPU">
  <img src="https://img.shields.io/badge/Shaders-HLSL%20%28SPIR--V%2FDXIL%2FMSL%29-8A2BE2" alt="HLSL">
  <img src="https://img.shields.io/badge/Dear%20ImGui-1.93.1%20docking-2E8B57" alt="Dear ImGui">
</p>

<p align="center">
  <a href="#features">Features</a> |
  <a href="#quick-start">Quick Start</a> |
  <a href="#architecture">Architecture</a> |
  <a href="#tests--verification">Tests</a> |
  <a href="#contributing">Contributing</a> |
  <a href="#license">License</a>
</p>

<p align="center">
  <strong>Disclaimer:</strong><br>
  <strong>This application was developed largely with Agentic AI tools.</strong><br>
  <strong>Contributors are welcome as long as repository rules and architecture are respected.</strong>
</p>

---

## Features

- **RME (Remere's Map Editor) parity focus** - stack ordering, context menus, hangables, selection, search, properties, replace tool, and brush behaviors tracked in **[docs/INDEX.md](docs/INDEX.md)**.
- **Full brush suite (20 `BrushType` values)** - Ground (auto-border), Border, Optional Border, Wall, Wall Decoration, Door, Table, Carpet, Doodad (variations & atomic composites), Raw, Eraser, Creature, Spawn, House, House Exit, Waypoint, Flag, TownTemple, Zone, and Placeholder.
- **Plan-then-apply & preview/commit parity** - `AutoborderEngine::planInto()` produces pure `TileDiffList`s shared by both commit and preview, with deterministic seeds for randomized previews.
- **Multi-tab editing & LZ4 undo/redo** - per-tab `EditorSession` with ring-buffered LZ4-compressed tile and selection snapshots.
- **Native SDL3 + `SDL_GPU` rendering (Vulkan, D3D12, Metal)** - precompiled HLSL shaders (`tile_batch`, `sprite_batch`, `color_overlay`, `light_overlay`, `minimap`, `silhouette_overlay`, `floor_fade`, `tile_mask_overlay`, and compute `tile_patch`), 4096x4096 texture atlases, async sprite streaming via `SpriteUploadStager`, dynamic lighting, and minimap.
- **Strict Canary/Crystal vs TFS format support** - OTBM (`V1`-`V5`, read/write + ID converter), SEC sector maps (read), OTB, SRV, SPR, versioned DAT (`7.10`-`10.10+`), Protobuf `appearances.dat` (Canary/Crystal), split `*-monster.xml`/`*-npc.xml` and `*-zones.xml` sidecars, and RME XML definitions.
- **Single source of truth for item metadata** - `Services::ItemDefinitionResolver` merges OTB/SRV/DAT/Protobuf/XML once into `Domain::ItemDefinitionStore`.
- **Customizable UI** - Dear ImGui `v1.93.1` docking workspace, 16 built-in themes, `Verdana` 3-size typography, ribbon toolbar, dockable palettes, browse-tile inspector, time-sliced map-wide search, and Advanced Replace Tool with OKLab visual similarity.

---

## Quick Start

### Windows (Ninja + vcpkg - recommended)

```powershell
git clone https://github.com/Open-Tibia-Tools/tibia-imgui-map-editor.git
cd tibia-imgui-map-editor
.\build_ninja.bat
```

Output: `build-ninja/TibiaMapEditor.exe` (build log in `build_ninja.log`, updates root `compile_commands.json`).

For fast incremental builds, test runs, and git worktree bootstrapping:

```powershell
.\tools\bootstrap_worktree.ps1 -BuildCore -MaxParallelJobs 4
.\tools\build.ps1 TibiaMapEditorCore
.\tools\build.ps1 BrushSmoke -Test
.\tools\build.ps1 -AllTests -Headless -Test
```

### Linux & CMake Presets (vcpkg-only)

See **[ImguiMapEditor/BUILD.md](ImguiMapEditor/BUILD.md)** and **[ImguiMapEditor/CMakePresets.json](ImguiMapEditor/CMakePresets.json)** for prerequisites, offline HLSL shader compilation (`sdl3-shadercross`), and Linux build instructions.

---

## Architecture

All C++20 source code lives under `ImguiMapEditor/` (no `file(GLOB)` - explicit `*_SOURCES` lists in `ImguiMapEditor/CMakeLists.txt`). Code builds into two static libraries: **`TibiaMapEditorEngine`** (ImGui-free core: `Domain`, `IO`, `Services`, `Brushes`, `Rendering`) and **`TibiaMapEditorCore`** (UI/Platform/Application + Dear ImGui), linked by `TibiaMapEditor` and CTest executables.

| Layer (`ImguiMapEditor/`) | Responsibility |
| --- | --- |
| `Core/`, `Utils/` | Centralized constants (`Config.h`, `BrushId.h`, `ThemeType.h`), feedback interfaces (`Core/Feedback/`), and pure stateless helpers. |
| `Platform/` | SDL3 windowing, ImGui `SDL_GPU` backend (`ImGuiBackend`), file dialogs (`SdlFileDialogService`), platform paths, and launcher. |
| `Domain/` | Pure data models (`ChunkedMap`, `Chunk`, `Tile`, `Item`, `ItemDefinitionStore`, `MapFormatProfile`, `History/`, `Selection/`, `Search/`, `Zones/`). |
| `IO/` | Binary & XML/TOML readers/writers (OTBM, SEC, OTB, SRV, SPR, DAT, Protobuf, zones, XML/JSON/TOML). |
| `Services/` | Business logic (`ClientDataService`, `ItemDefinitionResolver`, `SettingsRegistry`, `Autoborder/`, `Brushes/` lookups, `Preview/`, `Map/`, `Selection/`, `Replace/`). |
| `Brushes/` | `BrushSystem`, `BrushRegistry`, `BrushController`, `Xml/BrushXmlReader`, `Core/IBrush`, `Types/`, `Behaviors/`, `Data/`. |
| `Rendering/` | Native `SDL_GPU` + HLSL pipeline (100% ImGui-free): `Core/`, `Backend/`, `Sprites/`, `Frame/`, `Camera/`, `Map/`, `Tile/`, `Passes/`, `Light/`, `Minimap/`, `Overlays/`, `Resources/`, `Visibility/`. |
| `Controllers/` | Input and UI-to-service coordination (`Hotkey`, `MapInput`, `Replace`, `Search`, `Startup`, `Window`, `Workspace`). |
| `Application/` | Lifecycle and wiring (`EditorSession`, `MapTabManager`, `MapLoadingService`, `SessionWiringService`, `SessionLifecycleManager`, `UIFactory`, `CallbackMediator`, `DialogContainer`, `Coordination/`, `Frame/RenderOrchestrator`). |
| `Presentation/` | Top-level `MainWindow`, `MenuBar`, `StatusBar`, `BackgroundRenderer`, `Overlays/` (`OverlayManager`), and `Dialogs/*Controller`. |
| `UI/` | ImGui views only (`Core/Theme`, `Core/Typography`, `Map/`, `Panels/`, `Ribbon/`, `Widgets/`, `Windows/`, `Dialogs/`). |

For full contributor contracts, invariants, and wiring guides, see **[AGENTS.md](AGENTS.md)** and **[docs/INDEX.md](docs/INDEX.md)**.

---

## Tests & Verification

```powershell
# Architecture, layer boundaries, generated lookup tables, shader manifest, and doc checks
python tools/check_arch.py
python tools/check_docs.py

# Verify generated brush lookup tables and precompiled HLSL shaders
python tools/generate_lookup_tables.py --check
python tools/compile_shaders.py --check

# Run headless CTest suites (skips gpu-labeled tests)
ctest --test-dir build-ninja -LE gpu --output-on-failure

# Run all CTest suites (requires a Vulkan, D3D12, or Metal adapter)
ctest --test-dir build-ninja --output-on-failure
```

---

## Contributing

See **[CONTRIBUTING.md](CONTRIBUTING.md)** and **[AGENTS.md](AGENTS.md)** before opening a PR.

1. Keep `python tools/check_arch.py` and `python tools/check_docs.py` green (enforced by CI and `.agents/hooks.json`).
2. Do not hand-edit `ImguiMapEditor/Services/Brushes/*LookupTable.inc` (update `tools/generate_lookup_tables.py`) or `ImguiMapEditor/shaders/compiled/` / `ImguiMapEditor/Rendering/Resources/ShaderMetadata.h` (run `tools/compile_shaders.py`).
3. Register new `.cpp` files explicitly in `ImguiMapEditor/CMakeLists.txt` and add standalone `require(...)` tests under `ImguiMapEditor/Tests/`.
4. For porting features from RME Redux, follow `.agents/skills/rme-migrate/SKILL.md` and keep `docs/INDEX.md` and `docs/architecture/` aligned when architectural contracts change.

---

## Credits & Acknowledgments

- Project Lead: [@karolak6612](https://github.com/karolak6612)
- **Remere's Map Editor, Object Builder, Item Editor, OTClient/V8** developers for foundational work
- **Open Tibia** community for format specifications
- **Dear ImGui** by Omar Cornut

---

## License

This project is licensed under the **AGPL v3** - see [LICENSE](LICENSE) for details.

> [!CAUTION]
> Tibia is a registered trademark of CipSoft GmbH. This project is not affiliated with, endorsed by, or connected to CipSoft GmbH in any way. It is a community tool for Open Tibia servers and is provided "as is", without warranty of any kind.
