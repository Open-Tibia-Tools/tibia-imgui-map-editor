> [!CAUTION]
> This is not YET a fully finished app. It is a work in progress. Please report any issues in the Issues tab.

<h1 align="center">TIME - Tibia ImGui Map Editor</h1>

<p align="center">
  <strong>A Modern, Community-Driven 2D Tile-Based Map Editor for Open Tibia.</strong>
</p>

<img width="2554" height="1387" alt="TIME screenshot" src="https://github.com/user-attachments/assets/dac2c242-a2f3-4a9f-b2a3-23929fd90c3b" />

<p align="center">
  <img src="https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus" alt="C++20">
  <img src="https://img.shields.io/badge/OpenGL-3.3%2B-5586A4?logo=opengl" alt="OpenGL">
  <img src="https://img.shields.io/badge/Dear%20ImGui-1.92.8%20docking-2E8B57" alt="Dear ImGui">
</p>

<p align="center">
  <a href="#features">Features</a> •
  <a href="#quick-start">Quick Start</a> •
  <a href="#architecture">Architecture</a> •
  <a href="#tests--verification">Tests</a> •
  <a href="#contributing">Contributing</a> •
  <a href="#license">License</a>
</p>

<p align="center">
  <strong>Disclaimer:</strong><br>
  <strong>This application was developed largely with Agentic AI tools.</strong><br>
  <strong>Contributors are welcome as long as repository rules and architecture are respected.</strong>
</p>

---

## Features

- **RME (Remere's Map Editor) parity focus** — stack ordering, context menus, hangables, and brush behaviors tracked in [`docs/`](docs/).
- **Full brush suite (17 types)** — Ground (auto-border), Wall & Wall Decoration, Door, Table, Carpet, Doodad (with variations & composites), Optional Border, Raw, Eraser, Creature, Spawn, House, House Exit, Waypoint, Flag, and Placeholder.
- **Plan-then-apply & preview/commit parity** — `AutoborderEngine::plan()` produces pure `TileDiffList`s shared by both commit and preview, with deterministic seeds for randomized previews.
- **Multi-tab editing & LZ4 undo/redo** — per-tab `EditorSession` with ring-buffered LZ4-compressed tile & selection snapshots.
- **Fast OpenGL rendering** — cached VBO chunk path (`tile_batch`) + dynamic `SpriteBatch` (`sprite_batch`), 4096×4096 texture atlases, async double-buffered PBO sprite loading, dynamic lighting, and minimap.
- **Format support** — OTBM (read/write + server↔client ID converter), SEC sector maps (read), OTB, SRV, SPR, versioned DAT (`7.10`–`10.10+`), and RME XML definitions (`materials`, `brushes`, `items`, `creatures`, `tilesets`, `palettes`, `houses`, `spawns`, `waypoints`).
- **Single source of truth for item metadata** — `ItemDefinitionResolver` merges OTB/SRV/DAT/XML once into `Domain::ItemDefinitionStore`.
- **Customizable UI** — Dear ImGui docking workspace, 16 built-in themes, ribbon toolbar, dockable palettes, browse-tile window, and time-sliced map-wide search.

---

## Quick Start

### Windows (Ninja + vcpkg — recommended)

```powershell
git clone https://github.com/karolak6612/tibia-imgui-map-editor.git
cd tibia-imgui-map-editor
.\build_ninja.bat
```

Output: `build-ninja/TibiaMapEditor.exe` (build log in `build_ninja.log`, updates root `compile_commands.json`).

### Linux / CMake Presets / Conan

See **[ImguiMapEditor/BUILD.md](ImguiMapEditor/BUILD.md)** and **[ImguiMapEditor/CMakePresets.json](ImguiMapEditor/CMakePresets.json)** for full prerequisites and build instructions.

---

## Architecture

All C++ source code lives under `ImguiMapEditor/` (compiled into a shared `TibiaMapEditorCore` static library linked by the app and all test targets):

| Layer | Responsibility |
| --- | --- |
| `Core/`, `Utils/` | Centralized constants (`Config.h`, `BrushId.h`, `ThemeType.h`) and pure stateless helpers. |
| `Platform/`, `Input/` | GLFW window, ImGui backend, callback router, low-level input. |
| `Domain/` | Pure data models (`ChunkedMap`, `Chunk`, `Tile`, `Item`, `ItemDefinitionStore`, `MapInstance`, `History/`, `Selection/`, `Search/`, `Tileset/`, `Palette/`). |
| `IO/` | Binary & XML format readers/writers (OTBM, SEC, OTB, SRV, SPR, DAT, XML/JSON). |
| `Services/` | Stateless/stateful business logic (`ClientDataService`, `ItemDefinitionResolver`, `SettingsRegistry`, `Autoborder/`, `Brushes/` lookups, `Preview/`, `Map/`, `Selection/`). |
| `Brushes/` | `BrushSystem`, `BrushRegistry`, `BrushController`, `Core/IBrush`, `Types/`, `Behaviors/`, `Data/`. |
| `Rendering/` | OpenGL-only pipeline (ImGui-free): RAII `Core/`, `Backend/`, `Sprites/` (async PBO + atlas), `Frame/`, `Camera/`, `Map/`, `Tile/`, `Passes/`, `Light/`, `Minimap/`, `Resources/`, `Visibility/`. |
| `Controllers/` | Input & UI-to-service coordination (`MapInput`, `Hotkey`, `Search`, `Simulation`, `Startup`, `Window`, `Workspace`). |
| `Application/` | Lifecycle & wiring (`EditorSession`, `MapTabManager`, `MapLoadingService`, `SessionWiringService`, `SessionLifecycleManager`, `UIFactory`, `CallbackMediator`, `DialogContainer`, `Frame/RenderOrchestrator`). |
| `Presentation/` | Top-level `MainWindow`, `MenuBar`, `BackgroundRenderer`, `Overlays/` (ImGui `ImDrawList`), and `Dialogs/*Controller`. |
| `UI/` | ImGui views only (`Core/Theme`, `Map/`, `Panels/`, `Ribbon/`, `Widgets/`, `Windows/`, `Dialogs/`). |

For full contributor contracts, invariants, and wiring guides, see **[AGENTS.md](AGENTS.md)**.

---

## Tests & Verification

```powershell
# Architecture & repository invariants (layer boundaries, <= 500 LOC/file, CMake sync, lookup tables)
python tools/check_arch.py

# Run all CTest suites (use -LE gl on headless machines)
ctest --test-dir build-ninja --output-on-failure

# Verify generated brush lookup tables match tools/generate_lookup_tables.py
python tools/generate_lookup_tables.py --check
```

---

## Contributing

1. Read **[AGENTS.md](AGENTS.md)** before editing.
2. Keep `python tools/check_arch.py` green (enforced automatically by CI and `.agents/hooks.json`).
3. Do not hand-edit `ImguiMapEditor/Services/Brushes/*LookupTable.inc` — update `tools/generate_lookup_tables.py` instead.
4. Register new `.cpp` files explicitly in `ImguiMapEditor/CMakeLists.txt` and add tests under `ImguiMapEditor/Tests/`.
5. For porting features from RME Redux, follow `.agents/skills/rme-migrate/SKILL.md` and document parity in `docs/`.

---

## Credits & Acknowledgments

- Project Lead: [@karolak6612](https://github.com/karolak6612)
- **Remere's Map Editor, Object Builder, Item Editor, OTClient/V8** developers for foundational work
- **Open Tibia** community for format specifications
- **Dear ImGui** by Omar Cornut

---

## License

This project is licensed under the **AGPL v3** — see [LICENSE](LICENSE) for details.

> [!CAUTION]
> Tibia is a registered trademark of CipSoft GmbH. This project is not affiliated with, endorsed by, or connected to CipSoft GmbH in any way. It is a community tool for Open Tibia servers and is provided "as is", without warranty of any kind.
