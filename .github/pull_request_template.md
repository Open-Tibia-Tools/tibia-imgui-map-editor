## Summary

<!-- Briefly describe what changed and why. Link related issues (e.g., Fixes #123). -->

## RME Parity Oracle (if applicable)

- [ ] N/A (not an RME parity change)
- Reference cited (`docs/parity/*.md`, `docs/architecture/*.md`, or RME Redux `source/` file & line):

## Locked Editor Product Rules

- [ ] Explicit user/profile data paths never mix with bundled `data/<ver>/` defaults
- [ ] Spawn radius stays `>= 1` (never `-1` or `0`)
- [ ] Minimum spawn time stays `10s` (`MIN_SPAWN_TIME = 10`)
- [ ] Strict Canary/Crystal (Protobuf `appearances.dat`, zones, split monster/NPC XML) vs TFS split preserved (no OTBM v6 / attribute map tag 128)

## Verification

- [ ] `python3 -B tools/check_arch.py`
- [ ] `python3 -B tools/check_docs.py`
- [ ] `python3 -B tools/test_agy_hook.py` (if hooks/tools changed)
- [ ] `ctest --test-dir build-ninja -LE gpu --output-on-failure`
- [ ] GPU tests run locally (list targets) OR explain why skipped (`-L gpu -LE local_assets`)
- [ ] `renderCached()` and `renderDynamic()` remain pixel-identical (if rendering changed)

## Docs & Screenshots

- [ ] `AGENTS.md` / `docs/` updated if invariants, architecture, or behavior changed (or N/A)
- [ ] Before/after screenshots attached for UI or rendering changes (or N/A)
