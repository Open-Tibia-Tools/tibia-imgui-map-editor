---
status: active
doc_kind: architecture
layer: [Domain, IO, Services, Brushes, UI]
owner: Architecture
last_verified_commit: 8092ea9c
last_verified_date: 2027-01-01
oracle: "TFS / Canary / Crystal reference servers"
test_targets: [MapFormatAndZonesTests, TechnicalZoneSpawnTests, DataPacksXmlTests]
---

# Locked Editor Product & Format Rules

This document is the canonical English specification of non-negotiable product rules distilled from the December 2026 14-server and 6-server audits. Do not relax or regress any rule below without explicit product sign-off.

---

## 1. Custom User Paths Never Mix with Bundled Defaults

- When the user or active client profile explicitly specifies a custom file path (`items.xml`, `items.otb`, `creatures.xml`, etc.), the editor MUST **never** fall back to, load, or overlay bundled `data/<version>/` defaults.
- A missing or unreadable explicit custom file MUST surface an explicit error rather than silently substituting bundled data.

## 2. Spawn Radius Is Strictly `>= 1`

- Creating or editing a spawn with `radius = -1` (unlimited) or `radius = 0` is forbidden in UI and validators.
- A tile either has a finite spawn (`radius >= 1`) or no spawn at all.
- Non-positive XML radii encountered while loading existing maps are normalized to the minimum covering finite radius `>= 1`.
- *(Historical note: an earlier 6-server audit note proposed supporting unlimited `-1` radii; that decision was superseded by the 14-server parity audit and this locked rule.)*

## 3. Minimum Spawn Time = `10s` Globally

- Enforce `MIN_SPAWN_TIME = 10` and `min_spawn_time_sec = 10` across all server families (`TFS`, `Canary`, `SRV`).
- Positive XML spawntime values below 10s (1..9) encountered on load or write are silently normalized to 10s without emitting user-facing load/save warning modals.

## 4. Strict Canary/Crystal vs TFS Server-Family Split

- **Protobuf family (`ServerFamily::Canary`, covering Canary and Crystal):**
  - Protobuf-only (`appearances.dat`); **never** load `items.otb` for Protobuf profiles.
  - Zones use `OTBM_TILE_ZONE (19)` + `*-zones.xml`.
  - Spawns are strictly split across `*-monster.xml` (header attr `11`) and `*-npc.xml` (header attr `23`), with independent per-map `compress_gzip` (`1F 8B` magic detection).
  - Mixed/dual Monster+NPC spawns or NPCs placed inside monster spawns are flagged and auto-split into separate NPC spawns (`radius >= 1`) via atomic Undo/Redo (`MixedSpawnExtractor`).
- **TFS family (`ServerFamily::Tfs`):**
  - OTB-based item metadata (`items.otb` + `items.xml` overrides + DAT visuals only — never leak DAT gameplay flags over OTB).
  - Default unified `*-spawn.xml`, optional TFS tile flag `0x0040` zone encoding (`TfsZoneStore` / `TfsZoneCodec`).

## 5. Permanently Unsupported OTBM Wire Features

- OTBM attribute map tag `128` (`OTBM_ATTR_ATTRIBUTE_MAP`) and OTBM version 6 (`raw = 5`) are permanently unsupported. <!-- check_docs: allow-stale-tokens -->
- `Domain/OtbmVersion.h` stops at `OtbmVersion::V5` (`raw = 4`).
- Unknown tag `128` bytes encountered while reading external maps are preserved only as warned opaque data and are never emitted on Canary/Crystal saves.

## 6. Intentionally Preserved Editor Safeguards

- FIFO ordering for equal `alwaysOnTopOrder` and containers.
- `LastDuplicateTileWins` on duplicate OTBM tile entries.
- Blocking empty or `(0, 0, 0)` towns/waypoints and case-insensitive `"Default"` names in UI.
- Preserving OTB metadata (`0x12`, `classification`, `FullGround`) and correct `.dat` hook directions.
