---
status: active
doc_kind: architecture
layer: [Domain, IO, Services, Brushes, Application, Presentation, UI]
owner: Domain / IO
last_verified_commit: 8092ea9c
last_verified_date: 2027-01-01
oracle: "TFS / Canary / Crystal reference servers"
test_targets: [MapFormatAndZonesTests, TechnicalZoneSpawnTests]
---

# Map Format Profiles, Workspace Mapping Intent & Pluggable Zones

Implemented architecture decoupling OTBM container version (`V1`–`V5`), engine family (`Tfs`, `Canary`, `Srv`), spawn storage layout (`Unified` vs `SplitMonsterNpc`), and pluggable zone systems (`""`, `"canary"`, `"tfs"`, and future third systems).

For locked product rules (no attribute map 128, no OTBM v6, `radius >= 1`, `MIN_SPAWN_TIME = 10`, strict Protobuf vs OTB split), see [`locked-product-rules.md`](locked-product-rules.md).

---

## 1. Core Design Invariants

1. **Three orthogonal axes (`ImguiMapEditor/Domain/MapFormatProfile.h`, `ImguiMapEditor/Domain/FormatRules.h`)**:
   - `ServerFamily`: `Tfs`, `Canary` (covers Canary and Crystal), `Srv`.
   - `ClientVersion`: item source (`OTB`, `Protobuf`, `SRV`, `DAT`) and version gates.
   - `MapFormatProfile`: per-map `otbm_version` (`V1`–`V5`), `compress_gzip` (independent per-map `1F 8B` detection), `spawn_mode` (`Unified` vs `SplitMonsterNpc`), `zone_system_id`, and `fluid_mapping`.
2. **Single pure rule resolver**: layers consume `EffectiveFormatRules` derived in `Domain/FormatRules.h` rather than scattering `if (is_v5)` or `if (canary)` branches.
3. **Zones are optional and pluggable**: `ChunkedMap` holds `std::unique_ptr<Domain::IZoneStore>` (`nullptr` when `zone_system_id.empty()`). Adding a structurally different zone system requires registering a store, codec, tool behavior, and panel view without modifying `Tile`, `HistoryManager`, `ClipboardService`, `OtbmWriter`, or `ZoneOverlay`.
4. **Strict Workspace Mapping Intent**:
   - Opening or creating the first map locks `spawn_mode` and `zone_system_id` in `ClientVersionManager`.
   - Subsequent new maps inherit the intent with a fresh empty `IZoneStore`.
   - `compress_gzip` is **not** locked across tabs — compressed and uncompressed Protobuf maps can coexist in one session.
   - Opening a second map with incompatible `spawn_mode` or `zone_system_id` is blocked by `MapCompatibilityPopup` (Pattern A footer per `tme-cta-ui`).
   - Closing all tabs or switching client calls `ClientVersionManager::releaseAll()` and clears the locked intent.

---

## 2. Verified Implementation Map

| Layer | Key Files | Responsibility |
| --- | --- | --- |
| `Domain/` | `ImguiMapEditor/Domain/MapFormatProfile.h`, `ImguiMapEditor/Domain/FormatRules.h`, `ImguiMapEditor/Domain/OtbmVersion.h`, `ImguiMapEditor/Domain/FluidColorMap.h` | Pure 3-axis profile, `EffectiveFormatRules`, `OtbmVersion::V1..V5`, fluid dialect mapping |
| `Domain/Zones/` | `ImguiMapEditor/Domain/Zones/IZoneStore.h`, `ImguiMapEditor/Domain/Zones/IZoneDelta.h`, `ImguiMapEditor/Domain/Zones/IZoneClipboardPayload.h`, `ImguiMapEditor/Domain/Zones/ZoneOverlayPrimitive.h`, `ImguiMapEditor/Domain/Zones/TileZoneStoreBase.cpp`, `ImguiMapEditor/Domain/Zones/CanaryZoneStore.cpp`, `ImguiMapEditor/Domain/Zones/TfsZoneStore.cpp` | Polymorphic store/delta/clipboard/overlay contracts plus Canary and TFS stores |
| `IO/` | `ImguiMapEditor/IO/MapFormatDetector.cpp`, `ImguiMapEditor/IO/Otbm/OtbmItemAttrCodec.cpp`, `ImguiMapEditor/IO/Spawns/UnifiedTfsSpawnCodec.cpp`, `ImguiMapEditor/IO/Spawns/SplitCanarySpawnCodec.cpp` | 3-layer format detection, item attribute codec, unified vs split spawn codecs |
| `IO/Zones/` | `ImguiMapEditor/IO/Zones/IZoneCodec.h`, `ImguiMapEditor/IO/Zones/ZoneCodecRegistry.cpp`, `ImguiMapEditor/IO/Zones/CanaryZoneCodec.cpp`, `ImguiMapEditor/IO/Zones/TfsZoneCodec.cpp` | Pluggable OTBM/sidecar zone codecs (`Canary`: `OTBM_TILE_ZONE 19` + `*-zones.xml`; `TFS`: tile flag `0x0040` + null-terminated `uint16_t[]`) |
| `Services/` | `ImguiMapEditor/Services/Map/MapParityValidator.cpp`, `ImguiMapEditor/Services/ItemXmlOverrideApplier.cpp`, `ImguiMapEditor/Services/Map/MapEditingZones.h` | Format validation, XML override application, zone editing helpers |
| `Brushes/` | `ImguiMapEditor/Brushes/Types/ZoneBrush.cpp` | Unified zone brush delegating to `IZoneToolBehavior` |
| `Application/` | `ImguiMapEditor/Application/ZoneSystemSetup.cpp`, `ImguiMapEditor/Application/MapLoadingService.h` | Composition-root wiring and new-map intent inheritance |
| `Presentation/` | `ImguiMapEditor/Presentation/Overlays/ZoneOverlay.cpp` | Generic overlay rendering `ZoneOverlayPrimitive` entries |
| `UI/` | `ImguiMapEditor/UI/Widgets/MapFormatOptionsWidget.cpp`, `ImguiMapEditor/UI/Windows/Palettes/ZonePaletteView.cpp`, `ImguiMapEditor/UI/Panels/Zones/ZonePanelRegistry.cpp`, `ImguiMapEditor/UI/Panels/Zones/CanaryZonePanelView.cpp`, `ImguiMapEditor/UI/Panels/Zones/TfsZonePanelView.cpp` | Format options widget, zone palette container, pluggable zone panel views |

---

## 3. TFS Zone Wire Specification (Verified)

- No OTBM header attribute and no XML sidecar file.
- Tile flag bit `0x0040` inside `OTBM_ATTR_TILE_FLAGS (3)` precedes a sequence of non-zero `uint16_t` zone IDs terminated by `uint16_t(0)`.
- `0x0040` is stripped before updating `Tile::flags_` so it never leaks into `unknownMapFlags`.
- Numeric IDs `1..65535`; `zoneId == 0` clears all TFS zones on both draw and undraw.

---

## 4. Verification

```powershell
python -B tools/check_arch.py
.\tools\build.ps1 MapFormatAndZonesTests TechnicalZoneSpawnTests -Test
ctest --test-dir build-ninja -LE gpu --output-on-failure
```
