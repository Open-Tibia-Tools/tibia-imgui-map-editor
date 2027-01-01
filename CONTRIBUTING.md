# Contributing to Tibia ImGui Map Editor

Thank you for contributing! This repository uses C++20, SDL3 / `SDL_GPU` (Vulkan, D3D12, Metal), HLSL shaders, and Dear ImGui (docking `v1.93.1`), with Remere's Map Editor (RME) Redux parity as the behavioral baseline.

## Branching & Pull Requests

- Default branch: **`Development`**. Open PRs against `Development`.
- Linear history is required on the default branch.
- Required status checks before merge:
  - `Architecture & Shader Check`
  - `Python Unit Tests`
  - `Build Linux`
  - `Build Windows`
- Keep PRs focused and fill out `.github/pull_request_template.md`. Attach before/after screenshots for UI or rendering changes.

## Prerequisites & Local Build

See [ImguiMapEditor/BUILD.md](ImguiMapEditor/BUILD.md) for full details.

- **Compiler**: MSVC (Visual Studio 2022+ x64 C++ tools), GCC, or Clang with C++20 support.
- **Tools**: CMake 3.25+, Ninja, Python 3.11+, and `vcpkg` (manifest mode via `ImguiMapEditor/vcpkg.json`).
- **Windows quick build**: run `build_ninja.bat` for a clean x64 Release build (`build-ninja/TibiaMapEditor.exe`).
- **Worktree / incremental builds**:
  ```powershell
  .\tools\bootstrap_worktree.ps1 -BuildCore -MaxParallelJobs 4
  .\tools\build.ps1 BrushSmoke -Test
  .\tools\build.ps1 -AllTests -Headless -Test
  ```
- **Git hooks**: enable the local pre-commit architecture guard once per clone:
  ```sh
  git config core.hooksPath .githooks
  ```

## Verification Before Opening a PR

```sh
python3 -B tools/check_arch.py
python3 -B tools/check_docs.py
python3 -B tools/test_agy_hook.py
python3 -B .github/scripts/test_triage.py --unit
python3 -B tools/fix_data_xml.py --check
ctest --test-dir build-ninja -LE gpu --output-on-failure
```

- Run relevant `-L gpu -LE local_assets` tests locally when touching `Rendering/`, `shaders/`, or `UI/` GPU code.
- Format modified C++ lines with `git clang-format` (`.clang-format`, `.clang-format-ignore`).
- Keep `ImguiMapEditor/Rendering/Resources/ShaderMetadata.h` and `Services/Brushes/*LookupTable.inc` generated only via `tools/compile_shaders.py` and `tools/generate_lookup_tables.py`.

## Architecture & Conventions

- Start with `AGENTS.md` and `docs/INDEX.md` for layer boundaries, locked editor product rules, and active architecture docs.
- UI layout/CTA/toolbar/typography conventions live in `.agents/skills/tme-cta-ui/SKILL.md` and `ImguiMapEditor/UI/AGENTS.md`.
- Always register new `.cpp` files explicitly in `ImguiMapEditor/CMakeLists.txt` (no `file(GLOB)`).
- Never hand-edit `ImguiMapEditor/ext/**` or generated files.

## Zero Workarounds & Zero Technical Debt

This policy is non-negotiable for all contributions:

- Workarounds, symptom-masking guards, shadow booleans, dead enum/fallback branches, dual sources of truth, and "temporary" band-aids are strictly forbidden.
- Whenever a bug, regression, or feature gap originates from underlying technical debt, refactor the root cause and eliminate the technical debt outright rather than patching around it.
- Code reviews and automated/agent audits treat symptom-patching workarounds or retained technical debt as blocking `[P0]`/`[P1]` `REQUEST CHANGES` / `FAIL` findings.
