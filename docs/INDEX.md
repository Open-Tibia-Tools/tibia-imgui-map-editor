---
status: active
doc_kind: spec
layer: [Domain, IO, Services, Brushes, Rendering, Controllers, Application, Presentation, UI]
owner: Architecture
last_verified_commit: 8092ea9c
last_verified_date: 2027-01-01
oracle: "N/A"
test_targets: [BrushSmoke, AutoborderSmoke, MapFormatAndZonesTests]
---

# Documentation Index (`docs/INDEX.md`)

Single routing map for active authoritative documentation in **Tibia ImGui Map Editor (TIME)**.
Every document listed below carries `status: active` YAML frontmatter and is validated by `python -B tools/check_docs.py`.

Behavioral parity is verified directly against `docs/architecture/*.md`, unit tests, and the read-only RME Redux reference checkout.

| Domain / Task | Active Document | Primary Layer(s) | Key CTest Target(s) | Reference Oracle |
| --- | --- | --- | --- | --- |
| Build, vcpkg, presets, shaders | [`ImguiMapEditor/BUILD.md`](../ImguiMapEditor/BUILD.md) | Build / Rendering | `ctest -LE gpu` | N/A |
| Locked product & server format rules | [`architecture/locked-product-rules.md`](architecture/locked-product-rules.md) | Domain, IO, Services | `MapFormatAndZonesTests`, `TechnicalZoneSpawnTests`, `DataPacksXmlTests` | TFS / Canary / Crystal servers |
| Map format profiles & pluggable zones | [`architecture/map-format-and-zones.md`](architecture/map-format-and-zones.md) | Domain, IO, Application, UI | `MapFormatAndZonesTests`, `TechnicalZoneSpawnTests` | TFS / Canary / Crystal |
| Ground brush & auto-border pipeline | [`architecture/ground-brush-pipeline.md`](architecture/ground-brush-pipeline.md) | Brushes, Services | `BrushSmoke`, `AutoborderSmoke` | RME Redux |
| Open hot-path performance items | [`audits/open-performance-items.md`](audits/open-performance-items.md) | Cross-layer | Targeted per-item suites | Profiler / code |
| Visual similarity binary cache | [`data/visual_similarity_cache/README.md`](../data/visual_similarity_cache/README.md) | IO, Services | `VisualSimilarityTests` | N/A |

## Reference Oracle Resolution

RME Redux is resolved in 3 steps (worktree-safe, zero hardcoded paths):
1. `$env:RME_REF_DIR` (if set and exists)
2. `<repo_root>/../remeres-map-editor-redux`
3. `<dirname(dirname(git rev-parse --path-format=absolute --git-common-dir))>/remeres-map-editor-redux`

## Maintenance Rules

- Run `python -B tools/check_docs.py` (also invoked by `tools/check_arch.py` and CI) after editing docs.
- Delete superseded plans and one-off parity reports instead of keeping stale copies under `docs/`; git history preserves them.
