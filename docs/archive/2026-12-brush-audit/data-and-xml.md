# Data Packs & XML Loading Pipeline — Parity Audit & Implementation Plan

## Part 1 — Parity Audit Report (Redux vs ImGui)

### 1. Executive Summary & Parity Verdict

**Parity Verdict: Partial**

- **Data packs**: ImGui ships 27 of 37 Redux version folders (`79.75 MB` vs `113.94 MB`, delta `+34.18 MB` / `113.32 MB` without `conversion_report.json`). **10 version folders are missing** (`1010`, `1020`, `1021`, `1030`, `1031`, `1035`, `1041`, `1077`, `10100`, `1525-CrystalServer`), **`data/1271/` is truncated** (19 of 63 files; lacks `materials.xml`, `palettes.xml`, `borders/`, `brushes/`, `creatures/`, `items/`, `items.otb`, and 37 tilesets), and `data/1098/palettes.xml` is missing `<include folder="tilesets/collections/" subfolders="true" />`. Across all other 25 shared versions, all 1,722 files are byte-identical.
- **XML loading pipeline**: ImGui has a cleaner decoupled `IO/` layer (no globals, explicit registries/hooks), but suffers **6 P0 bugs/gaps** (broken `1271`, 10 missing versions, `CreatureXmlReader` failure on `1525-CrystalServer` `monsters.xml`/`npcs.xml` + `lookaddons`/camelCase attrs, `<door type="window">` `open` defaulting to `false` instead of `true`, dropped `<border type="optional">`, and `BrushRegistry::addBrush` overwriting duplicate brush names instead of merging).
- **Upstream XML & config drift**: `ImguiMapEditor/clients_templates.toml` (not `.json` — stale name in `AGENTS.md`) has 139 profiles vs Redux `data/clients.toml` (69) and `source/clients.toml` (66), with `15.25` mispointed at `1330` and `12.86` signature/transparency divergence. Both repos silently drop several tags/attrs that actually appear in Redux `data/` (notably wall/carpet `<alternate>`, `<friend id="...">`, nested `<alternate><alternate>`).

### 2. How It Works in RME Redux

- **Client config**: `source/app/client_version.cpp:47,273,331-342` reads/writes `clients.toml`. Two copies exist: `source/clients.toml` (66 entries, `configType` = `otb`/`srv`) and `data/clients.toml` (69 entries, adds `10.98dat`, `1098-BlackTek`, `15.25`; uses `configType` = `dat_otb`/`dat_only`/`protobuf_only`). Neither copy includes `1035` despite `data/1035/` existing.
- **Manifest orchestration**: `source/game/materials.cpp:79-262` (`Materials::loadMaterials`, `unserializeMaterials`, `loadModuleIncludes`, `loadTilesetSources`, `loadPaletteIncludes`) uses `source/game/material_include_resolver.cpp:7-75`:
  - Processes `<metaitem id="..."/>` (`materials.cpp:108-111` -> `g_item_definitions.ensureMetaItem`).
  - Requires all 6 sections: `borders`, `brushes`, `creatures`, `items`, `tilesets`, `palettes` (`materials.cpp:120-123`).
  - Dispatches `<border>` -> `Brushes::unserializeBorder` (`source/brushes/brush.cpp:198-215`) and `<brush>` -> `Brushes::unserializeBrush` (`brush.cpp:114-196`).
  - **Duplicate brush names**: `brush.cpp:127,169` looks up an existing `Brush*` by name and calls `brush->load(node, subWarnings)` again, merging/appending into the existing brush instead of overwriting it.
  - Enforces that every palette `<include>` file appears in `materials.xml` `<tilesets>` (`materials.cpp:437-453`); marks `isCollection` when `as_lower_str(palette.name) == "collection"` (`materials.cpp:500,512-519`).
  - Uses globals `g_brushes`, `g_item_definitions`, `g_creatures`, `g_materials`, `g_gui`.
- **Borders**: `source/brushes/ground/auto_border.cpp:42-98` (`AutoBorder::load`) reads `type="optional"` -> sets `ItemFlag::IsOptionalBorder` (`lines 48-52,82-84`), reads `group`, sets `AlwaysOnBottom` + `IsBorder` + `BorderGroup` + `BorderAlignment`, and validates item IDs against `g_item_definitions`.
- **Brushes**:
  - Ground (`source/brushes/ground/ground_brush_loader.cpp:16-418`): reads `lookid`, `server_lookid`, `z-order`, `solo_optional`, `randomize`, `<item>`, `<optional>`, `<border>` (supports `id="0"`, `ground_equivalent`, `to="all"|"none"|<name>`, `super`, `align`, `<specific>` with `keep_border`, `match_border`, `match_group`, `match_item`, `replace_border`, `replace_item`, `delete_borders`), `<friend>`, `<enemy>`, `<clear_borders>`, `<clear_friends>`.
  - Wall / Wall decoration (`source/brushes/wall/wall_brush_loader.cpp:69-243`): reads `lookid`, `server_lookid`, `<wall type="...">` with `<item>` and `<door>` (`open` defaults to **`true`** at `line 152`; missing `open` is skipped only for non-windows at `lines 155-160`; expands `any door`/`any window`/`any`; sets `WallHateMe`, `IsOpen`, `IsLocked`, `IsBrushDoor`), and `<friend name="..." redirect="..."/>` (single `redirect_to` target, validates target is `WallBrush`). Does **not** parse `<alternate>`, `draggable`, `thickness`, `on_blocking`, or `<friend id="...">`.
  - Doodad (`source/brushes/doodad/doodad_brush_loader.cpp:22-203`): reads `lookid`, `server_lookid`, `on_blocking`, `on_duplicate`, `redo_borders`/`reborder`, `one_size`, `draggable`, `remove_optional_border`, `thickness` (`num/den` stored as integer `thickness` + `thickness_ceiling`), `<alternate>` (non-recursive), `<item>` (via `Item::Create`, preserves `subtype`, requires `chance`), `<composite>` (x/y in `[-32767,32767]`, z in `[-7,7]`). Merges top-level items into `alternatives.back()` when `<alternate>` also exists (`lines 93-94`).
  - Table (`source/brushes/table/table_brush_loader.cpp:14-110`): reads `server_lookid` then `lookid` fallback, `<table align="...">` with child `<item>`.
  - Carpet (`source/brushes/carpet/carpet_brush_loader.cpp:14-115`): accepts `align="center"` (`CARPET_CENTER`, `line 40`), reads child `<item>` (requires `chance`) and sets `use_local_id = false` so `<carpet id="...">` is only used when no child `<item>` exists (`lines 52-112`). Does **not** parse `on_blocking` or `<alternate>`.
- **Creatures**: `source/game/creatures.cpp:77-219,387-432` accepts root `<creatures>`, `<monsters>` (`defaultKind="monster"`), or `<npcs>` (`defaultKind="npc"`); reads `<creature>`, `<monster>`, `<npc>`; supports `lookaddon` AND `lookaddons`, `lookmount`, child `<look ...>` node (with aliases `type`, `item`/`lookex`/`typeex`, `mount`, `addon`/`addons`, `head`/`body`/`legs`/`feet`), and `importXMLFromOT` (`lines 440-501`). Case-sensitive lookup misses camelCase `lookAddons`/`lookType`/etc. in `npcs.xml`.
- **Items XML**: `source/item_definitions/formats/xml/xml_item_parser.cpp:10-173` handles `fromclientid`/`toclientid`, `forceuse`/`multiuse`/`usable`, `fulltile`/`fullground`, `maxtextlength`, `right-hand`/`left-hand` slots, `ITEM_GROUP_MAGICFIELD`, `Decays` flag. Uses `pugi::xml_attribute::as_*()` (non-throwing).
- **Tilesets**: `materials.cpp:310-391,467-522` resolves `<brush name="...">` (falls back to `g_creatures`), `<item id|fromid/toid>` (normalizes inverted ranges, skips missing defs), `<creature name="...">`. Ignores `<separator>` and `<brush item="...">` and inline creature look attributes.

### 3. How It Works in Tibia ImGui

- **Client config**: `ImguiMapEditor/clients_templates.toml` (139 entries, `configType` = `otb`/`dat`/`protobuf`, includes `datFormat`, `default`). Loaded by `Services/ClientVersionRegistry.cpp:17-25` via `Services/StoragePaths.cpp:234-255` (`findBundledTemplatesToml()`). `ImguiMapEditor/CMakeLists.txt:712-753` copies `../data/` (excluding `clients_saved.*`, legacy `clients_templates.json`, `hotkeys.json`), then overwrites `data/clients_templates.toml`, `data/shaders/`, and `data/fonts/fa-solid-900.ttf`.
- **Manifest orchestration**: `Services/TilesetService.cpp:79-125` constructs `IO::MaterialsXmlReader` with explicit `DataHooks` (`load_creatures`, `load_items`) and calls `brushRegistry_.bindGroundEquivalentIds(...)`. `IO/MaterialsXmlReader.cpp:32-260` loads `borders`, `brushes`, `creatures`, `items`, `tilesets`, `palettes` in dependency order with cycle protection (`loadedFiles_`).
  - **Dead layer coupling**: `IO/MaterialsXmlReader.h:21-26,68-71,118-121` forward-declares and stores 4 unused `Services::Brushes::*LookupService*` pointers passed from `TilesetService.cpp:115-118`. (`tools/check_arch.py` only inspects `#include`, so it does not flag this.)
  - Ignores `<metaitem>` (`MaterialsXmlReader.cpp:55-71`).
  - `processBordersNode()` (`MaterialsXmlReader.cpp:77-110`) parses `id`, `group`, and `<borderitem edge item|id chance>`; ignores `type="optional"` (`Brushes/Data/BorderBlock.h:115-127` has no `isOptionalBorder` field).
- **Brushes**:
  - Dispatch: `IO/BrushXmlReader.cpp:36-126` accepts root `<brushes>` or `<materials>`; accepts node tags `brush`/`ground`/`wall`/`doodad`/`table`/`carpet`; dispatches `ground`/`border`, `wall`, `wall decoration`, `doodad`, `table`, `carpet`.
  - Ground: `IO/BrushXmlReaderTypes.cpp:33-94` + `IO/BrushXmlReaderHelpers.h:129-202` parses `z-order`, `server_lookid`/`lookid`, `<item>`, `<border>` (merges template block when `!childNode.child("borderitem")` — `lines 56-69`), `<optional>` (`solo_optional`), `<friend>`, `<enemy>`, `<clear_borders>`, `<clear_friends>`. `Brushes/Types/GroundBrush.cpp:428-440` handles `friendNames_.contains("all")` and `hateFriends_`. `Brushes/Types/GroundBorderUpdater.cpp:121-126` treats empty `targetName` and `"all"` as wildcard. `GroundBrush.h:17-23,31` contains unused dead struct `SpecificCaseRule`.
  - Wall / Wall decoration: `IO/BrushXmlReaderHelpers.h:204-291` (`parseWallLikeBrush<TBrush>`) parses `<wall type>` -> `<item>`, `<door>` (`isOpen` defaults to **`false`** at `line 229`!), expands `any door`/`any window`/`any`, collects `wallHateMe` items, parses `<friend name redirect>`. Ignores `draggable`, `thickness`, `on_blocking`, `<alternate>`, direct `<item>`, `<friend id>`.
  - Doodad: `IO/DoodadXmlHelper.cpp:215-304` parses `draggable` (default `false`), `redo_borders`/`reborder`, `one_size`, `remove_optional_border`, `on_blocking`, `on_duplicate`, `thickness` (collapsed to `float`), `<alternate>` (non-recursive), `<item>` (strict integer `chance`, clamps negatives to 0, preserves `subtype`), `<composite>` (`dx/dy` in `[-32,32]`, `dz` in `[-15,15]`, preserves `subtype`).
  - Table / Carpet: `IO/BrushXmlReaderTypes.cpp:118-169` parses `<table align>` and `<carpet align>` (including `EdgeType::Center` in `Brushes/Enums/BrushEnums.cpp:19`), accepts both local `id` and child `<item>` (adds both if both exist).
  - **Duplicate names**: `Brushes/BrushRegistry.cpp:38-68` **overwrites** existing brush with the same normalized name and calls `unregisterAllBindingsForBrush(oldBrush)`.
- **Creatures**: `IO/CreatureXmlReader.cpp:7-139` enforces root `<creatures>` (`lines 11-12`), supports `<monsters>/<monster>`, `<npcs>/<npc>`, flat `<creature>/<npc>/<monster>`, parses `looktype`, `lookitem`, `lookmount`, `lookaddon`, colors, and `lookmounthead/body/legs/feet`. Does **not** accept `<monsters>`/`<npcs>` roots, `lookaddons`, camelCase attrs, or `<look>` child nodes.
- **Items XML**: `IO/ItemXmlReader.cpp:10-263` handles `name`, `article`, `editorsuffix`, `clientid`/`client_id`/`clientId`, and 36 attribute keys (including `minimapcolor`, `pickupable`, `unpassable`/`blocking`, `blockprojectile`, `walkstack`, `alwaysontop`, `decayto`, `duration`/`decaytime`, `stopduration`, `lightlevel`, `lightcolor`, `allowdistread`, `floorchange*ex`). Uses unguarded `std::stoi`/`std::stoul`/`std::stof` (`lines 112-245`) and `uint16_t` loop (`line 33`, wraps if `toid == 65535`).
- **Tilesets & Palettes**: `IO/TilesetXmlReader.cpp:49-299` parses `<brush name>`, `<item id|fromid/toid>`, inline and reference `<creature>` (uses `getBrushForCreature()` first, computes unused `bool isNpc` at `line 190`, drops `lookitem`), `<separator name>`. `isCollectionSourceFile()` (`lines 22-27`) checks only filename substring `"collection"`. `resolvePlaceholders()` (`lines 258-298`) resolves placeholders via `getBrush()` instead of `getBrushForCreature()` for creature entries. `IO/PaletteXmlReader.cpp:21-208` handles `<include file>` (with optional `tileset` attr) and `<include folder subfolders>`.
- **Other readers**: `IO/ZonesXmlReader.cpp` (zone XML sidecar, `<zones><zone zoneid|id name>`), `IO/MountXmlReader.cpp` (TFS `data/mounts.xml`, `<mounts><mount id clientid name>`). `IO/XmlUtils.cpp` wraps `pugi::xml_document::load_file(path.c_str())` cleanly for UTF-16 Windows paths.

### 4. Feature-by-Feature Parity Matrix

| Capability | Redux | ImGui | Status | Priority |
| --- | --- | --- | --- | --- |
| Client version data packs | 37 complete dirs (`113.94 MB`) | 26 complete + `1271` truncated + 10 missing (`79.75 MB`) | Missing / Broken | **P0** |
| `1098/palettes.xml` Collection folder include | `<include folder="tilesets/collections/" subfolders="true" />` | `<tileset />` (empty) | Missing | **P1** |
| `clients.toml` / `clients_templates.toml` alignment | `data/clients.toml` (69) / `source/clients.toml` (66) | `clients_templates.toml` (139); `15.25` -> `1330`, `12.86` sig/alpha drift, no `7.7-srv` | Partial | **P1** |
| `materials.xml` 6-section include resolution | `MaterialIncludeResolver` + cycle/manifest checks | `MaterialsXmlReader` + `loadedFiles_` cycle guard + explicit `DataHooks` | Full (ImGui cleaner) | — |
| `materials.xml` `<metaitem id="..."/>` | Calls `ensureMetaItem(id)` (`materials.cpp:108-111`) | Ignored (`MaterialsXmlReader.cpp:55-71`) | Missing | **P1** |
| `borders.xml` `type="optional"` | Sets `ItemFlag::IsOptionalBorder` (`auto_border.cpp:48-52,82-84`) | Ignored (`MaterialsXmlReader.cpp:90-108`, `BorderBlock.h`) | Missing | **P0** |
| `borders.xml` `group` & `borderitem` | Reads `group`, `item`, `edge` | Reads `group`, `item`/`id`, `edge`, `chance` | Full (ImGui superset) | — |
| Duplicate `brush/@name` handling | Reuses existing `Brush*`, merges via `load()` (`brush.cpp:127,169`) | Overwrites & unregisters old brush (`BrushRegistry.cpp:49-60`) | Broken | **P0** |
| Ground brush core (`z-order`, `item`, `border`, `optional`, `specific`, `friend`/`enemy`, `clear_*`) | `ground_brush_loader.cpp` | `BrushXmlReaderTypes.cpp` + `BrushXmlReaderHelpers.h` | High (`id="0"`, `randomize` minor) | **P2** |
| Ground `border` with both `id` and `borderitem` | `id` wins, ignores inline items | Inline items win, skips `templateBlock` merge (`BrushXmlReaderTypes.cpp:56`) | Partial (0 hits currently) | **P2** |
| `wall`/`door` missing `open` attr | Defaults `isOpen = true` (`wall_brush_loader.cpp:152-160`) | Defaults `isOpen = false` (`BrushXmlReaderHelpers.h:229`) | Broken (1,362 hits) | **P0** |
| `wall` `<alternate>`, `draggable`, `thickness`, `on_blocking`, direct `<item>` | Ignored (`wall_brush_loader.cpp`) | Ignored (`BrushXmlReaderHelpers.h:204-291`) | Missing (both; 68–78 hits) | **P1** |
| `wall decoration` `on_blocking` | Ignored | Ignored | Missing (both; 70 hits) | **P1** |
| `wall` `<friend id="..." redirect="true"/>` | Ignored (`name` only) | Ignored (`name` only) | Missing (both; 35 hits) | **P1** |
| `wall` multi-redirect warning & `WallBrush` type check | Checks `is<WallBrush>()` & warns >1 redirect (`wall_brush_loader.cpp:230-238`) | Appends to `redirectNames_` silently | Partial | **P2** |
| `doodad` core (`draggable`, `redo_borders`/`reborder`, `one_size`, `on_blocking`, `on_duplicate`, `remove_optional_border`, `subtype`, `chance`, `composite`) | `doodad_brush_loader.cpp` | `DoodadXmlHelper.cpp` | High (ImGui stricter bounds/validation) | — |
| `doodad` nested `<alternate><alternate>` | Ignored (non-recursive) | Ignored (non-recursive) | Missing (both; 83 hits) | **P1** |
| `doodad` `thickness="x/y"` precision | Stores integer `(thickness, thickness_ceiling)` | Stores `float` ratio + int fallback | Partial | **P2** |
| `table` (`align`, `item`, `chance`) | `table_brush_loader.cpp` | `BrushXmlReaderTypes.cpp:118-142` | Full | — |
| `carpet` (`align` incl. `center`, `item`, `id`) | `carpet_brush_loader.cpp` (`use_local_id` guard) | `BrushXmlReaderTypes.cpp:144-169` (adds both if present) | High (no `on_blocking`/`<alternate>`) | **P1** |
| `CreatureXmlReader` root `<monsters>`/`<npcs>` | Supported (`creatures.cpp:395-406`) | Fails — `<creatures>` only (`CreatureXmlReader.cpp:11-12`) | Missing / Broken | **P0** |
| `CreatureXmlReader` `lookaddons` & camelCase attrs | `lookaddons` supported; camelCase missed | Both missed (`CreatureXmlReader.cpp:97-136`) | Missing / Broken | **P0** |
| `CreatureXmlReader` `<look>` child / OT import | Supported (`creatures.cpp:108-203,440-501`) | Missing | Partial (OT import only) | **P2** |
| `ItemXmlReader` coverage & safety | `forceuse`/`multiuse`/`usable`/`fulltile`/`maxtextlength`/`right-hand`/`left-hand`, `fromclientid`/`toclientid`, non-throwing | 36 keys (superset for lighting/minimap/flags), unguarded `stoi`/`stoul`/`stof`, `uint16_t` loop wrap | Partial | **P1** |
| `TilesetXmlReader` `<separator>`, inline `<creature>`, creature disambiguation | No `<separator>`, no inline `<creature>` | Has `<separator>`, `getBrushForCreature()`, but unused `isNpc`, dropped `lookitem`, bad `resolvePlaceholders()` | Partial (ImGui mostly better) | **P1** |
| Collection brush tagging | Driven by `palette.name == "collection"` (`materials.cpp:500`) | Filename substring `"collection"` only (`TilesetXmlReader.cpp:22-27`, `DoodadXmlHelper.cpp:116`) | Partial | **P1** |
| `PaletteXmlReader` `<include file|folder>` | Cross-checks `materials.xml` `<tilesets>` | Supports `tileset` attr + fallback by name; no cross-check | High | **P2** |
| Redux `brushes/` icons (73 files) | Present (`59 .png`, `13 .xpm`, `1 .ico`) | Absent (uses FontAwesome `fa-solid-900.ttf`) | Intentional Divergence / Partial | **P1** |
| IO layer architecture | Globals (`g_brushes`, `g_creatures`, `g_materials`) | Clean DI, except 4 dead `Services::Brushes::*` ptrs in `MaterialsXmlReader.h:68-71` | Partial | **P1** |

### 5. What ImGui Does Better (MUST PRESERVE)

- **Zero globals / explicit DI**: `MaterialsXmlReader::DataHooks`, `BrushXmlReader::Dependencies`, and injected registries (`BrushRegistry`, `TilesetRegistry`, `PaletteRegistry`) replace Redux's `g_brushes`/`g_materials`/`g_creatures`/`g_item_definitions`/`g_gui`.
- **Single source of truth for item metadata**: `ItemXmlReader` emits pure `IO::XmlItemFragment` values merged exclusively by `Services::ItemDefinitionResolver` (no loader directly mutating item flags).
- **Unicode-safe XML loading**: `IO::XmlUtils::loadXmlFile()` passes `path.c_str()` directly to `pugixml` (handles `wchar_t*` on Windows).
- **Stronger `ItemXmlReader` editor attributes**: parses `minimapcolor`, `pickupable`, `unpassable`/`blocking`, `blockprojectile`, `walkstack`, `alwaysontop`, `decayto`, `duration`/`decaytime`, `stopduration`, `lightlevel`, `lightcolor`, `allowdistread`, `floorchange*ex`, `clientid`/`client_id`/`clientId`.
- **Better `TilesetXmlReader` & `PaletteXmlReader` features**: preserves `<separator name="..."/>`, supports inline `<creature>` tags, disambiguates creature-vs-doodad name collisions via `getBrushForCreature()`, and supports `<include file="..." tileset="..."/>` and `subfolders="true"`.
- **Stricter `DoodadXmlHelper` validation**: `isValidInteger()` + `std::from_chars` (`DoodadXmlHelper.cpp:16-50,140-154`), clamping negative chances, rejecting out-of-range composite offsets (`dx/dy` in `[-32,32]`, `dz` in `[-15,15]`), skipping empty composites, and supporting `BrushPreviewDescriptor` distinguishing `server_lookid` vs `lookid`.
- **ImGui-specific assets & modern configs**: `data/fonts/fa-solid-900.ttf`, `data/shaders/*.vert|.frag` (10 files), `data/background.jpg`, `data/hotkeys.toml`, `data/menubar.toml`, `data/mounts.xml` (`IO/MountXmlReader`), `IO/ZonesXmlReader`, and `ImguiMapEditor/clients_templates.toml` (139 profiles including 7.10–7.30, 7.7-srv, 8.21–8.54 variants, `datFormat`).
- **Flexible `BrushXmlReader` root handling**: supports both `<brushes>` and `<materials>` roots and tag-name brush types (`<ground>`, `<wall>`, `<doodad>`, `<table>`, `<carpet>`) plus weighted `<borderitem chance="...">` and `match_group`/`replace_item`.

### 6. What Redux Does Better & Missing Parity Features / Bugs

- **P0 — `data/1271/` is severely truncated in ImGui**: Only 19 of 63 files exist (`tilesets/raw/{Interior..Weapons}.xml`, `tilesets/terrain/{Cave..Walls}.xml`). Missing 44 files including `materials.xml`, `palettes.xml`, `borders/borders.xml`, `brushes/brushes.xml`, `creatures/creatures.xml`, `items.otb`, `items/items.xml`, and 37 tileset XMLs (`12.71 - 12.72` cannot load).
- **P0 — 10 client version folders missing from ImGui `data/`**: `1010`, `1020`, `1021`, `1030`, `1031`, `1035`, `1041`, `1077`, `10100`, `1525-CrystalServer`. Nine of these are already referenced by `ImguiMapEditor/clients_templates.toml` (`dataDirectory`), and `15.25` incorrectly points to `1330`.
- **P0 — `CreatureXmlReader` fails on `1525-CrystalServer` `monsters.xml`/`npcs.xml` and drops attributes**: `IO/CreatureXmlReader.cpp:11-12` rejects any root other than `<creatures>` (fails on `<monsters>` and `<npcs>` roots in `data/1525-CrystalServer/creatures/{monsters,npcs}.xml`); `lines 97-136` ignore `lookaddons` (245 hits: 217 in `monsters.xml`, 28 in `npcs.xml`) and camelCase `lookAddons`/`lookMount`/`lookType`/`lookHead`/`lookBody`/`lookLegs`/`lookFeet` (5 each in `npcs.xml`).
- **P0 — `<door type="window">` missing `open` defaults to `isOpen=false`**: `IO/BrushXmlReaderHelpers.h:229` uses `.as_bool(false)` vs Redux `source/brushes/wall/wall_brush_loader.cpp:152-160` defaulting `isOpen = true`. Affects **1,362 `<door type="window">` nodes** across Redux `data/`.
- **P0 — `MaterialsXmlReader::processBordersNode()` drops `border/@type="optional"`**: `IO/MaterialsXmlReader.cpp:90-108` and `Brushes/Data/BorderBlock.h:115-127` lack an optional-border flag; Redux `auto_border.cpp:48-52,82-84` sets `ItemFlag::IsOptionalBorder`. Affects **136 `<border type="optional">` blocks**.
- **P0 — `BrushRegistry::addBrush()` overwrites duplicate brush names instead of merging**: `Brushes/BrushRegistry.cpp:49-60` destroys and unregisters the earlier brush (whereas Redux `brush.cpp:127,169` merges via `load()`). In `1290`/`1330`/`1525-CrystalServer`, 10–11 brush names appear twice — empty forward-decl stubs like `ice` happen to survive, but non-stub duplicates (`rope wall`, `limestone wall`, `sugar cart`, `mossy stone`, `herbs`, `decorative spear`) drop earlier definitions' items/thickness.
- **P1 — `MaterialsXmlReader::load()` ignores `<metaitem id="..."/>`**: 350 occurrences (`80–89`, 10 per version in 35 of 37 versions; absent only in `760` and `800`). Redux calls `ensureMetaItem()` (`materials.cpp:108-111`).
- **P1 — `clients_templates.toml` drift vs Redux `data/clients.toml`**: Missing `7.7-srv` (ImGui has `770/'7.7-srv'` instead of `77/'7.7-srv'`); `12.86` signature/transparency mismatch (`59E48E02`/`00004A10`/`transparency=false` vs Redux `57BBD603`/`42A3`/`transparency=true`); `10.10–10.41`/`10.77`/`10.100` `transparency` inverted (`false` in ImGui vs `true` in Redux); `10.98dat` `dataDirectory='1098'` vs `'canary'`; `15.25` points to `'1330'` with `assets/catalog-content.json` instead of `'1525-CrystalServer'` with `appearances.dat`/`catalog-content.json`. Verify official `12.86` client signatures before changing — do **not** blind-copy Redux `clients.toml`.
- **P1 — `data/1098/palettes.xml` missing Collection include**: Only modified file across shared versions; Redux adds `<include folder="tilesets/collections/" subfolders="true" />`.
- **P1 — `ItemXmlReader` drops editor attributes & throws on malformed values**: `IO/ItemXmlReader.cpp:112-245` calls `std::stoi`/`std::stoul`/`std::stof` without error handling; `line 33` loops `uint16_t currentId` (infinite wraparound if `toid == 65535`); misses `forceuse`, `multiuse`, `usable`, `fulltile`/`fullground`, `maxtextlength`, `right-hand`/`left-hand` slots, and `fromclientid`/`toclientid`.
- **P1 — `TilesetXmlReader` & Collection tagging bugs**: `IO/TilesetXmlReader.cpp:190` computes unused `isNpc` and ignores `lookitem` (2 hits); `resolvePlaceholders()` (`line 284`) calls `getBrush()` instead of `getBrushForCreature()` for creature placeholders; `isCollectionSourceFile()` checks filename substring `"collection"` instead of palette name `"Collection"` or path segment `tilesets/collections/`.
- **P1 — Dropped XML tags/attributes in BOTH Redux and ImGui**:
  - Wall `<alternate>` (68 hits across versions, e.g. `broken wall` loads as an empty brush!), `draggable` (68), `thickness` (68), `on_blocking` (78), direct `<item>` (1: `dragon lair wall (large)` in `1525-CrystalServer`).
  - Carpet `on_blocking` (19) and `<alternate>` (9: `new big brown table, horizontal` in `1525-CrystalServer`).
  - Wall decoration `on_blocking` (70).
  - `<friend id="plaster wall" redirect="true"/>` on `rock wall` (35 hits — uses `id` instead of `name`).
  - Nested `<alternate><alternate>` in doodads (83 hits — e.g. `white caravan wagon`, `caravan wagon chassis`, `orc wagon` in `1010`+).
- **P1 — Dead `IO` -> `Services` forward declarations**: `IO/MaterialsXmlReader.h:21-26,68-71,118-121` stores 4 unused `Services::Brushes::*LookupService*` pointers passed by `Services/TilesetService.cpp:115-118`.
- **P1 — Redux `brushes/` icons (73 files) — partial/intentional divergence**: `59 .png`, `13 .xpm`, `1 .ico` (`circular_1..7`, `door_*`, `optional_border`, `place_creature`, `place_spawn`, `protection_zone`, `pvp_zone`, `icon/editor_icon.*`). ImGui uses FontAwesome vector icons (**Intentional Divergence — ImGui Better** for generic toolbar glyphs), while custom brush-specific overlays/toolbar icons (door variants, circular brush radii) should be checked by the UI/brush docs before deciding to copy.
- **P2 — Helper duplication**: `IO/BrushXmlReaderHelpers.h:30-127` and `IO/DoodadXmlHelper.cpp:41-138` duplicate 9 helper functions verbatim (`parseInt`, `parseThicknessValue`, `readBoolAttribute`, `readBoolAttributeAlias`, `parsePreviewDescriptor`, `isCollectionSourceFile`, `markBrushMetadata`, `parseItemId`, `parseChance`).
- **P2 — Dead code**: `Brushes/Types/GroundBrush.h:17-23,31` defines unused `SpecificCaseRule` (`GroundBorderUpdater.cpp` reads `BorderBlock::getSpecificCases()`).
- **P2 — Stale documentation / build exclusion**: `AGENTS.md` refers to `clients_templates.json` instead of `clients_templates.toml` (`ImguiMapEditor/CMakeLists.txt:720` rightly keeps the legacy `.json` exclusion).
- **P2 — Minor parity gaps**: `DoodadXmlHelper.cpp:52-80` collapses `thickness="x/y"` to `float` (all 13,596 Redux hits are ratios); `BrushXmlReaderTypes.cpp:56` skips template merge if `<border id="...">` also has `<borderitem>` (0 hits currently); `BrushXmlReaderTypes.cpp:156-165` adds both local `carpet/@id` and child `<item>` if both exist (0 hits currently); `PaletteXmlReader.cpp` does not cross-check `materials.xml` `<tilesets>` declarations; `GroundBrush` ignores `randomize` (0 hits currently) and `border/@id="0"` explicit clear; `CreatureXmlReader` lacks `<look>` child support (OT import only); `WallBrush` lacks multi-redirect warning and `WallBrush`-type check; `GroundBorderUpdater.cpp` does not consume `keepBorder()`.
- **P2 — Upstream Redux XML typos & stray files**: `tilesets/raw/Walls.xml` `<ite>` (×5: `1290–1330`, `1525-CrystalServer`); `tilesets/items/Food.xml` `toid1="841"` (×1: `1525-CrystalServer`); `tilesets/terrain/Nature.xml` `<brush item="3311">` (×2: `740`, `810`); `items.xml` `<atrribute>` (×1), `<attribue>` (×8), `aticle` (×4), `articles` (×4); `conversion_report.json` (`0.62 MB` across Redux `data/`, `0.48 MB` already in ImGui `data/`).
- **Intentional Divergence — ImGui Better**: `data/menubar.toml` supersedes Redux `data/menubar.xml`; `ImguiMapEditor/clients_templates.toml` schema (`otb`/`dat`/`protobuf` + `datFormat` + `default`) supersedes Redux's split `source/clients.toml` vs `data/clients.toml`; `data/fonts/`, `data/shaders/`, `data/background.jpg`, `data/hotkeys.toml`, `data/mounts.xml` are ImGui-native.

### 7. Related data/ & XML Findings

#### 7.1 Full Client Version Matrix (`e:\Github\remeres-map-editor-redux\data\` vs `e:\Github\tibia-imgui-map-editor\data\`)

37 version directories in Redux; 27 in ImGui (26 complete, 1 truncated); 10 missing in ImGui; 0 ImGui-only version dirs.

| Version | ImGui Files | Redux Files | Missing in ImGui | Modified | Identical | ImGui MB | Redux MB | `clients_templates.toml` Note |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `740` | 47 | 47 | 0 | 0 | 47 | 0.74 | 0.74 | Present |
| `760` | 88 | 88 | 0 | 0 | 88 | 0.93 | 0.93 | Present (0 `<metaitem>`) |
| `800` | 91 | 91 | 0 | 0 | 91 | 1.54 | 1.54 | Present (0 `<metaitem>`) |
| `810` | 58 | 58 | 0 | 0 | 58 | 1.27 | 1.27 | Present |
| `820` | 61 | 61 | 0 | 0 | 61 | 1.69 | 1.69 | Present |
| `840` | 62 | 62 | 0 | 0 | 62 | 1.75 | 1.75 | Present |
| `850` | 62 | 62 | 0 | 0 | 62 | 1.92 | 1.92 | Present |
| `854` | 62 | 62 | 0 | 0 | 62 | 1.95 | 1.95 | Present |
| `860` | 62 | 62 | 0 | 0 | 62 | 1.93 | 1.93 | Present |
| `870` | 62 | 62 | 0 | 0 | 62 | 2.10 | 2.10 | Present |
| `910` | 62 | 62 | 0 | 0 | 62 | 2.15 | 2.15 | Present |
| `920` | 62 | 62 | 0 | 0 | 62 | 2.16 | 2.16 | Present |
| `946` | 62 | 62 | 0 | 0 | 62 | 2.18 | 2.18 | Present |
| `954` | 62 | 62 | 0 | 0 | 62 | 2.22 | 2.22 | Present |
| `960` | 62 | 62 | 0 | 0 | 62 | 2.27 | 2.27 | Present |
| `970` | 62 | 62 | 0 | 0 | 62 | 2.36 | 2.36 | Present |
| `986` | 62 | 62 | 0 | 0 | 62 | 2.58 | 2.58 | Present |
| **`1010`** | **0** | 62 | **62** | 0 | 0 | 0.00 | 2.48 | Template exists (`dataDirectory='1010'`, `transparency=false` vs Redux `true`) |
| **`1020`** | **0** | 62 | **62** | 0 | 0 | 0.00 | 2.49 | Template exists (`dataDirectory='1020'`, `transparency=false` vs Redux `true`) |
| **`1021`** | **0** | 62 | **62** | 0 | 0 | 0.00 | 2.65 | Template exists (`dataDirectory='1021'`, `transparency=false` vs Redux `true`) |
| **`1030`** | **0** | 62 | **62** | 0 | 0 | 0.00 | 2.71 | Template exists (`dataDirectory='1030'`, `transparency=false` vs Redux `true`) |
| **`1031`** | **0** | 62 | **62** | 0 | 0 | 0.00 | 2.71 | Template exists (`dataDirectory='1031'`, `transparency=false` vs Redux `true`) |
| **`1035`** | **0** | 62 | **62** | 0 | 0 | 0.00 | 2.71 | Template exists (`cfg='dat'`, `dataDirectory='1035'`); absent from Redux `clients.toml` |
| **`1041`** | **0** | 62 | **62** | 0 | 0 | 0.00 | 2.76 | Template exists (`dataDirectory='1041'`, `transparency=false` vs Redux `true`) |
| **`1077`** | **0** | 62 | **62** | 0 | 0 | 0.00 | 2.83 | Template exists (`dataDirectory='1077'`, `transparency=false` vs Redux `true`) |
| **`1098`** | 63 | 63 | 0 | **1** | 62 | 3.30 | 3.30 | `1098/palettes.xml` differs (see 7.2) |
| **`10100`** | **0** | 62 | **62** | 0 | 0 | 0.00 | 3.26 | Template exists (`dataDirectory='10100'`, `transparency=false` vs Redux `true`) |
| **`1271`** | **19** | 63 | **44** | 0 | 19 | **0.04** | 4.17 | **TRUNCATED** — missing core manifests, OTB, brushes, borders, creatures, items, 37 tilesets |
| `1281` | 63 | 63 | 0 | 0 | 63 | 4.18 | 4.18 | Present |
| `1285` | 63 | 63 | 0 | 0 | 63 | 4.21 | 4.21 | Present |
| `1286` | 63 | 63 | 0 | 0 | 63 | 4.50 | 4.50 | Signature/transparency mismatch vs Redux (see 7.3) |
| `1287` | 63 | 63 | 0 | 0 | 63 | 4.60 | 4.60 | Present |
| `1290` | 75 | 75 | 0 | 0 | 75 | 6.71 | 6.71 | Present (11 dup brush names) |
| `1310` | 75 | 75 | 0 | 0 | 75 | 6.74 | 6.74 | Present |
| `1320` | 75 | 75 | 0 | 0 | 75 | 6.85 | 6.85 | Present |
| `1330` | 75 | 75 | 0 | 0 | 75 | 6.88 | 6.88 | Present (10 dup brush names) |
| **`1525-CrystalServer`** | **0** | 142 | **142** | 0 | 0 | 0.00 | 5.43 | Template `15.25` points to `'1330'`; **no `items.otb`**, uses `creatures/{monsters,npcs}.xml` |
| **Total** | **1,742** | **2,487** | **745** | **1** | **1,741** | **79.75** | **113.94** | Delta: `+34.18 MB` |

*(ImGui root-only files to preserve: `fonts/fa-solid-900.ttf`, `shaders/` [10 files], `background.jpg` [51,700 B], `hotkeys.toml` [2,886 B], `menubar.toml` [24,967 B], `mounts.xml` [16,875 B]. Redux root files NOT to blind-copy: `clients.toml` [25,689 B], `menubar.xml` [18,601 B], `__pycache__/`.)*

#### 7.2 Shared-Version File Diffs

- **`1098/palettes.xml`** (ImGui `4,899 B` vs Redux `4,991 B`):
  ```diff
   <palette name="Collection">
  -    <tileset />
  +    <tileset>
  +        <include folder="tilesets/collections/" subfolders="true" />
  +    </tileset>
   </palette>
  ```
- **`1271/` missing 44 files**: `borders/borders.xml`, `brushes/brushes.xml`, `conversion_report.json`, `creatures/creatures.xml`, `items.otb`, `items/items.xml`, `materials.xml`, `palettes.xml`, `tilesets/creatures/Others.xml`, 11 files in `tilesets/doodad/`, `tilesets/doodad_and_raw/Corpses.xml`, 2 files in `tilesets/items/`, 13 files in `tilesets/items_and_raw/`, and 7 files in `tilesets/raw/{Architecture,Blank,Boats,Borders,Exterior,Grounds,Hangables}.xml`.
- **Note on filenames**: Redux does **not** use split `grounds.xml`/`doodads.xml`/`walls.xml`/`tables.xml`/`carpets.xml`. Every version consolidates all brushes into `brushes/brushes.xml`, all border templates into `borders/borders.xml`, and uses `materials.xml`, `palettes.xml`, `items/items.xml`, `items.otb` (absent in `1525-CrystalServer`), `creatures/creatures.xml` (or `creatures/{monsters,npcs}.xml` in `1525-CrystalServer`), and `tilesets/**`.

#### 7.3 `clients_templates.toml` vs Redux `clients.toml` Key Diffs

- Counts: `source/clients.toml` = 66, `data/clients.toml` = 69 (adds `10.98dat`, `1098-BlackTek`, `15.25`), `ImguiMapEditor/clients_templates.toml` = 139 (+71 legacy/variant entries vs `data/clients.toml`, including 7.10–7.30, 8.21–8.54 variants, `10.35`, `12.90 v1/v2`).
- Only in Redux `data/clients.toml` vs ImGui: `(77, '7.7-srv')` (ImGui stores it as version `770`, name `'7.7-srv'`).
- Semantic mismatches in shared profiles:
  - `(1286, '12.86')`: ImGui `sprSignature='59E48E02'`, `datSignature='00004A10'`, `default=true`, `transparency=false` vs Redux `data/clients.toml` `'57BBD603'`, `'42A3'`, no `default`, `transparency=true` (note: `source/clients.toml` also has `default=true`).
  - `(1525, '15.25')`: ImGui `dataDirectory='1330'`, `configType='protobuf'`, `metadataFile=spritesFile='assets/catalog-content.json'`, sigs `'00000000'` vs Redux `dataDirectory='1525-CrystalServer'`, `configType='protobuf_only'`, `metadataFile='appearances.dat'`, `spritesFile='catalog-content.json'`.
  - `(1098, '10.98dat')`: ImGui `dataDirectory='1098'` vs Redux `'canary'` (non-existent dir in both repos — **ImGui better**).
  - `1010`, `1020`, `1021`, `1030`, `1031`, `1041`, `1077`, `10100`: `transparency=false` in ImGui vs `true` in Redux; `datSignature` zero-padded to 8 hex chars in ImGui (e.g. `'000042A3'` vs `'42A3'`).

#### 7.4 Dropped / Misparsed XML Tags & Attributes Across All 37 Redux Data Packs

*(0 XML parse errors across all 2,487 files in Redux `data/`.)*

| File / XPath | Tag or Attribute | Occurrences | Versions / Sample | ImGui Current Behavior | Redux Behavior | Affected Audit Docs |
| --- | --- | ---: | --- | --- | --- | --- |
| `materials.xml` `/materials/metaitem` | `@id` | 350 | 35/37 versions (`80`–`89`; absent in `760`, `800`) | Ignored (`MaterialsXmlReader.cpp:55-71`) | `ensureMetaItem(id)` (`materials.cpp:108-111`) | `data-and-xml`, `raw-brush` |
| `borders/borders.xml` `/materials/border` | `@type="optional"` | 136 | Shared + new versions | Ignored (`MaterialsXmlReader.cpp:90-108`) | Sets `ItemFlag::IsOptionalBorder` (`auto_border.cpp:48-52,82-84`) | `ground-brush`, `optional-border-brush` |
| `brushes/brushes.xml` `/brushes/brush` (dup `@name`) | duplicate `<brush>` | 1–11/ver | `760` (1), `860`/`1098` (6), `1290` (11), `1330`/`1525` (10) | Overwrites & unregisters old (`BrushRegistry.cpp:49-60`) | Reuses & merges (`brush.cpp:127,169`) | `ground-brush`, `wall-brush`, `doodad-brush` |
| `brushes/brushes.xml` `brush[@type=wall]/wall/door` | missing `@open` | 1,362 | All `type="window"` omitting `open` | Defaults `isOpen=false` (`BrushXmlReaderHelpers.h:229`) | Defaults `isOpen=true` (`wall_brush_loader.cpp:152-160`) | `wall-brush`, `door-brush` |
| `brushes/brushes.xml` `brush[@type=wall]` | `<alternate>`, `@draggable`, `@thickness`, `@on_blocking`, `<item>` | 68 / 68 / 68 / 78 / 1 | `broken wall` (`1098`+), `dragon lair wall (large)` (`1525`) | Dropped (`BrushXmlReaderHelpers.h:204-291`) | Dropped (`wall_brush_loader.cpp`) | `wall-brush`, `doodad-brush` |
| `brushes/brushes.xml` `brush[@type=wall decoration]` | `@on_blocking` | 70 | Across versions | Dropped | Dropped | `wall-decoration-brush` |
| `brushes/brushes.xml` `brush[@type=carpet]` | `@on_blocking`, `<alternate>` | 19 / 9 | `new big brown table, horizontal` (`1525`) | Dropped | Dropped | `carpet-brush` |
| `brushes/brushes.xml` `brush/friend` | `@id` (no `@name`) | 35 | `rock wall`: `<friend id="plaster wall" redirect="true"/>` | Dropped (`BrushXmlReaderHelpers.h:279`) | Dropped (`wall_brush_loader.cpp:214`) | `wall-brush` |
| `brushes/brushes.xml` `brush[@type=doodad]/alternate/alternate` | nested `<alternate>` | 83 | `white caravan wagon`, `caravan wagon chassis`, `orc wagon` (`1010`+) | Dropped (`DoodadXmlHelper.cpp:282`) | Dropped (`doodad_brush_loader.cpp:84-94`) | `doodad-brush` |
| `brushes/brushes.xml` `brush/border/specific` | `@keep_border` | 16 | `760` `sand` etc. | Parsed, unused in `GroundBorderUpdater.cpp` | Parsed & honored | `ground-brush` |
| `creatures/monsters.xml` | `<monsters>` root, `@lookaddons`, `@lookmount` | 1 file / 1,834 (`217` `lookaddons`, `1` `lookmount`) | `1525-CrystalServer` | **Load fails** (root mismatch); `lookaddons` ignored | Loaded (`creatures.cpp:399,150`) | `creature-brush`, `spawn-brush` |
| `creatures/npcs.xml` | `<npcs>` root, `@lookaddons`, camelCase `look{Type,Addons,Mount,Head,Body,Legs,Feet}` | 1 file / 1,080 (`28` `lookaddons`, `5` camelCase each) | `1525-CrystalServer` | **Load fails** (root mismatch); `lookaddons`/camelCase ignored | Loaded; `lookaddons` OK, camelCase missed | `creature-brush`, `spawn-brush` |
| `tilesets/*` `tileset/brush` | `@item` (no `@name`) | 2 | `740`, `810` `tilesets/terrain/Nature.xml` (`item="3311"`) | Ignored (`TilesetXmlReader.cpp:121`) | Ignored | `data-and-xml`, `raw-brush` |
| `tilesets/*` `tileset/creature` | `@lookitem`, `@type` (`isNpc`) | 2 / 302 | Various inline creatures | `lookitem` dropped; `isNpc` unused (`TilesetXmlReader.cpp:190-204`) | Inline creature attrs ignored | `creature-brush` |
| `tilesets/*` typos | `<ite>`, `@toid1` | 5 / 1 | `1290–1330`, `1525` `raw/Walls.xml`; `1525` `items/Food.xml` | Ignored | Ignored | `data-and-xml` |
| `items/items.xml` `item/attribute` | 169 unhandled keys (sampled 5 vers); typos `<atrribute>`, `<attribue>`, `aticle`, `articles` | Top: `primarytype` (7,680), `corpsetype` (5,553), `fluidsource` (3,818), `wrapableto` (2,263), `fulltile`/`forceuse`/`multiuse`/`usable`/`maxtextlength` | All versions | Ignored (server/gameplay keys OK; editor flags/slots missed) | Parses editor flags (`xml_item_parser.cpp:25-91`) | `data-and-xml`, `raw-brush` |

*(Confirmed **not** dropped in ImGui: `border/@ground_equivalent` [133], `border/@super` [99], `border/@to` [3,441 — `none` & `all` & brush name], `specific/conditions/match_group` [272], `specific/actions/delete_borders` [408], `door/@hate` [290], `door/@locked` [1,204], `doodad/item/@subtype` [30], `doodad/@one_size` [409], `doodad/@reborder` [67], `doodad/@redo_borders` [513], `ground/@solo_optional` [65], `ground/enemy` [37], `ground/friend[@name=all]` [568], `carpet/@align=center` [491]. Note: `ground/@randomize` = 0 hits, `ground/item/@subtype` = 0 hits, `border` with both `@id` and `<borderitem>` = 0 hits, `carpet` with both `@id` and `<item>` = 0 hits, `table/@id` = 0 hits, mixed `<alternate>` + top-level in doodads = 0 hits, mixed `<friend>` + `<enemy>` = 0 hits.)*

---

## Part 2 — Implementation & Test Plan (Agent-Ready Execution Brief)

### 1. Goals & Non-Goals

- **Goals**:
  1. Fix all 6 P0 and high-value P1 XML loader and brush-registry bugs **before** syncing data packs.
  2. Safely repair `data/1271/`, update `data/1098/palettes.xml`, and add the 10 missing Redux version directories (excluding `conversion_report.json`) without disturbing any ImGui-specific asset.
  3. Reconcile `ImguiMapEditor/clients_templates.toml` for `15.25` (and audit `12.86` / `10.10–10.100` flags).
  4. Remove dead `IO` -> `Services` coupling in `MaterialsXmlReader.h`, deduplicate XML parsing helpers, and add automated CTest validation across all 37 bundled versions.
- **Non-Goals**:
  - Do not port Redux globals (`g_brushes`, `g_materials`, `g_creatures`, `g_item_definitions`), raw owning pointers, or `wxWidgets` types (`FileName`, `wxString`).
  - Do not replace `data/menubar.toml`, `data/hotkeys.toml`, `data/background.jpg`, `data/mounts.xml`, `data/fonts/`, `data/shaders/`, or `ImguiMapEditor/clients_templates.toml` with Redux files.
  - Do not parse gameplay-only `items.xml` combat/stat keys (e.g. `absorbpercent*`, `mana leech`, `vocation`, `script`).
  - Do not copy `conversion_report.json` or Redux `__pycache__/`.

### 2. Cross-Plan Dependencies

- **`ground-brush.md` / `optional-border-brush.md`**: consumes `BorderBlock::isOptionalBorder()` (from `border/@type="optional"`), `keepBorder()`, and `BrushRegistry` duplicate merge semantics for ground forward-decl stubs.
- **`wall-brush.md` / `door-brush.md`**: consumes `<door>` missing `open` defaulting to `true`, `<wall>` `<alternate>`/`draggable`/`thickness`/`on_blocking`/direct `<item>` (or XML reclassification decision for `broken wall`), `<friend id="...">` fallback, and multi-redirect warning.
- **`wall-decoration-brush.md`**: consumes `on_blocking` attribute on `wall decoration` brushes.
- **`carpet-brush.md`**: consumes `on_blocking` / `<alternate>` support (and `use_local_id` guard).
- **`doodad-brush.md`**: consumes nested `<alternate><alternate>` flattening/handling and optional integer `(thicknessNum, thicknessDen)` ratio storage.
- **`creature-brush.md` / `spawn-brush.md`**: consumes `CreatureXmlReader` `<monsters>`/`<npcs>` roots, `lookaddons`, case-insensitive camelCase look attrs, `TilesetXmlReader` `isNpc`/`lookitem`/placeholder creature resolution.
- **`raw-brush.md`**: consumes `<metaitem id="..."/>` registration in `Domain::ItemDefinitionStore` / `ClientDataService` and `ItemXmlReader` editor flags (`fulltile`, `forceuse`, `multiuse`, `usable`, `maxtextlength`, `right-hand`/`left-hand`).
- **UI / Palette docs**: coordinate whether Redux `brushes/*.png` icons (`door_*`, `circular_*`, `optional_border`, `place_*`, `protection_zone`, `pvp_zone`) are wanted alongside `fa-solid-900.ttf`.

### 3. Architecture & Layer Compliance

- Strictly respect `AGENTS.md` and `tools/check_arch.py`:
  - `IO` must **never** include or forward-declare `Services`. Remove `borderLookup_`, `wallLookup_`, `tableLookup_`, `carpetLookup_` from `IO::MaterialsXmlReader` and add a `std::function<void(uint16_t)> register_metaitem` hook in `MaterialsXmlReader::DataHooks` (implemented in `Services/TilesetService.cpp` via `ClientDataService` / `ItemDefinitionStore`).
  - Keep `IO::ItemXmlReader` returning pure `XmlItemFragment` structs; `Services::ItemDefinitionResolver` remains the sole merger into `Domain::ItemType`.
  - Keep every file `<= 500` lines; split cleanly if adding helpers.
  - Register any new `.cpp` (e.g. `IO/BrushXmlCommon.cpp` if split, and new `Tests/DataPacksXmlTests.cpp`) explicitly in `ImguiMapEditor/CMakeLists.txt` (`*_SOURCES` / `add_tme_test(...)`).
  - No raw `new`/`delete`, no globals/singletons, C++20 `std::from_chars` instead of throwing `std::stoi`/`std::stof`.

### 4. Ordered Implementation Steps

#### Step 1 — Loader, Data-Structure & Registry Fixes (MUST precede data sync)

1. **Remove dead `IO -> Services` dependency & add `<metaitem>` hook**
   - `ImguiMapEditor/IO/MaterialsXmlReader.h` / `.cpp`, `ImguiMapEditor/Services/TilesetService.cpp`:
     - Remove `Services::Brushes::*LookupService` forward declarations, constructor params, and member fields.
     - Add `std::function<void(uint16_t)> on_metaitem;` to `MaterialsXmlReader::DataHooks`.
     - In `MaterialsXmlReader::load()` (`line 55-71`), handle `nodeName == "metaitem"`: parse `id` (`uint32_t`, range `1..65535`), invoke `hooks_.on_metaitem(static_cast<uint16_t>(id))` if bound.
     - Pass `on_metaitem` from `TilesetService::loadMaterials()` to mark/ensure meta-item entries in `ClientDataService::getMutableItemDefinitionStore()` (check/add `ItemDefinitionStore::ensureMetaItem(uint16_t)` or matching flag — verify non-duplicating against existing `ItemDefinitionResolver`).

2. **Propagate `border/@type="optional"`**
   - `ImguiMapEditor/Brushes/Data/BorderBlock.h` / `.cpp`:
     - Add `bool isOptional_ = false;`, `void setOptional(bool value)`, `[[nodiscard]] bool isOptional() const noexcept`.
   - `ImguiMapEditor/IO/MaterialsXmlReader.cpp:96-107`:
     - Check `std::string_view(borderNode.attribute("type").as_string()) == "optional"` -> `block.setOptional(true)`.
   - `ImguiMapEditor/Brushes/BrushRegistry.cpp` (`registerBorderBlockMetadata` / `bindGroundEquivalentIds`): propagate `isOptional` onto `BorderItemMetadata` and resolved `Domain::ItemType` flags (coordinate with `ground-brush.md` / `optional-border-brush.md`).

3. **Deduplicate `BrushXmlReaderHelpers.h` & `DoodadXmlHelper.cpp`**
   - Consolidate the 9 duplicated helpers (`parseInt`, `parseThicknessValue`, `readBoolAttribute`, `readBoolAttributeAlias`, `parsePreviewDescriptor`, `isCollectionSourceFile`, `markBrushMetadata`, `parseItemId`, `parseChance`) into `IO/BrushXmlReaderHelpers.h` (or a small `IO/BrushXmlCommon.h/.cpp` registered in `CMakeLists.txt`). Keep `DoodadXmlHelper.cpp` strict `isValidInteger()` + `parseChanceAttribute()` behavior.

4. **Fix `BrushRegistry` duplicate brush merge semantics**
   - `ImguiMapEditor/Brushes/BrushRegistry.h` / `.cpp:38-68`, `IO/BrushXmlReader.cpp:92-126`, `IO/BrushXmlReaderTypes.cpp`:
     - Change `parseBrush` / type parsers to **look up existing brush by normalized name first** (same type only; warn and skip or keep existing on type mismatch) — matching Redux `brush.cpp:127,169` — and call a `merge*` / populate-existing helper so:
       - Empty forward-declaration stubs (e.g. `ice`, `icy earth`, `snowy mountain`, `mossy wall mountain`, `sand (thick border)`) gain full metadata, lookId, z-order, items, and borders when the real definition arrives.
       - Non-stub duplicates (`rope wall`, `limestone wall`, `sugar cart`, `mossy stone`, `herbs`, `decorative spear`) merge without silently unregistering existing bindings.
       - Add a unit test mode checking `duplicateOverwrite` vs `merge` (note: do **not** break callers explicitly intending replacement via `BrushRegistry::addBrush`; keep merge logic in `BrushXmlReader`).

5. **Fix `<door>` missing `open` default & wall/carpet/wall-decoration attributes**
   - `ImguiMapEditor/IO/BrushXmlReaderHelpers.h:204-291`:
     - Default `isOpen`: for `typeStr == "window" || typeStr == "any window" || typeStr == "hatch window" || typeStr == "hatch_window"`, default `open` to **`true`** (`doorNode.attribute("open").as_bool(true)`). For non-window doors missing `open`, log a warning and skip (matching Redux `wall_brush_loader.cpp:155-160`) OR default to `true` only if intentional — verify against all 1,362 hits (all 1,362 are `type="window"`).
     - Parse `friendNode.attribute("name")` with fallback to `friendNode.attribute("id")` (fixes 35 `rock wall` redirects).
     - Validate `redirect="true"` warns if >1 redirect or if target is not a `WallBrush` (after deferred resolution pass once all brushes are parsed).
     - Handle `draggable`, `thickness`, `on_blocking` on `BrushBase` or `WallBrush`/`WallDecorationBrush`/`CarpetBrush` (coordinate with respective brush plans; at minimum parse and store `on_blocking` on `WallDecorationBrush`/`CarpetBrush`/`WallBrush` and warn instead of silently dropping `<wall><alternate>`, `<wall><item>`, `<carpet><alternate>`).
     - For `parseCarpetBrush` (`IO/BrushXmlReaderTypes.cpp:153-166`): mirror Redux `use_local_id` — only read `<carpet id="...">` when no child `<item>` nodes exist.
   - `ImguiMapEditor/Brushes/Types/GroundBrush.h`: delete dead `SpecificCaseRule` struct (`lines 17-23,31`).

6. **Handle nested `<alternate><alternate>` in `DoodadXmlHelper.cpp`**
   - `ImguiMapEditor/IO/DoodadXmlHelper.cpp:281-301`:
     - Make `appendSingles`/`appendComposites` handle empty/nested `<alternate>` elements inside `<alternate>` (specifically `white caravan wagon`, `caravan wagon chassis`, `orc wagon` where an empty `<alternate/>` separates two `<composite>` siblings inside an outer `<alternate>` — decide in `doodad-brush.md` whether to flatten into the enclosing alternative or split at the empty marker; document and warn if malformed).
     - Optionally store integer `(thicknessNumerator_, thicknessDenominator_)` alongside float accessor on `DoodadBrush` to avoid rounding drift.

7. **Fix `CreatureXmlReader` for `1525-CrystalServer` and camelCase attributes**
   - `ImguiMapEditor/IO/CreatureXmlReader.cpp:7-139`:
     - Replace rigid `XmlUtils::loadXmlFile(path, "creatures", ...)` with loading `pugi::xml_document` and checking root name `creatures`, `monsters` (default `isNpc=false`), or `npcs` (default `isNpc=true`).
     - Add case-insensitive attribute lookup helper (e.g. `findAttributeIgnoreCase(node, name)`) supporting:
       - `lookaddon` **and** `lookaddons` (`lookAddons`)
       - `looktype`/`lookType`, `lookitem`/`lookItem`, `lookmount`/`lookMount`, `lookhead`/`lookHead`, `lookbody`/`lookBody`, `looklegs`/`lookLegs`, `lookfeet`/`lookFeet`, `lookmounthead..feet`.
     - Optional P2: fallback to child `<look ...>` node attributes if absent on parent node (matching Redux `creatures.cpp:108-203`).

8. **Harden `ItemXmlReader`**
   - `ImguiMapEditor/IO/ItemXmlReader.cpp:28-40,85-263`:
     - Use `uint32_t` loop counter for `fromid..toid` (prevents `uint16_t` overflow when `toid == 65535`) and normalize inverted ranges with a warning.
     - Replace unguarded `std::stoi`/`std::stoul`/`std::stof` with non-throwing `std::from_chars` helper (reusing `IO::parseInt` / float helper); record malformed values in `result.warnings`.
     - Add editor-relevant attributes from Redux `xml_item_parser.cpp:25-91`: `fromclientid`/`toclientid`, `forceuse`/`multiuse`/`usable`, `fulltile`/`fullground`, `maxtextlength`, `right-hand`/`left-hand` slot flags.

9. **Fix `TilesetXmlReader` & Collection tagging**
   - `ImguiMapEditor/IO/TilesetXmlReader.cpp`:
     - Propagate `bool isCollection` from `PaletteXmlReader` (when `palette.name` equals `"collection"` case-insensitively) or detect path component `tilesets/collections/` in addition to filename substring `"collection"`.
     - Pass `isNpc` to `CreatureBrush` (verify `CreatureBrush` ctor/field) and parse `lookitem` on inline `<creature>` nodes.
     - In `resolvePlaceholders()` (`lines 258-298`), track whether each placeholder originated from `<creature>` vs `<brush>` and resolve creature placeholders via `getBrushForCreature()` first.
     - Warn (debug/info) on `<brush item="..."/>` or unexpected tags like `<ite>`/`@toid1` instead of silently ignoring.

#### Step 2 — Safe `data/` Sync Procedure

Run only after Step 1 builds cleanly (keep all ImGui-native assets untouched):
1. **Verify exclusions before copying**: never touch `data/fonts/`, `data/shaders/`, `data/background.jpg`, `data/hotkeys.toml`, `data/menubar.toml`, `data/mounts.xml`, or `ImguiMapEditor/clients_templates.toml`.
2. **Repair truncated `data/1271/`**: copy missing 44 files from `remeres-map-editor-redux/data/1271/` **excluding** `conversion_report.json` (43 files added -> 62 runtime files).
3. **Update `data/1098/palettes.xml`**: copy from `remeres-map-editor-redux/data/1098/palettes.xml` (adds `<include folder="tilesets/collections/" subfolders="true" />`).
4. **Add 10 missing version directories**: copy `1010`, `1020`, `1021`, `1030`, `1031`, `1035`, `1041`, `1077`, `10100`, `1525-CrystalServer` from `remeres-map-editor-redux/data/` **excluding** `conversion_report.json`.
   - Note: `1525-CrystalServer` has no `items.otb` (expected — protobuf-only client).
   - Disk impact: ~`+33.6 MB` without `conversion_report.json` (`113.32 MB` total versioned `data/`).
5. **Reconcile `ImguiMapEditor/clients_templates.toml`**:
   - Update `(1525, '15.25')`: `dataDirectory = "1525-CrystalServer"`, verify `metadataFile`/`spritesFile` against `IO/Protobuf/` loader expectations (keep `"assets/catalog-content.json"` only if user bundles mirror Canary's `assets/` layout; note Redux uses `appearances.dat` + `catalog-content.json`).
   - Verify official `12.86` `sprSignature`/`datSignature`/`transparency` and `10.10–10.41`/`10.77`/`10.100` `transparency` flags against actual client assets before altering (never blind-copy `data/clients.toml`).
   - Check `(770, '7.7-srv')` vs Redux `(77, '7.7-srv')` against existing `StartupClientConfigTests` / `ClientConfigRemediationTests`.
6. **Doc cleanup**: update stale `clients_templates.json` mentions in `AGENTS.md` to `clients_templates.toml` (keep `CMakeLists.txt:720` exclusion).
7. *(Optional, pending UI audit)* Copy needed brush-specific icon PNGs from `remeres-map-editor-redux/brushes/` into `data/icons/brushes/` (do not copy `.xpm` files).

#### Step 3 — Automated CTest Verification Tests

Add a standalone headless CTest target `DataPacksXmlTests` in `ImguiMapEditor/Tests/DataPacksXmlTests.cpp` (registered via `add_tme_test(DataPacksXmlTests Tests/DataPacksXmlTests.cpp SOURCE_DIR_MACRO DATA_PACKS_TESTS_SOURCE_DIR LABELS core io)` in `ImguiMapEditor/CMakeLists.txt`, using throw-on-failure `require(...)` matching `DoodadXmlSmoke.cpp`).

### 5. Data / XML Updates

- **Copied from Redux (excluding `conversion_report.json`)**:
  - Full dirs: `data/1010/`, `data/1020/`, `data/1021/`, `data/1030/`, `data/1031/`, `data/1035/`, `data/1041/`, `data/1077/`, `data/10100/`, `data/1525-CrystalServer/`.
  - Repaired dir: `data/1271/` (43 missing files).
  - Updated file: `data/1098/palettes.xml`.
- **Optional upstream typo cleanup (decide before modifying synced files — keeping parity diff clean vs fixing)**:
  - `tilesets/raw/Walls.xml`: `<ite>` -> `<item>` in `1290`, `1310`, `1320`, `1330`, `1525-CrystalServer`.
  - `tilesets/items/Food.xml`: `toid1="841"` -> `toid="841"` in `1525-CrystalServer`.
  - `brushes/brushes.xml`: `<friend id="plaster wall" redirect="true"/>` -> `name="plaster wall"` (35 versions) — or handle `@id` fallback in loader so diffs stay clean.
- **Preserved untouched**: `data/fonts/`, `data/shaders/`, `data/background.jpg`, `data/hotkeys.toml`, `data/menubar.toml`, `data/mounts.xml`.
- **Config updated**: `ImguiMapEditor/clients_templates.toml` (surgical edits only; keep 139+ profiles and `otb`/`dat`/`protobuf` schema).

### 6. Verification & Test Plan

- **Architecture & lint**:
  - `python tools/check_arch.py` (must pass; additionally verify manually that `IO/MaterialsXmlReader.h` has zero `Services::` references).
- **Targeted incremental builds & tests** (run via `.\tools\build.ps1`):
  - `.\tools\build.ps1 TibiaMapEditorCore`
  - `.\tools\build.ps1 DataPacksXmlTests -Test` (new)
  - `.\tools\build.ps1 DoodadXmlSmoke -Test`
  - `.\tools\build.ps1 BrushSmoke -Test`
  - `.\tools\build.ps1 AutoborderSmoke -Test`
  - `.\tools\build.ps1 WallBrushSmoke -Test`
  - `.\tools\build.ps1 CarpetSmoke -Test`
  - `.\tools\build.ps1 ItemDatabaseResolverTest -Test`
  - `.\tools\build.ps1 StartupClientConfigTests -Test`
  - `.\tools\build.ps1 ClientConfigRemediationTests -Test`
  - `ctest --test-dir build-ninja -LE gl --output-on-failure`
- **Concrete `require(...)` cases in `Tests/DataPacksXmlTests.cpp`**:
  1. **All 37 data versions load cleanly**: iterate `data/*/` (skipping `fonts`, `shaders`); assert `MaterialsXmlReader::load()` returns `true` for every version, `1271` loads non-zero brushes/borders/tilesets/palettes/creatures, and `1525-CrystalServer` loads `monsters.xml` + `npcs.xml` (≥ 2,900 combined creatures).
  2. **`<metaitem>` hook**: assert `1098/materials.xml` emits IDs `80..89` (10 items) and `760/materials.xml` emits 0.
  3. **`border/@type="optional"`**: assert optional borders in `borders.xml` set `BorderBlock::isOptional() == true` and non-optional borders set `false`.
  4. **Duplicate brush merge**: parse two `<brush name="rope wall" type="wall">` blocks with distinct items and one empty forward-decl stub `<brush name="ice" type="ground"/>` followed by full `<brush name="ice">`; assert merged brush retains items from both non-stub blocks and full fields from the second `ice` block.
  5. **Window `<door>` default `open`**: parse `<door id="1234" type="window"/>` (no `open` attr); assert `DoorNode::isOpen == true`; parse `<door id="1235" type="normal" open="false"/>`; assert `isOpen == false`.
  6. **Wall `<friend id="..." redirect="true"/>`**: parse `rock wall` redirect using `id` instead of `name`; assert `getRedirectBrushes()` resolves `plaster wall`.
  7. **Doodad nested `<alternate><alternate>`**: parse `white caravan wagon` snippet from `1010`; assert both composite orientations are preserved.
  8. **`CreatureXmlReader` roots & attributes**: parse `<monsters><monster name="Test" looktype="10" lookaddons="3" lookmount="5"/></monsters>` and `<npcs><npc name="Merchant" lookType="128" lookAddons="2" lookMount="4" lookHead="10" lookBody="20" lookLegs="30" lookFeet="40"/></npcs>`; assert `success == true`, `is_npc` flags, and all outfit fields match.
  9. **`ItemXmlReader` safety & parity**: parse `fromid="65534" toid="65535"` (no hang/wrap), inverted range, malformed `weight="abc"` (no exception, warning recorded), `fulltile="1"`, `forceuse="1"`, `maxtextlength="128"`, `slottype="right-hand"`, `fromclientid`/`toclientid`.
  10. **`TilesetXmlReader` disambiguation & collection**: assert creature placeholder sharing a doodad's name resolves to `CreatureBrush` (not `DoodadBrush`), inline `<creature type="npc" lookitem="2148">` sets `isNpc == true` and `lookItem == 2148`, and `1098/palettes.xml` parses the `tilesets/collections/` folder include.
  11. **ImGui-only asset guard**: assert `data/fonts/fa-solid-900.ttf`, `data/shaders/`, `data/background.jpg`, `data/hotkeys.toml`, `data/menubar.toml`, `data/mounts.xml`, and `ImguiMapEditor/clients_templates.toml` still exist and parse.
  12. **`clients_templates.toml` dataDir check**: assert every bundled version template (`1010`, `1020`, `1021`, `1030`, `1031`, `1035`, `1041`, `1077`, `1098`, `10100`, `1271`, `1281`–`1330`, `1525`) resolves to an existing `data/<dataDirectory>/materials.xml`.

### 7. Definition of Done

- [ ] `IO/MaterialsXmlReader.h` contains zero `Services::` references; `<metaitem>` and `border/@type="optional"` are propagated cleanly.
- [ ] `BrushXmlReaderHelpers.h` and `DoodadXmlHelper.cpp` share a single helper implementation; dead `GroundBrush::SpecificCaseRule` is removed.
- [ ] `BrushXmlReader` merges duplicate brush names, defaults `<door type="window">` missing `open` to `true`, handles `<friend id="...">` fallback, and prevents double-adding `carpet/@id` alongside `<item>`.
- [ ] Wall/carpet/wall-decoration `on_blocking` & `<alternate>` handling and doodad nested `<alternate><alternate>` match coordinated brush plans.
- [ ] `CreatureXmlReader` loads `<monsters>`/`<npcs>` roots, `lookaddons`, and camelCase look attributes without errors.
- [ ] `ItemXmlReader` is non-throwing, `uint16_t`-safe on `65535`, and parses the missing Redux editor flags.
- [ ] `TilesetXmlReader` fixes `isNpc`, `lookitem`, creature placeholder resolution, and palette-driven `isCollection`.
- [ ] All 37 version folders exist completely in `data/` (zero `conversion_report.json` added), `1271` has all 62 runtime files, `1098/palettes.xml` matches Redux, and all ImGui-native assets are intact.
- [ ] `ImguiMapEditor/clients_templates.toml` maps `15.25` -> `1525-CrystalServer`; `12.86` and `10.x` flags verified; `AGENTS.md` updated from `clients_templates.json` to `clients_templates.toml`.
- [ ] `python tools/check_arch.py` passes, `DataPacksXmlTests` passes on all 37 versions, and `ctest --test-dir build-ninja -LE gl --output-on-failure` passes with 0 failures.
