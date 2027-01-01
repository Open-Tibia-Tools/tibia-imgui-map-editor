# AGENTS.md - Services Layer (`ImguiMapEditor/Services/`)

ImGui-free, GPU-free business logic (`TibiaMapEditorEngine`). Inherits root [AGENTS.md](../../AGENTS.md).

- **Zero Workarounds & Zero Technical Debt (non-negotiable)**: workarounds, symptom-masking guards, shadow booleans, dead enum/fallback branches, dual sources of truth, and "temporary" band-aids are strictly forbidden. When a bug, regression, or parity gap originates from technical debt, refactor the root cause and delete the debt outright; reviewers block violations as `[P0]`/`[P1]`.
- **Strict layer boundary**: zero `UI/`, `Rendering/`, `Presentation/`, `Controllers/`, `Application/`, `<imgui.h>`, or `<SDL3/*.h>` dependencies. Check `Utils/` and existing services before adding helpers.
- **Single source of truth for item metadata**: `Services/ItemDefinitionResolver.h` is the sole merger of OTB/SRV/DAT/XML precedence into `Domain::ItemDefinitionStore`. Callers must never branch on data origin.
- **Plan-then-apply & preview/commit parity**: `AutoborderEngine::planInto(map, intent, scratch, outDiffs, includeUnchangedFootprint)` (`Services/Autoborder/AutoborderEngine.h`) is pure and allocates no `ChunkedMap` copies. Share it between `applyPlannedIntentWithHistory()` and `AutoborderBrushPreviewProvider`; expose deterministic seeds via `PreviewService::getCurrentSeed()`.
- **Generated lookup tables**: never hand-edit `Services/Brushes/*LookupTable.inc` (`Border`, `Wall`, `Table`, `Carpet`). Update `tools/generate_lookup_tables.py` and verify with `--check`.
- **Locked domain rules**:
  - Never mix explicit user asset paths with bundled `data/<ver>/` defaults; missing explicit path = explicit error.
  - Enforce spawn radius `>= 1` and `MIN_SPAWN_TIME = 10` (`min_spawn_time_sec = 10`) globally.
  - Canary/Crystal are Protobuf-only (`appearances.dat`, never `items.otb`), split `*-monster.xml`/`*-npc.xml`, `OTBM_TILE_ZONE (19)` + `*-zones.xml`; auto-split mixed spawns with `MixedSpawnExtractor`.
- **Settings & paths**: persist settings in `Services/SettingsRegistry.h` (not `Domain/`). Always use UTF-8 `u8string()` / `Utils::toUtf8Path` and `Utils::formatErrorCode(ec)` (no narrow `.string()` or bare `ec.message()`).
