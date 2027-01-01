# AGENTS.md - Tests (`ImguiMapEditor/Tests/`)

Standalone CTest executables using throw-on-failure `require(...)` (no GTest/Catch2). Inherits root [AGENTS.md](../../AGENTS.md).

- **Entry point & registration**: use `Tests/TestEntry.h` (`TME_TEST_MAIN(<Target>)`) instead of a raw `main(...)`, and register every new test file (`*Tests.cpp`, `*Smoke.cpp`, `*Test.cpp`) in `ImguiMapEditor/CMakeLists.txt` via `add_tme_test(<Target> Tests/<File>.cpp LABELS ...)`. Pass `ENGINE_ONLY` when a test only needs `TibiaMapEditorEngine`. `tools/check_arch.py` fails on unregistered `.cpp` files.
- **Consolidated runners (`TME_CONSOLIDATE_TESTS=ON`, default)**: tests link into 4 executables (`TmeEngineTestsRunner`, `TmeEngineGpuTestsRunner`, `TmeCoreTestsRunner`, `TmeCoreGpuTestsRunner`) with per-test alias targets for `.\tools\build.ps1 <TargetName> -Test`. Pass `-DTME_CONSOLIDATE_TESTS=OFF` for standalone per-test executables.
- **Labels & gating**:
  - Headless tests run under `ctest --test-dir build-ninja -LE gpu --output-on-failure`.
  - **18** GPU tests (via `Tests/GpuTestContext.cpp`) carry label **`gpu`** and require a Vulkan/D3D12/Metal adapter.
  - `LocalAssetsTests` and `LocalAssetsGpuTests` carry `local_assets` with `SKIP_RETURN_CODE 77` when `TME_TESTY_DIR` is unset.
- **Fast iteration**: `.\tools\build.ps1 <TargetName> -Test` compiles and runs one test without building `TibiaMapEditor.exe` (avoids `LNK1104`).
- **Test quality bar**:
  - **Zero Workarounds & Zero Technical Debt**: never silence failing tests by weakening assertions, bypassing broken production paths, adding dead fallback hooks, shadow booleans, or "temporary" band-aids. Refactor the root-cause production debt outright and test the real path; reviewers block violations as `[P0]`/`[P1]`.
  - Exercise real production paths - never re-implement production logic inside the test or write tautological assertions that cannot fail.
  - Assert meaningful failure/error paths and both **`undo()` and `redo()`** for map-mutating operations.
  - Keep fixtures self-contained (temp dirs cleaned up cleanly); never mutate checked-in `data/` or read another git worktree.
  - ~750 lines/file is a soft guideline; split only when a suite mixes unrelated domains.
