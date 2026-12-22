# Map Format Profiles, Workspace Mapping Intent & Pluggable Zone System — Architecture & Implementation Plan

> **Status**: **IMPLEMENTED & VERIFIED (Steps M1-M6)**. Pending final full-suite verification run below.
> **Scope**: Pre-Phase-2 architectural foundation decoupling OTBM container version (`V1..V5`), spawn storage layout (`Unified` vs `SplitMonsterNpc`), and pluggable zone systems (`""` / none, `"canary"`, `"tfs"`, and future structurally different 3rd systems), plus strict per-workspace **Mapping Intent** inheritance and compatibility enforcement.
> **Constraint**: 100% compliant with `AGENTS.md` (zero singletons/globals, explicit constructor/`Context` DI, strict layer boundaries enforced by `python tools/check_arch.py`, files <= 500 lines, explicit `CMakeLists.txt`, LZ4 `TileSnapshot` layout untouched, standalone throw-on-failure `require(...)` CTest tests).

---

## 1. Executive Summary & Problem Statement

Both RME Redux and the current Tibia ImGui Map Editor couple unrelated format concerns to a single `otbm_version == V5` check:

- **RME Redux coupling**: `map.h:159-160` defines `supportsZones() { return mapVersion.otbm == MAP_OTBM_5; }`, bundling Canary zones, split `*-monster.xml` / `*-npc.xml` persistence, monster `weight`, and `ToolOptionsSurface` UI into one flag.
- **Current ImGui `is_v5` hardcoding sites**:
  - `ImguiMapEditor/IO/Otbm/OtbmReaderHeader.cpp:143` — aliases `ExtSpawnFile (11)` to `monster_file` only when `version == OtbmVersion::V5`.
  - `ImguiMapEditor/IO/Otbm/OtbmFastTileParser.cpp:215` — parses `OtbmNode::TileZone (19)` only when `otbm_ver == OtbmVersion::V5` (otherwise treats it as opaque bytes).
  - `ImguiMapEditor/IO/Otbm/OtbmWriterEntry.cpp:102-130` — omits `ExtSpawnNpcFile (23)` and `ExtZoneFile (24)` whenever `version != OtbmVersion::V5`.
  - `ImguiMapEditor/IO/Otbm/OtbmWriter.cpp:192-222` — drops `TileZone` child nodes whenever `version != OtbmVersion::V5`.
  - `ImguiMapEditor/Services/Map/MapSavingService.cpp:97-126, 257-313` — chooses split monster/NPC files and writes zones only when `is_v5`.
  - `ImguiMapEditor/Application/MapLoadingSidecars.cpp:116-209` — keys `configured_spawn` on `is_otbm_v5` and unconditionally runs Canary `ZonesXmlReader` + `synthesizeOrphanZones()`.
- **Latent XML bug discovered during audit**:
  - `ImguiMapEditor/IO/SpawnXmlWriter.cpp:134-165` emits `weight` and `alternatives` even when `filter == SpawnKindFilter::All` (`is_otbm5 == false`). RME Redux (`source/io/map_xml_io.cpp:108, 228`) omits both in unified `*-spawn.xml` mode. Fix this in Step M1.

Result: without a clean abstraction, adding **TFS zones**, using **zones on OTBM 1–4**, having **OTBM 5 maps without zones**, or adding a **3rd structurally different zone system** later would scatter ad-hoc `if` branches across `Domain`, `IO`, `Services`, `Brushes`, `Application`, `Presentation`, and `UI`.

---

## 2. Architectural Requirements & Invariants

1. **Multiple built-in zone systems**: Support `"canary"`, `"tfs"`, and explicit disabled/none (`""`). Keep `Domain::TileFlag` (`ProtectionZone`, `NoPvp`, `NoLogout`, `PvpZone`, `Refresh`) strictly independent from zone systems.
2. **Orthogonal OTBM version**: Any zone system (`""`, `"canary"`, `"tfs"`, future) can be paired with any OTBM container version (`V1..V5`).
3. **Orthogonal spawn storage mode**: `SpawnStorageMode::Unified` (single `*-spawn.xml`, header attr `ExtSpawnFile = 11`) vs `SpawnStorageMode::SplitMonsterNpc` (`*-monster.xml` + `*-npc.xml`, header attrs `ExtSpawnFile = 11` + `ExtSpawnNpcFile = 23`). Note: OTBM `MapData` header already carries these attributes (`IO/Otbm/OtbmReader.h:51-64`).
4. **Zones are strictly optional**: A map may have no zone system at all (`zone_system_id.empty()` and `zone_store_ == nullptr`), even when `otbm_version == V5`.
5. **Auto-detection on load**: Opening a map detects its `SpawnStorageMode` and `ZoneSystemId` from OTBM contents, header attributes, and sidecar files via `IO::MapFormatDetector` + registered `IZoneCodec::probe()` implementations.
6. **Strict Workspace Mapping Intent (session-wide lock)**:
   - When the user picks a client and opens or creates the **first map** (leaving the Startup screen), that map's resolved `Domain::MapFormatProfile` (`otbm_version`, `spawn_mode`, `zone_system_id`) becomes the active workspace's locked **Mapping Intent** stored inside `ClientVersionManager` (alongside `loaded_client_snapshot_`).
   - Every subsequent new map (`NewMapDialog` / `Ctrl+N`) **inherits** `workspace_mapping_intent_` automatically, instantiating a fresh **empty** `IZoneStore` of the same `zone_system_id` (never copying zone definitions or tile assignments from existing tabs).
   - Opening a second map validates `spawn_mode` and `zone_system_id` compatibility against `workspace_mapping_intent_` in addition to OTB items major/minor (`MapOperationHandler::checkMapCompatibility()`). On mismatch, `MapCompatibilityPopup` explains the conflict and requires closing all open maps (switching client/workspace) to change mapping intent.
   - Closing all tabs (`SessionLifecycleManager::processDeferredActions()` -> `cleanup_callback` -> `ClientVersionManager::releaseAll()`) or switching client (`ClientVersionManager::performVersionSwitch()`) clears `workspace_mapping_intent_` to `std::nullopt` and returns to Startup.
   - Changing `Mapping Intent` requires closing all open maps and starting a new client session (explicit single-intent workspace guarantee — zero mixed-format copy/paste confusion or ambiguous new-map defaults).
7. **Open-Closed extensibility for a future 3rd, structurally different zone system**: Adding a region-, rectangle-, polygon-, or metadata-driven zone system backed by JSON/Lua/custom OTBM nodes MUST NOT require modifying `Tile`, `TileExtraData`, `Chunk`, `HistoryManager`, `ClipboardService`, `OtbmWriter`, or `ZoneOverlay`.

---

## 3. Layered Architecture Blueprint

Zero globals/singletons; all registries are owned by `Application` / `ServiceContainer` and passed by explicit constructor/`Context` injection.

```mermaid
flowchart LR
    subgraph Domain
        Profile[MapFormatProfile]
        IStore[IZoneStore]
        IDelta[IZoneDelta]
        IClip[IZoneClipboardPayload]
        Prims[ZoneOverlayPrimitive]
        Map[ChunkedMap]
        Hist[HistoryEntry / HistoryManager]
        Map --> Profile
        Map --> IStore
        IStore --> IDelta
        IStore --> IClip
        IStore --> Prims
        Hist --> IDelta
    end

    subgraph IO
        ICodec[IZoneCodec]
        CodecReg[ZoneCodecRegistry]
        Detector[MapFormatDetector]
        OtbmIO[OtbmReader / OtbmWriter]
        SpawnIO[SpawnXmlReader / SpawnXmlWriter]
        CodecReg --> ICodec
        Detector --> CodecReg
        OtbmIO --> CodecReg
        SpawnIO --> Profile
        ICodec --> IStore
    end

    subgraph Services_Brushes["Services & Brushes"]
        SaveSvc[MapSavingService]
        ClipSvc[ClipboardService]
        ITool[IZoneToolBehavior]
        ToolReg[ZoneToolRegistry]
        Brushes[CreatureBrush / SpawnBrush]
        SaveSvc --> CodecReg
        SaveSvc --> Profile
        ClipSvc --> IClip
        ToolReg --> ITool
        ITool --> IStore
        Brushes --> Profile
    end

    subgraph Application
        CVM[ClientVersionManager]
        Resolver[MapDefaultsResolver]
        LoadSvc[MapLoadingService]
        OpHandler[MapOperationHandler]
        CVM --> Profile
        Resolver --> CVM
        LoadSvc --> Detector
        LoadSvc --> CodecReg
        OpHandler --> CVM
    end

    subgraph Presentation_UI["Presentation & UI"]
        Overlay[ZoneOverlay]
        IPanel[IZonePanelView]
        PanelReg[ZonePanelRegistry]
        Dialogs[NewMapDialog / MapCompatibilityPopup]
        Overlay --> IStore
        PanelReg --> IPanel
        IPanel --> IStore
        Dialogs --> Resolver
    end
```

### 3.1 `Domain/` Layer

- **`Domain/MapFormatProfile.h`** (new):
  ```cpp
  namespace MapEditor::Domain {

  enum class SpawnStorageMode : uint8_t {
    Unified,          // Single *-spawn.xml (<spawns>), no weight/alternatives/npc_radius
    SplitMonsterNpc   // Pair *-monster.xml + *-npc.xml, weight/alternatives/npc_radius
  };

  // Open identifier (not a closed enum) so future 3rd zone systems never alter core headers.
  // Empty string "" means no zone system.
  using ZoneSystemId = std::string;

  struct MapFormatProfile {
    uint32_t otbm_version = 2; // OTBM container version index (0=V1 .. 4=V5)
    SpawnStorageMode spawn_mode = SpawnStorageMode::Unified;
    ZoneSystemId zone_system_id;

    [[nodiscard]] bool hasZones() const noexcept { return !zone_system_id.empty(); }
    [[nodiscard]] bool usesSplitSpawns() const noexcept {
      return spawn_mode == SpawnStorageMode::SplitMonsterNpc;
    }
    [[nodiscard]] bool supportsCreatureWeights() const noexcept { return usesSplitSpawns(); }
    [[nodiscard]] bool supportsCreatureAlternatives() const noexcept { return usesSplitSpawns(); }
    [[nodiscard]] bool supportsSeparateNpcRadius() const noexcept { return usesSplitSpawns(); }

    [[nodiscard]] bool isIntentCompatibleWith(const MapFormatProfile& other) const noexcept {
      return spawn_mode == other.spawn_mode && zone_system_id == other.zone_system_id;
    }
    bool operator==(const MapFormatProfile&) const = default;
  };

  } // namespace MapEditor::Domain
  ```
- **`Domain/Zones/ZoneOverlayPrimitive.h`** (new):
  - `TileCellOverlayPrimitive { Position pos; uint32_t rgba; std::string_view label; }`
  - `RectRegionOverlayPrimitive { Position min_pos; Position max_pos; uint32_t rgba; std::string label; }`
  - `PolygonRegionOverlayPrimitive { int16_t floor; std::vector<std::pair<int32_t, int32_t>> vertices; uint32_t rgba; std::string label; }`
  - `using ZoneOverlayPrimitive = std::variant<TileCellOverlayPrimitive, RectRegionOverlayPrimitive, PolygonRegionOverlayPrimitive>;`
- **`Domain/Zones/IZoneDelta.h`** (new):
  - Pure polymorphic undo/redo delta: `systemId()`, `applyUndo(IZoneStore&)`, `applyRedo(IZoneStore&)`, `memsize()`, `changed()`.
- **`Domain/Zones/IZoneClipboardPayload.h`** (new):
  - Pure polymorphic clipboard payload: `systemId()`, `clone()`.
- **`Domain/Zones/IZoneStore.h`** (new):
  - Pure data/spatial contract: `systemId()`, `clone()`, `clear()`, `empty()`.
  - `extractClipboardPayload(std::span<const Position> positions, const Position& origin) const` -> `std::unique_ptr<IZoneClipboardPayload>`.
  - `applyClipboardPayload(const IZoneClipboardPayload& payload, const Position& target_origin)` -> `bool` (no-op returning `false` when `payload.systemId() != systemId()`).
  - `clearRegion(std::span<const Position> positions)` -> `void` (for cut / replace-mode paste).
  - `beginRecording()` / `takeDelta()` (or explicit per-operation delta capture hook returning `std::unique_ptr<IZoneDelta>`).
  - `collectOverlayPrimitives(int32_t min_x, int32_t min_y, int32_t max_x, int32_t max_y, int16_t floor, std::vector<ZoneOverlayPrimitive>& out) const`.
- **`Domain/Zones/CanaryZoneStore.{h,cpp}`** (new):
  - Owns zone definitions (`uint16_t id -> std::string name`), auto-ID allocation, unique-name enforcement, dual spatial index (`pos -> vector<uint16_t>`, `zone_id -> positions`), and 8-connected DSU cluster query (absorbs `Domain::ZoneIndex` from `zone-brush.md`).
  - Supersedes `ChunkedMap::zones_` (`Domain/ChunkedMap.h:406`) and `TileExtraData::zone_ids` (`Domain/Tile.h:74`). Removing `zone_ids` from `TileExtraData` keeps hot tiles leaner and removes Canary-specific knowledge from `Tile`.
- **`Domain/Zones/TfsZoneStore.{h,cpp}`** (new in Step M5):
  - Isolated implementation tailored to the confirmed target TFS zone schema (tile-based or region-based; zero leakage into `CanaryZoneStore` or `Tile`).
- **`Domain/History/MapMetadataDeltas.h`** & **`Domain/History/HistoryEntry.{h,cpp}`** & **`Domain/History/HistoryManager.{h,cpp}`**:
  - Add `void addZoneDelta(std::unique_ptr<IZoneDelta> delta);` and `std::vector<std::unique_ptr<IZoneDelta>> zone_deltas_;` alongside existing `waypoint_deltas_`, `town_deltas_`, `house_exit_deltas_`, and `house_lifecycle_deltas_` (`HistoryEntry.h:154-157`).
  - Update `HistoryEntry::hasChanges()`, `memsize()`, `undo()`, `redo()` to apply `zone_deltas_` when `map->getZoneStore()` matches `delta->systemId()`.
  - Binary LZ4 `TileSnapshot` layout remains untouched.
- **`Domain/ChunkedMap.{h,cpp}`**:
  - Owns `MapFormatProfile format_profile_` and `std::unique_ptr<IZoneStore> zone_store_` (`nullptr` when `!format_profile_.hasZones()`).
  - Keep thin inline accessors `getFormatProfile()`, `setFormatProfile()`, `getZoneStore()`, `setZoneStore()`.
  - Note: keep `ChunkedMap.cpp` under 500 lines (currently 468 lines; put any new helpers in `Domain/Zones/`).

### 3.2 `IO/` Layer (zero `Services` references)

- **`IO/Zones/IZoneCodec.h`** (new):
  - `enum class ProbeConfidence : uint8_t { None = 0, SidecarAutoDetected = 1, DeclaredInHeader = 2, ExplicitInOtbm = 3 };`
  - `struct ZoneProbeContext`: `otbm_path`, `stem`, `otbm_version`, `header_zone_file`, `saw_otbm_node_types` (bitmask/set of seen node IDs during parse), `warnings`.
  - Virtual interface:
    - `[[nodiscard]] virtual std::string_view systemId() const noexcept = 0;`
    - `[[nodiscard]] virtual int priority() const noexcept = 0;` (deterministic tie-breaker)
    - `[[nodiscard]] virtual std::unique_ptr<Domain::IZoneStore> createEmptyStore() const = 0;`
    - `[[nodiscard]] virtual ProbeConfidence probe(const ZoneProbeContext& ctx, std::string* out_sidecar_rel = nullptr) const = 0;`
    - `[[nodiscard]] virtual bool handlesOtbmTileNode(uint8_t node_type) const noexcept = 0;`
    - `virtual bool readOtbmTileExtension(uint8_t node_type, std::span<const uint8_t> payload, const Domain::Position& pos, Domain::IZoneStore& store, std::vector<std::string>& warnings, std::string& error) const = 0;`
    - `virtual void writeOtbmHeaderAttrs(OtbmNodeWriter& writer, const Domain::ChunkedMap& map, const std::filesystem::path& otbm_path, std::vector<std::string>& warnings) const = 0;`
    - `virtual void writeOtbmTileExtension(OtbmNodeWriter& writer, const Domain::Tile& tile, const Domain::IZoneStore& store, std::vector<std::string>& warnings) const = 0;`
    - `virtual bool readSidecar(const std::filesystem::path& map_dir, const std::string& stem, Domain::ChunkedMap& map, Domain::IZoneStore& store, std::vector<std::string>& warnings) const = 0;`
    - `virtual bool writeSidecar(const std::filesystem::path& map_path, const Domain::ChunkedMap& map, const Domain::IZoneStore& store, std::string& out_rel_name, std::vector<std::string>& warnings, std::string& error) const = 0;`
- **`IO/Zones/ZoneCodecRegistry.{h,cpp}`** (new):
  - Non-singleton registry owned by `ServiceContainer` / `Application`.
  - Methods: `registerCodec(std::unique_ptr<IZoneCodec>)`, `find(std::string_view id) const`, `findByOtbmTileNode(uint8_t node_type) const`, `all() const`, `createEmptyStore(std::string_view id) const`.
- **`IO/Zones/CanaryZoneCodec.{h,cpp}`** (new):
  - Owns `ExtZoneFile = 24`, `OtbmNode::TileZone = 19`, `ZonesXmlReader`/`ZonesXmlWriter`, and `synthesizeOrphanZones()` (moved out of `Application/MapLoadingSidecars.cpp:72-107`).
  - Returns `ProbeConfidence::ExplicitInOtbm` if `TileZone (19)` was seen, `DeclaredInHeader` if `ExtZoneFile` points to a readable `<zones>` file, `SidecarAutoDetected` if `<stem>-zones.xml` / `<stem>-zone.xml` matches Canary schema, else `None`.
  - Writes `ExtZoneFile` and `TileZone` on ANY `otbm_version` when the map's active codec is `"canary"` (removes `if (version == OtbmVersion::V5)` from `OtbmWriterEntry.cpp:120-130` and `OtbmWriter.cpp:195`).
- **`IO/Zones/TfsZoneCodec.{h,cpp}`** (new in Step M5):
  - Implements `IZoneCodec` for the confirmed TFS zone format.
- **`IO/MapFormatDetector.{h,cpp}`** (new):
  - `detectSpawnMode(const SpawnProbeInput& input)` (deterministic cascade):
    1. `ExtSpawnNpcFile (23)` present in header, OR XML root `<monsters>`/`<npcs>`, OR `<stem>-monster.xml` / `<stem>-npc.xml` exists -> `SpawnStorageMode::SplitMonsterNpc`.
    2. `ExtSpawnFile (11)` pointing to `<spawns>` (`*-spawn.xml`), OR `<stem>-spawn.xml` exists with `<spawns>` root -> `SpawnStorageMode::Unified`.
    3. Empty/no-sidecar fallback -> `otbm_version == V5 ? SplitMonsterNpc : Unified`.
  - `detectZoneSystem(const ZoneCodecRegistry& registry, const ZoneProbeContext& ctx, std::vector<std::string>& warnings)` (deterministic cascade):
    - Evaluates all codecs, picks highest `ProbeConfidence`, breaks ties by `priority()` (and logs a warning when two codecs tie at >= `SidecarAutoDetected`).
    - Returns `""` when all codecs return `ProbeConfidence::None`.
- **`IO/Otbm/OtbmReaderHeader.cpp`**, **`IO/Otbm/OtbmFastTileParser.cpp`**, **`IO/Otbm/OtbmWriterEntry.cpp`**, **`IO/Otbm/OtbmWriter.cpp`**:
  - Remove `OtbmVersion::V5` hardcoding for `ExtSpawnNpcFile`, `ExtZoneFile`, `monster_file` aliasing, and `TileZone`.
  - Parse `TileZone (19)` through the codec registry during/after OTBM load regardless of `otbm_version` (unknown/unclaimed nodes still stay preserved as opaque bytes).
  - Record `has_ext_spawn_npc_file` / `seen_node_types` metadata on `OtbmVersionInfo` / `OtbmReadResult` for `MapFormatDetector`.
- **`IO/SpawnXmlWriter.cpp:134-165`**:
  - Gate `weight` attribute and `alternatives` loop on `const bool is_split = (filter != SpawnKindFilter::All);` (matching Redux `map_xml_io.cpp:108, 228`). Unified `*-spawn.xml` must never emit Canary-only fields.

### 3.3 `Services/` & `Brushes/` Layers

- **`Services/Map/MapSavingService.cpp`**:
  - Accept optional `const IO::ZoneCodecRegistry* zone_codecs = nullptr`.
  - Branch spawn persistence strictly on `map.getFormatProfile().usesSplitSpawns()` (never `is_v5`).
  - Branch zone sidecar persistence strictly on `zone_codecs->find(map.getFormatProfile().zone_system_id)` (never `is_v5`).
  - When a map uses a non-standard pairing (e.g., `OTBM 2` + `SplitMonsterNpc` or `OTBM 3` + `"canary"`), write faithfully and emit one informational warning rather than silently dropping data.
- **`Services/TileMetadataTransfer.h`**, **`Services/ClipboardService.cpp`**, **`Services/ClipboardServicePaste.cpp`**, **`Services/Map/MapEditingService.cpp`**:
  - Replace direct `src.getZoneIds()` / `dst.addZoneId()` calls with `IZoneStore::extractClipboardPayload()` / `applyClipboardPayload()` / `clearRegion()`.
  - Keep `TileFlag` transfer untouched and unconditional.
  - Because `applyClipboardPayload()` checks `payload.systemId() == dst_store.systemId()`, cross-system paste is safely ignored with zero garbage data.
- **`Services/Zones/IZoneToolBehavior.h`** & **`ZoneToolRegistry.{h,cpp}`** (new in Step M6):
  - Decouples map-editing zone actions from specific store types (`Canary` paints tile IDs via `ZoneBrush`; `TFS` paints according to TFS rules; a future 3rd system can register a rectangle/polygon drag tool using the same `HistoryManager` delta path).
- **`Brushes/Types/CreatureBrush`** & **`SpawnBrush`** (aligned with Phase 2):
  - Gate Canary-only behavior (`weight`, `alternatives`, `npc_radius`, `SpawnKind` tagging, `Weight` UI field in `BrushSettingsPanel`) strictly on `map.getFormatProfile().usesSplitSpawns()`.
  - Keep unified `CreatureBrush` + `isNpc_` (preserving `setDirection()`), with PZ blocking for monsters active in **all** modes.

### 3.4 `Application/` Layer

- **`Application/ClientVersionManager.{h,cpp}`**:
  - Add:
    ```cpp
    void setWorkspaceMappingIntent(const Domain::MapFormatProfile& intent);
    void clearWorkspaceMappingIntent();
    [[nodiscard]] const std::optional<Domain::MapFormatProfile>& getWorkspaceMappingIntent() const noexcept;
    [[nodiscard]] bool hasWorkspaceMappingIntent() const noexcept;
    ```
  - Clear `workspace_mapping_intent_.reset()` inside `ClientVersionManager::releaseAll()` (`ClientVersionManager.cpp:117-138`) — this guarantees both "Close All Tabs" (`SessionLifecycleManager::processDeferredActions()`) and "Switch Client" (`performVersionSwitch()`) reset the intent cleanly.
- **`Application/MapDefaultsResolver.{h,cpp}`** (new):
  - Pure stateless helper returning `ResolvedNewMapDefaults { Domain::MapFormatProfile profile; bool locked_by_workspace; }`:
    - If `client_version_manager.hasWorkspaceMappingIntent()` -> returns `{ *intent, true }`.
    - Otherwise (Startup Screen, zero open maps) -> derives default profile from the selected `Domain::ClientVersion`:
      - `ItemDataSource::Protobuf` -> `{ V5, SplitMonsterNpc, "canary" }` (editable by user before creating the first map).
      - `ItemDataSource::OTB` / `ItemDataSource::SRV` -> `{ default_otbm, Unified, "" }` (editable by user before creating the first map).
- **`Application/ServiceContainer.h`**:
  - Own `std::unique_ptr<IO::ZoneCodecRegistry> zone_codecs;` (registered at startup in `Application.cpp` composition root — zero singletons).
- **`Application/MapLoadingService.{h,cpp}`** & **`MapLoadingSidecars.cpp`**:
  - Accept `const IO::ZoneCodecRegistry& zone_codecs`.
  - After OTBM header/body load, run `IO::MapFormatDetector`:
    - Set `map.setFormatProfile(detected_profile)`.
    - If `detected_profile.hasZones()`, create store via `zone_codecs.createEmptyStore(detected_profile.zone_system_id)`, populate OTBM tile extensions (or pass store directly during parse), and invoke `codec.readSidecar(...)`.
    - If `!detected_profile.hasZones()`, keep `zone_store_ == nullptr`.
  - On `createNewMap()` / `createNewMapWithExistingClientData()`, apply `config.format_profile` and instantiate an empty `IZoneStore` if `config.format_profile.hasZones()`.
- **`Application/MapOperationHandler.h`** & **`MapOperationCreateAndSec.cpp`**:
  - On first successful map load or creation (when `!version_manager.hasWorkspaceMappingIntent()`), lock `version_manager.setWorkspaceMappingIntent(map->getFormatProfile())`.
  - In `checkMapCompatibility()` (`MapOperationCreateAndSec.cpp:271-325`), also check `incoming_profile.isIntentCompatibleWith(*workspace_intent)` (pre-computed via `OtbmReader::readHeader()` + `MapFormatDetector` header/sidecar probe, without loading the whole second map). On mismatch, populate `MapCompatibilityResult` with both expected and incoming `spawn_mode` / `zone_system_id` and set a clear error message explaining that all open maps must be closed to switch client/intent.
  - On `handleNewMapDirect()`, if `workspace_mapping_intent_` is locked, enforce `config.format_profile = *workspace_mapping_intent_` (defensive invariant even if invoked via shortcut `Ctrl+N`).

### 3.5 `Presentation/` & `UI/` Layers

- **`Presentation/Overlays/ZoneOverlay.{h,cpp}`** (owned by `OverlayManager`, `Presentation/Overlays/OverlayManager.h`):
  - Queries `map.getZoneStore()->collectOverlayPrimitives(...)` and draws tile cells, rectangles, or polygons generically.
  - Gated by `view_settings.always_show_zones` (or active zone tool) AND `map.getFormatProfile().hasZones()`.
- **`UI/Panels/Zones/IZonePanelView.h`** & **`ZonePanelRegistry.{h,cpp}`** (new in Step M6):
  - Dispatches palette panel rendering based on `map.getFormatProfile().zone_system_id`.
  - When `zone_system_id.empty()`, displays a clean informational state ("Zones are disabled for this workspace mapping intent").
- **`UI/Panels/NewMapPanel.{h,cpp}`** & **`UI/Dialogs/NewMapDialog.{h,cpp}`**:
  - Extend `NewMapPanel::State` and `Services::NewMapConfig` (`Application/MapLoadingService.h:34-42`) with `Domain::MapFormatProfile format_profile;`.
  - Add 3 controls: `OTBM Version`, `Spawn Format` (`Unified (-spawn.xml)` / `Split (-monster.xml + -npc.xml)`), `Zone System` (`None` / registered codec names).
  - When `locked_by_workspace == true`, display these fields as inherited/read-only with a concise tooltip/hint: `"Inherited from active workspace. Close all maps to change mapping intent."` (ASCII-safe strings per `AGENTS.md`).
- **`UI/Dialogs/MapCompatibilityPopup.{h,cpp}`**:
  - Extend `MapCompatibilityResult` with `expected_spawn_mode`, `incoming_spawn_mode`, `expected_zone_system`, `incoming_zone_system`, and `bool intent_mismatch`.
  - Keep **Pattern A** right-aligned footer ordering (`[Close All & Switch] [Cancel]`, uniform sibling width/height per `cta-first-ui`).
- **`UI/Panels/MapPropertiesPanel.{h,cpp}`**:
  - Show `Spawn Format` and `Zone System` read-only summary in multi-tab workspaces, noting that changing workspace intent requires closing all maps and reopening/switching client.

---

## 4. Ordered Implementation Plan (Steps M1–M6)

Execute sequentially; each step compiles cleanly, passes `python tools/check_arch.py`, and keeps tests green.

| Step | Deliverables | Files Touched (Primary) | Depends On |
| --- | --- | --- | --- |
| **M1** | Introduce `MapFormatProfile` & decouple `SpawnStorageMode` from `OtbmVersion::V5`. Fix `SpawnXmlWriter` omitting `weight`/`alternatives` in `Unified` mode. | `Domain/MapFormatProfile.h` (new), `Domain/ChunkedMap.{h,cpp}`, `IO/Otbm/OtbmReaderHeader.cpp`, `IO/Otbm/OtbmWriterEntry.cpp`, `IO/SpawnXmlWriter.cpp`, `Services/Map/MapSavingService.cpp`, `Application/MapLoadingSidecars.cpp` | Phase 0 (done) |
| **M2** | Introduce `IZoneStore`, `IZoneDelta`, `IZoneClipboardPayload`, `ZoneOverlayPrimitive`; migrate Canary storage to `CanaryZoneStore` (absorbing `ZoneIndex` DSU design); wire polymorphic hooks into `HistoryEntry`/`HistoryManager`, `TileMetadataTransfer`, `ClipboardService`, `MapEditingService`. Remove `TileExtraData::zone_ids`. | `Domain/Zones/{IZoneStore,IZoneDelta,IZoneClipboardPayload,ZoneOverlayPrimitive}.h` (new), `Domain/Zones/CanaryZoneStore.{h,cpp}` (new), `Domain/Tile.{h,cpp}`, `Domain/History/{MapMetadataDeltas,HistoryEntry,HistoryManager}.{h,cpp}`, `Services/TileMetadataTransfer.h`, `Services/ClipboardService*.cpp`, `Services/Map/MapEditingService.cpp` | M1 |
| **M3** | Introduce `IZoneCodec`, `ZoneCodecRegistry`, `CanaryZoneCodec`, `MapFormatDetector`. Decouple `OtbmFastTileParser.cpp:215` and `OtbmWriter.cpp:192-222` from `OtbmVersion::V5`. Register `ZoneCodecRegistry` in `ServiceContainer` / `Application.cpp`. | `IO/Zones/{IZoneCodec,ZoneCodecRegistry,CanaryZoneCodec}.{h,cpp}` (new), `IO/MapFormatDetector.{h,cpp}` (new), `IO/Otbm/{OtbmReader,OtbmFastTileParser,OtbmWriter,OtbmWriterEntry}.{h,cpp}`, `Application/ServiceContainer.h`, `Application/MapLoadingService.{h,cpp}`, `Application/MapLoadingSidecars.cpp` | M2 |
| **M4** | Implement strict **Workspace Mapping Intent** in `ClientVersionManager` + `MapDefaultsResolver`. Enforce inheritance in `NewMapDialog`/`NewMapPanel`/`NewMapConfig`, mismatch gating in `MapOperationHandler::checkMapCompatibility()`/`MapCompatibilityPopup`, and summary display in `MapPropertiesPanel`. | `Application/ClientVersionManager.{h,cpp}`, `Application/MapDefaultsResolver.{h,cpp}` (new), `Application/MapLoadingService.h`, `Application/MapOperationCreateAndSec.cpp`, `UI/Panels/{NewMapPanel,MapPropertiesPanel}.{h,cpp}`, `UI/Dialogs/{NewMapDialog,MapCompatibilityPopup}.{h,cpp}` | M3 |
| **M5** | Implement TFS zone plugin (`TfsZoneStore`, `TfsZoneCodec`, `TfsZonePanelView`) and register it in `ZoneCodecRegistry` / `ZonePanelRegistry`. | `Domain/Zones/TfsZoneStore.{h,cpp}` (new), `IO/Zones/TfsZoneCodec.{h,cpp}` (new), `UI/Panels/Zones/TfsZonePanelView.{h,cpp}` (new), `Application.cpp` | M4 + **TFS schema confirmation** |
| **M6** | Wire `ZoneToolRegistry`, generic `ZoneOverlay` (in `OverlayManager`), and `ZonePanelRegistry` together with Phase 2 brush parity (`zone-brush.md`, `creature-brush.md`, `spawn-brush.md`). | `Services/Zones/{IZoneToolBehavior,ZoneToolRegistry}.{h,cpp}` (new), `Presentation/Overlays/{ZoneOverlay,OverlayManager}.{h,cpp}`, `UI/Panels/Zones/{IZonePanelView,ZonePanelRegistry}.{h,cpp}` (new) | M4 (M5 optional) |

> **Note**: Steps **M1–M4** have **zero** dependency on the exact TFS zone on-disk format and can be executed immediately. Also note `Domain/ChunkedMap.cpp` (468L), `Services/Map/MapSavingService.cpp` (344L), and `Application/MapLoadingSidecars.cpp` (319L) — keep new code in dedicated files so every file stays well under 500 lines. All new `.cpp` files must be added explicitly to `ImguiMapEditor/CMakeLists.txt`.

---

## 5. Cross-Plan Alignment & Deprecations

- **[zone-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/zone-brush.md)**: `Domain::ZoneIndex` (8-connected DSU) and `ChunkedMap` zone helpers move into `Domain/Zones/CanaryZoneStore.{h,cpp}`. `ZoneOverlay` renders generic `ZoneOverlayPrimitive`s instead of reading `Tile::getZoneIds()`. `ZonePaletteWindow` implements `IZonePanelView` for `"canary"`. Bind `ViewSettings::always_show_zones` (and reconcile `show_zones` menu entry from `MenuBarTomlTests.cpp:115`).
- **[creature-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/creature-brush.md)** & **[spawn-brush.md](file:///e:/Github/tibia-imgui-map-editor/docs/brush-audit/spawn-brush.md)**: Gate `weight`, `alternatives`, `npc_radius`, `SpawnKind` tagging, and the `Weight` tool option strictly on `map.getFormatProfile().usesSplitSpawns()` — never on `otbm_version == V5` or `hasZones()`.
- **Pre-existing `OtbmV5GzipTests` / `OtbmV5SpawnSchemaTests.h`**: Keep existing OTBM V5 behavior green by ensuring `MapFormatDetector` detects `SplitMonsterNpc` + `"canary"` whenever V5 Canary files/nodes are present, and `Unified` whenever only `*-spawn.xml` is present.

---

## 6. Verification & Standalone CTest Plan

Create headless test executable `ImguiMapEditor/Tests/MapFormatAndZonesTests.cpp` using standalone throw-on-failure `require(...)`, registered via `add_tme_test(MapFormatAndZonesTests ...)` in `ImguiMapEditor/CMakeLists.txt`:

1. **Matrix Round-Trip (`OTBM 1..5` x `SpawnStorageMode` x `ZoneSystemId`)**:
   - Save & reload `OTBM V2` + `SplitMonsterNpc` + `"canary"` and verify `ExtSpawnNpcFile`, `ExtZoneFile`, `TileZone`, monster `weight`, and `alternatives` round-trip intact.
   - Save & reload `OTBM V5` + `Unified` + `""` (no zones) and verify single `*-spawn.xml` with **no** `weight` or `alternatives` attributes emitted and `zone_store_ == nullptr`.
   - Save & reload `OTBM V3` + `Unified` + `"canary"` and verify Canary zones survive without forcing `SplitMonsterNpc`.
2. **`SpawnXmlWriter` Unified Guard**:
   - A monster with non-default `weight` and `alternatives` written under `SpawnKindFilter::All` emits neither `weight` nor duplicate `<monster>` alternative nodes; under `MonstersOnly` it emits both.
3. **`MapFormatDetector` Precedence & Conflicts**:
   - `ExplicitInOtbm` > `DeclaredInHeader` > `SidecarAutoDetected` > `None`.
   - Empty OTBM 5 map with no sidecars and no `TileZone` resolves `zone_system_id == ""` (optional zones).
   - Two mock codecs claiming equal confidence emit a warning and select deterministically by `priority()`.
4. **Strict Workspace Mapping Intent Lifecycle**:
   - Opening/creating first map locks `ClientVersionManager::getWorkspaceMappingIntent()`.
   - `MapDefaultsResolver` returns `{ intent, locked_by_workspace = true }` for subsequent new maps; new map receives a fresh empty `IZoneStore` (no leaked zones from tab 0).
   - `checkMapCompatibility()` rejects a second map with mismatched `spawn_mode` or `zone_system_id` even when OTB items major/minor match.
   - `ClientVersionManager::releaseAll()` (simulating close-all-tabs and client switch) clears `workspace_mapping_intent_` back to `std::nullopt`.
5. **3rd Structurally Different Zone System Proof (`MockRectZoneStore` + `MockRectZoneCodec`)**:
   - In-test rectangle-based zone system (zero `Tile` storage, arbitrary `(min_pos, max_pos, name)` regions) registered into `ZoneCodecRegistry`:
     - Auto-detected on load via `probe()`.
     - Supports `HistoryManager` undo/redo polymorphically via `IZoneDelta`.
     - Supports `ClipboardService` copy/cut/paste via `IZoneClipboardPayload`, and safely ignores paste into a `"canary"` map (and vice versa).
     - Emits `RectRegionOverlayPrimitive` via `collectOverlayPrimitives()`.
     - Zero changes to `Tile`, `HistoryManager`, `ClipboardService`, or `OtbmWriter`.

**Verification commands**:
```powershell
python tools/check_arch.py
python tools/generate_lookup_tables.py --check
.\tools\build.ps1 MapFormatAndZonesTests -Test
ctest --test-dir build-ninja -LE gl --output-on-failure
```

---

## 7. Definition of Done & Verified TFS Wire Specification

- [x] `Domain/MapFormatProfile.h` replaces `otbm_version == V5` feature branching in `IO/`, `Services/`, `Application/`, and `UI/`.
- [x] `SpawnXmlWriter` omits `weight` and `alternatives` in `SpawnKindFilter::All` (`Unified`) mode.
- [x] `CanaryZoneStore` + `CanaryZoneCodec` + `MapFormatDetector` handle OTBM 1-5 with optional zones and remove `TileExtraData::zone_ids`.
- [x] `TfsZoneStore` + `TfsZoneCodec` + `TfsZonePanelView` implement the verified OTAcademy/RME TFS zone format (`683f0dbfb459909197966b5024943e7f42508c5c` & `5babbbc5d6eddd74e72ac52be7982d6452753322`).
- [x] `ZoneToolRegistry`, `ZonePanelRegistry`, and generic `ZoneOverlay` (in `OverlayManager`, rendered from `MapPanel`) are wired via `UIComponentContainer` + `UIFactory` + `ZoneSystemSetup`.
- [x] `ClientVersionManager::workspace_mapping_intent_` locks on first map (`SessionWiringService::wireResources`), enforces inheritance on `NewMapDialog` / `Ctrl+N`, rejects mismatched second maps (pre-load probe + post-load check to catch headerless TFS `0x0040` zones), and clears on close-all / switch-client (`releaseAll()`).
- [x] `MapFormatAndZonesTests` passes, including the orthogonal matrix, `OtbmIdConverter` TFS preservation, `SpawnXmlWriter` guard, `MapFormatDetector` precedence, Workspace Mapping Intent lifecycle, Canary/TFS tools + overlays, in-test `MockRectZoneStore`/`MockRectZoneCodec` 3rd-system extensibility proof, and guarded real-map smoke tests.
- [x] `python tools/check_arch.py` and `python tools/generate_lookup_tables.py --check` exit 0.

### Verified TFS Zone Wire Spec (OTAcademy/RME `683f0dbf`)

- **No OTBM header attribute** and **no XML sidecar file**.
- Uses tile flag bit `0x0040` (`OtbmTileFlag::ZoneBrush = 1 << 6`) inside `OTBM_ATTR_TILE_FLAGS` (`3`).
- Immediately after the `uint32_t flags` field, when `(flags & 0x0040) != 0`, non-zero `uint16_t` zone IDs are read/written sequentially, terminated by `uint16_t(0)`.
- `0x0040` is stripped before calling `tile->orMapFlags(...)` so it never leaks into `Tile::flags_` or `unknownMapFlags`.
- Pure numeric IDs `1..65535`; `zoneId == 0` clears all TFS zones on both draw and undraw; `zoneId > 0` adds on draw (requiring ground) and removes on undraw.
- Overlays intentionally share ImGui's unified Golden-Ratio HSV 1024-entry color LUT and 50/50 multi-zone split tile rendering with Canary zones (decision Option B; legacy pastel-ring helpers removed), while emitting deduplicated cluster labels formatted as `"zone id: 1/2"`.

### Split Files Added for `<= 500` Lines Compliance

- `Domain/ChunkedMapZones.cpp`, `Domain/Zones/{TileZoneStoreBase,CanaryZoneStore,TfsZoneStore}.cpp`
- `IO/MapFormatDetector.cpp`, `IO/Zones/{ZoneCodecRegistry,CanaryZoneCodec,TfsZoneCodec}.cpp`
- `IO/Otbm/OtbmFastOpaqueParser.{h,cpp}` (hosts `parseTileZoneChild` moved from `OtbmFastTileParser.cpp`)
- `Services/Zones/ZoneToolRegistry.cpp`
- `Application/{MapLoadingNewMap,MapDefaultsResolver,ZoneSystemSetup}.cpp`
- `Presentation/Overlays/ZoneOverlay.cpp`
- `UI/Panels/Zones/{ZonePanelRegistry,CanaryZonePanelView,TfsZonePanelView}.cpp`
- `Tests/{MapFormatAndZonesTests.cpp,MapFormatMockRectZone.h,MapFormatZoneProofTests.h}`
