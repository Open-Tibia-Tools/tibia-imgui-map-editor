---
name: rme-migrate
description: >-
  Use when migrating, porting, or aligning a feature, brush, dialog, tool, or
  behavior from Remere's Map Editor (RME Redux) into Tibia ImGui Map Editor.
  Enforces parity contracts, layer boundaries, plan-then-apply, undo/redo, and tests.
---

# Migrating a Feature from RME Redux

Follow these steps strictly to avoid architectural drift when porting RME code.

## 1. Locate & Read the RME Reference
- Resolve the read-only RME Redux tree dynamically (works across main checkouts and Antigravity worktrees):
  ```powershell
  powershell -NoProfile -ExecutionPolicy Bypass -File .agents/skills/rme-migrate/scripts/find_rme_ref.ps1
  ```
  It checks `$env:RME_REF_DIR`, then `../remeres-map-editor-redux`, then the `git-common-dir` parent sibling.
- Read the exact reference implementation and edge cases. **Never guess** RME behavior or copy `wxWidgets` patterns.
- Translate away RME idioms:
  - No global singletons (`g_gui`, `g_brushes`, `g_items`, `g_settings`) -> inject explicit non-owning refs/pointers or `Context` structs.
  - No direct map mutation inside UI or preview -> use `Services/` + `HistoryManager` + `AutoborderEngine::planInto(...)`.
  - No `wx` dialogs/events -> `UI/Dialogs/` (ImGui) + optional `Presentation/Dialogs/*Controller` + value member in `DialogContainer`.

## 2. Check Existing Modules & Active Docs
- Search `ImguiMapEditor/` before adding files (`Utils/`, `UI/Utils/`, `Rendering/Utils/`, `Services/`, `Brushes/`).
- Check `docs/INDEX.md` and `docs/architecture/` for active specs.
- For item metadata, consume final `Domain::ItemType` rows from `Domain::ItemDefinitionStore` - never branch on OTB/SRV/DAT/XML origin outside `Services::ItemDefinitionResolver`.

## 3. Capture a Short Parity Checklist (PR / Plan)
- For any non-trivial feature, fill out [resources/parity-template.md](./resources/parity-template.md) in the PR description or implementation plan (and update `docs/architecture/` + `docs/INDEX.md` only if a lasting architectural invariant changes).

## 4. Design & Implement Cleanly
- Respect strict layer boundaries (zero new exceptions; only the frozen 13-entry `PRE_EXISTING_CORE_FWD_ALLOWLIST` in `tools/check_arch.py` exists for legacy `Core/` forward declarations).
- Treat `~750` lines/file and `~150` lines/function as **soft guidelines**: extract dedicated collaborator classes/services when responsibilities mix - never slice one god-class across `FooOps2.cpp`.
- **Modern C++20 (active `CMAKE_CXX_STANDARD 20`)**: translate legacy C-style RME idioms (raw owning pointers, C arrays/casts, `sprintf`/`atoi`, `std::tolower(char)` UB, adjacent-`bool` flags, string-prefix mangling, narrow Windows `path.string()`) into clean C++20 (`std::span`, `std::array`, `std::optional`, `std::variant`, `enum class`, designated-initializer structs, `std::from_chars`, `std::format`, UTF-8 `u8string()` + `Utils::formatErrorCode(ec)`).
- **Zero Workarounds & Zero Technical Debt (non-negotiable)**: workarounds, symptom-masking guards, shadow booleans, dead enum/fallback branches (`if (newSvc) ... else legacy`), dual sources of truth, "temporary" band-aids, unused `#include`s, and changelog comments are strictly forbidden. When porting or fixing reveals underlying technical debt, refactor the root cause and eliminate the debt outright rather than patching around it (reviewers block violations as `[P0]`/`[P1]`).
- **Undo/redo**: wrap every map mutation in `HistoryManager` (`beginOperation` -> `recordTileBefore` for every potentially mutated tile -> mutate -> `endOperation`), or prefer `applyPlannedIntentWithHistory()`.
- **Preview/commit parity**: share `AutoborderEngine::planInto(...)` between preview and commit; expose deterministic seeds via `PreviewService::getCurrentSeed()`.
- **Lookup tables**: never edit `ImguiMapEditor/Services/Brushes/*LookupTable.inc` by hand; update `tools/generate_lookup_tables.py` and re-run it.
- **CMake**: register every new `.cpp` in the matching `*_SOURCES` list in `ImguiMapEditor/CMakeLists.txt`.

## 5. Add Tests & Verify
- Add or extend a headless test in `ImguiMapEditor/Tests/` (registered with `add_tme_test(...)`) covering RME edge cases and both `undo()` and `redo()`. Exercise real production paths.
- Run:
  ```powershell
  python -B tools/check_arch.py
  .\tools\build.ps1 <TestTarget> -Test
  ```
- If rendering changed, verify `ChunkRenderingStrategy::renderCached()` and `renderDynamic()` remain pixel-identical.
